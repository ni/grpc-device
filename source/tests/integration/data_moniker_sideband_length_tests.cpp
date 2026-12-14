// End-to-end regression tests for the length-prefixed SOCKETS sideband read path:
//   BeginSidebandStream -> QueueSidebandConnection -> RunSidebandSocketsAccept/InitFromConnection
//   -> RunSidebandReadWriteLoop -> ReadSidebandMessage -> SidebandData_ReadLengthPrefix
//   -> SidebandData_ReadFromLengthPrefixed -> SocketSidebandData::Read
//
// The test plays a hostile client over a real TCP connection. With one registered reader moniker,
// the server replies to every accepted message with a non-empty SidebandReadResponse and closes the
// connection when ReadSidebandMessage returns false, so "accepted" vs "rejected" is observable on
// the wire without touching production code.
#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>

  #include <cerrno>
#endif

#include <grpcpp/server_context.h>
#include <gtest/gtest.h>
#include <server/data_moniker_service.h>
#include <sideband_data.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <ostream>
#include <string>
#include <thread>

namespace ni {
namespace tests {
namespace integration {
namespace {

using namespace std::chrono_literals;
using ni::data_monikers::BeginMonikerSidebandStreamRequest;
using ni::data_monikers::BeginMonikerSidebandStreamResponse;
using ni::data_monikers::DataMonikerService;
using ni::data_monikers::SidebandWriteRequest;

// Must match bufferSize in DataMonikerService::BeginSidebandStream.
constexpr int64_t kSerializeBufferCapacity = 1024 * 1024;
// Long enough for a 1 MiB loopback transfer under ASan; short enough to turn a hang into a failure.
constexpr auto kIoTimeout = 10s;

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;
constexpr int kShutdownSend = SD_SEND;
constexpr int kSendFlags = 0;
void CloseNativeSocket(NativeSocket s) { closesocket(s); }
bool IsTimeoutError() { return WSAGetLastError() == WSAETIMEDOUT || WSAGetLastError() == WSAEWOULDBLOCK; }
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;
constexpr int kShutdownSend = SHUT_WR;
constexpr int kSendFlags = MSG_NOSIGNAL;
void CloseNativeSocket(NativeSocket s) { close(s); }
bool IsTimeoutError() { return errno == EAGAIN || errno == EWOULDBLOCK; }
#endif

sockaddr_in LoopbackAddress(int port)
{
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(static_cast<uint16_t>(port));
  return address;
}

void SetIoTimeouts(NativeSocket s)
{
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(kIoTimeout).count();
#ifdef _WIN32
  DWORD timeout = static_cast<DWORD>(ms);
#else
  timeval timeout{static_cast<time_t>(ms / 1000), static_cast<suseconds_t>((ms % 1000) * 1000)};
#endif
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
}

// Returns 0 if no port could be reserved.
int PickFreeLoopbackPort()
{
  NativeSocket probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (probe == kInvalidSocket) {
    return 0;
  }
  auto address = LoopbackAddress(0);
  socklen_t length = sizeof(address);
  const bool ok = bind(probe, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
      getsockname(probe, reinterpret_cast<sockaddr*>(&address), &length) == 0;
  CloseNativeSocket(probe);
  return ok ? ntohs(address.sin_port) : 0;
}

bool EndsWith(const std::string& value, const std::string& suffix)
{
  return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// RunSidebandSocketsAccept owns process-wide state (listen port, connect queue), so start it once.
// Every SOCKETS sideband stream in this process, including ones begun by other test suites, is
// advertised on this port and accepted by this thread. Returns 0 if the listener did not start.
int SidebandPort()
{
  static std::once_flag once;
  static int port = 0;
  std::call_once(once, [] {
#ifdef _WIN32
    WSADATA wsa_data{};
    WSAStartup(MAKEWORD(2, 2), &wsa_data);
#endif
    const int listen_port = PickFreeLoopbackPort();
    if (listen_port == 0) {
      return;
    }
    std::thread([listen_port] { RunSidebandSocketsAccept("localhost", listen_port); }).detach();
    // BeginSidebandStream publishes the accept thread's port; wait so it doesn't report the default.
    const auto expected_suffix = ":" + std::to_string(listen_port);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    char address[1024] = {};
    do {
      GetSidebandConnectionAddress(::SidebandStrategy::SOCKETS, address);
      if (EndsWith(address, expected_suffix)) {
        port = listen_port;
        return;
      }
      std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
  });
  return port;
}

size_t VarintSize(uint64_t value)
{
  size_t size = 1;
  while (value >= 0x80) {
    value >>= 7;
    ++size;
  }
  return size;
}

// Builds a valid SidebandWriteRequest of exactly `size` bytes: one unknown length-delimited field
// spanning the whole message, so protobuf must touch every declared byte (including any byte that
// landed past the end of the serialize buffer).
std::string MakeWriteRequestOfSize(size_t size)
{
  if (size == 0) {
    return {};
  }
  constexpr char kUnknownLengthDelimitedFieldTag = (15 << 3) | 2;
  for (size_t varint_bytes = 1; varint_bytes <= 10 && varint_bytes + 1 <= size; ++varint_bytes) {
    uint64_t data_bytes = size - 1 - varint_bytes;
    if (VarintSize(data_bytes) != varint_bytes) {
      continue;
    }
    std::string encoded;
    encoded.reserve(size);
    encoded.push_back(kUnknownLengthDelimitedFieldTag);
    for (uint64_t v = data_bytes; ; v >>= 7) {
      if (v < 0x80) {
        encoded.push_back(static_cast<char>(v));
        break;
      }
      encoded.push_back(static_cast<char>((v & 0x7F) | 0x80));
    }
    encoded.append(static_cast<size_t>(data_bytes), 'a');
    return encoded;
  }
  return {};
}

enum class ReadResult { kComplete, kClosedByServer, kTimedOut };

void PrintTo(ReadResult result, std::ostream* os)
{
  switch (result) {
    case ReadResult::kComplete:
      *os << "kComplete";
      break;
    case ReadResult::kClosedByServer:
      *os << "kClosedByServer";
      break;
    case ReadResult::kTimedOut:
      *os << "kTimedOut";
      break;
  }
}

class RawSidebandClient {
 public:
  ~RawSidebandClient()
  {
    if (socket_ != kInvalidSocket) {
      CloseNativeSocket(socket_);
    }
  }

  // Retries until the accept thread is listening; the first successful connection is the one the
  // server queued for, so no readiness probe (which would consume the connect queue) is needed.
  bool Connect(int port, const std::string& sideband_identifier)
  {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    do {
      socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      auto address = LoopbackAddress(port);
      if (connect(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        SetIoTimeouts(socket_);
        return SendAll(sideband_identifier.data(), sideband_identifier.size());
      }
      CloseNativeSocket(socket_);
      socket_ = kInvalidSocket;
      std::this_thread::sleep_for(20ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
  }

  bool SendAll(const void* data, size_t count)
  {
    auto cursor = static_cast<const char*>(data);
    while (count > 0) {
      const int chunk = static_cast<int>(std::min<size_t>(count, 64 * 1024));
      const int sent = send(socket_, cursor, chunk, kSendFlags);
      if (sent <= 0) {
        return false;
      }
      cursor += sent;
      count -= static_cast<size_t>(sent);
    }
    return true;
  }

  bool SendLengthPrefix(int64_t length) { return SendAll(&length, sizeof(length)); }

  // Half-close: the server sees EOF on its next recv, but we can still observe its reply or close.
  void FinishSending() { shutdown(socket_, kShutdownSend); }

  ReadResult ReadExactly(void* buffer, size_t count, size_t* received)
  {
    *received = 0;
    auto cursor = static_cast<char*>(buffer);
    while (*received < count) {
      const int n = recv(socket_, cursor + *received, static_cast<int>(count - *received), 0);
      if (n > 0) {
        *received += static_cast<size_t>(n);
        continue;
      }
      if (n < 0 && IsTimeoutError()) {
        return ReadResult::kTimedOut;
      }
      // Orderly close (0) or reset (server closed with our payload still unread).
      return ReadResult::kClosedByServer;
    }
    return ReadResult::kComplete;
  }

 private:
  NativeSocket socket_ = kInvalidSocket;
};

constexpr char kReaderEndpointName[] = "DataMonikerSidebandLengthTests.Reader";
constexpr char kReaderTypeUrl[] = "type.googleapis.com/ni.tests.SidebandLengthProbe";

// RunSidebandReadWriteLoop stops when WriteSidebandMessage returns 0 bytes, so a stream with no
// readers ends after its first reply. One non-empty reader keeps the stream open across messages.
::grpc::Status ReadNonEmptyValue(void*, google::protobuf::Arena&, google::protobuf::Any& value)
{
  value.set_type_url(kReaderTypeUrl);
  return ::grpc::Status::OK;
}

class DataMonikerSidebandLengthTests : public ::testing::Test {
 protected:
  void SetUp() override
  {
    const int port = SidebandPort();
    ASSERT_NE(0, port) << "The sideband accept thread did not start; later SOCKETS tests in this process will fail";

    BeginMonikerSidebandStreamRequest request;
    request.set_strategy(ni::data_monikers::SidebandStrategy::SOCKETS);
    DataMonikerService::RegisterMonikerEndpoint(kReaderEndpointName, &ReadNonEmptyValue);
    static int reader_instance = 0;
    DataMonikerService::RegisterMonikerInstance(
        kReaderEndpointName, &reader_instance, *request.mutable_monikers()->add_read_monikers());
    BeginMonikerSidebandStreamResponse response;
    grpc::ServerContext context;
    const auto status = service_.BeginSidebandStream(&context, &request, &response);
    ASSERT_TRUE(status.ok()) << status.error_message();
    ASSERT_EQ(kSerializeBufferCapacity, response.buffer_size());

    // BeginSidebandStream holds the process-wide socket connect queue until this connection is
    // accepted; if this fails, later tests in the same process will block in BeginSidebandStream.
    ASSERT_TRUE(client_.Connect(port, response.sideband_identifier()));
  }

  void SendValidMessageOfSize(int64_t size)
  {
    const auto payload = MakeWriteRequestOfSize(static_cast<size_t>(size));
    ASSERT_EQ(size, static_cast<int64_t>(payload.size()));
    SidebandWriteRequest decoded;
    ASSERT_TRUE(decoded.ParseFromString(payload));
    ASSERT_FALSE(decoded.cancel());

    ASSERT_TRUE(client_.SendLengthPrefix(size));
    ASSERT_TRUE(client_.SendAll(payload.data(), payload.size()));
  }

  void ExpectMessageAccepted()
  {
    int64_t response_length = -1;
    size_t received = 0;
    ASSERT_EQ(ReadResult::kComplete, client_.ReadExactly(&response_length, sizeof(response_length), &received))
        << "Server did not reply to a valid message (received " << received << " bytes)";
    ASSERT_GT(response_length, 0);
    ASSERT_LT(response_length, 1024);
    std::string response_bytes(static_cast<size_t>(response_length), '\0');
    ASSERT_EQ(ReadResult::kComplete, client_.ReadExactly(response_bytes.data(), response_bytes.size(), &received));
    ni::data_monikers::SidebandReadResponse response;
    ASSERT_TRUE(response.ParseFromString(response_bytes));
    ASSERT_EQ(1, response.values().values_size());
    EXPECT_EQ(kReaderTypeUrl, response.values().values(0).type_url());
  }

  // The core regression assertion: the server must close the connection without replying and
  // without blocking. Before validation is added, the server instead replies (wrapped length
  // accepted), hangs (EOF treated as "keep reading"), or crashes under ASan (buffer overflow).
  void ExpectMessageRejected(const char* description)
  {
    int64_t response_length = 0;
    size_t received = 0;
    const auto result = client_.ReadExactly(&response_length, sizeof(response_length), &received);
    ASSERT_NE(ReadResult::kTimedOut, result)
        << description << ": server neither replied nor closed within the timeout; "
        << "ReadSidebandMessage is blocked or spinning on the declared length";
    ASSERT_NE(ReadResult::kComplete, result)
        << description << ": server accepted the message and replied with response length " << response_length;
    EXPECT_EQ(0u, received) << description << ": server sent a partial reply before closing";
  }

  // Sends a well-formed payload larger than the serialize buffer, so an unchecked read overflows it.
  void SendOverCapacityMessage(int64_t size)
  {
    const auto payload = MakeWriteRequestOfSize(static_cast<size_t>(size));
    ASSERT_EQ(size, static_cast<int64_t>(payload.size()));
    ASSERT_TRUE(client_.SendLengthPrefix(size));
    // A fixed server may close before reading this, so a failed send is expected there.
    client_.SendAll(payload.data(), payload.size());
    client_.FinishSending();
  }

  void CancelAndExpectClose()
  {
    SidebandWriteRequest cancel;
    cancel.set_cancel(true);
    const auto payload = cancel.SerializeAsString();
    ASSERT_TRUE(client_.SendLengthPrefix(static_cast<int64_t>(payload.size())));
    ASSERT_TRUE(client_.SendAll(payload.data(), payload.size()));
    char byte = 0;
    size_t received = 0;
    EXPECT_EQ(ReadResult::kClosedByServer, client_.ReadExactly(&byte, 1, &received));
  }

  DataMonikerService service_;
  RawSidebandClient client_;
};

TEST_F(DataMonikerSidebandLengthTests, ZeroLength_IsAccepted)
{
  ASSERT_NO_FATAL_FAILURE(SendValidMessageOfSize(0));
  ASSERT_NO_FATAL_FAILURE(ExpectMessageAccepted());
  CancelAndExpectClose();
}

TEST_F(DataMonikerSidebandLengthTests, LengthEqualToCapacity_IsAcceptedAndStreamStaysUsable)
{
  ASSERT_NO_FATAL_FAILURE(SendValidMessageOfSize(kSerializeBufferCapacity));
  ASSERT_NO_FATAL_FAILURE(ExpectMessageAccepted());

  ASSERT_NO_FATAL_FAILURE(SendValidMessageOfSize(16));
  ASSERT_NO_FATAL_FAILURE(ExpectMessageAccepted());
  CancelAndExpectClose();
}

TEST_F(DataMonikerSidebandLengthTests, LengthOneAboveCapacity_IsRejected)
{
  ASSERT_NO_FATAL_FAILURE(SendOverCapacityMessage(kSerializeBufferCapacity + 1));

  ExpectMessageRejected("length = capacity + 1");
}

// MSVC's STL over-allocates large std::vector buffers for alignment, so ASan cannot see the first
// few bytes past the 1 MiB serialize buffer. Capacity + 1 relies on the wire assertion above; this
// larger overflow is also visible to ASan on Windows.
TEST_F(DataMonikerSidebandLengthTests, LengthWellAboveCapacity_IsRejected)
{
  ASSERT_NO_FATAL_FAILURE(SendOverCapacityMessage(kSerializeBufferCapacity + 64 * 1024));

  ExpectMessageRejected("length = capacity + 64 KiB");
}

TEST_F(DataMonikerSidebandLengthTests, NegativeOne_IsRejected)
{
  ASSERT_TRUE(client_.SendLengthPrefix(-1));
  client_.FinishSending();

  ExpectMessageRejected("length = -1");
}

TEST_F(DataMonikerSidebandLengthTests, NegativeOneAfterFullBuffer_IsRejected)
{
  // Leave a capacity-sized valid encoding in the serialize buffer so an unchecked negative length
  // makes protobuf parse to the end of the buffer and keep reading past it.
  ASSERT_NO_FATAL_FAILURE(SendValidMessageOfSize(kSerializeBufferCapacity));
  ASSERT_NO_FATAL_FAILURE(ExpectMessageAccepted());

  ASSERT_TRUE(client_.SendLengthPrefix(-1));
  client_.FinishSending();

  ExpectMessageRejected("length = -1 after a full buffer");
}

TEST_F(DataMonikerSidebandLengthTests, Int64Min_IsRejected)
{
  // Unvalidated, this truncates to int 0 in ParseFromArray and parses as an empty message.
  ASSERT_TRUE(client_.SendLengthPrefix(std::numeric_limits<int64_t>::min()));
  client_.FinishSending();

  ExpectMessageRejected("length = INT64_MIN");
}

TEST_F(DataMonikerSidebandLengthTests, TruncatedLengthPrefix_IsRejected)
{
  const int64_t length = 16;
  ASSERT_TRUE(client_.SendAll(&length, sizeof(length) / 2));
  client_.FinishSending();

  ExpectMessageRejected("4 of 8 length-prefix bytes then EOF");
}

TEST_F(DataMonikerSidebandLengthTests, PayloadShorterThanDeclaredLength_IsRejected)
{
  const auto payload = MakeWriteRequestOfSize(64);
  ASSERT_TRUE(client_.SendLengthPrefix(64));
  ASSERT_TRUE(client_.SendAll(payload.data(), 10));
  client_.FinishSending();

  ExpectMessageRejected("declared 64 bytes, sent 10 then EOF");
}

TEST_F(DataMonikerSidebandLengthTests, UndecodablePayload_IsRejected)
{
  const char undecodable[] = {'\xFF', '\xFF', '\xFF', '\xFF'};
  ASSERT_TRUE(client_.SendLengthPrefix(sizeof(undecodable)));
  ASSERT_TRUE(client_.SendAll(undecodable, sizeof(undecodable)));
  client_.FinishSending();

  ExpectMessageRejected("in-bounds length with an unterminated varint payload");
}

TEST_F(DataMonikerSidebandLengthTests, ImmediateDisconnect_TerminatesCleanlyWithoutSpinning)
{
  // A peer connects, completes the sideband handshake, and then immediately closes the socket (EOF)
  // without sending a length prefix. The server must detect the closed socket (recv() == 0) and
  // terminate the stream loop cleanly without hanging or spinning at 100% CPU.
  client_.FinishSending();

  char byte = 0;
  size_t received = 0;
  const auto result = client_.ReadExactly(&byte, 1, &received);
  ASSERT_NE(ReadResult::kTimedOut, result)
      << "Server did not detect immediate client disconnect; stream loop is likely spinning on recv() == 0";
  EXPECT_EQ(ReadResult::kClosedByServer, result);
  EXPECT_EQ(0u, received);
}

}  // namespace
}  // namespace integration
}  // namespace tests
}  // namespace ni

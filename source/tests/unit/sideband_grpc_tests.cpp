#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include <sideband_grpc.h>

namespace ni {
namespace tests {
namespace unit {
namespace {

constexpr int64_t SERIALIZE_BUFFER_SIZE = 1024 * 1024;
constexpr int64_t CANARY_BUFFER_SIZE = 64 * 1024;
constexpr uint8_t BUFFER_SENTINEL = 0xa5;

class BoundedSocketSidebandData : public SidebandData {
 public:
  static constexpr int64_t CANARY_SIZE = CANARY_BUFFER_SIZE;

  explicit BoundedSocketSidebandData(int64_t length, std::string payload = {})
      : SidebandData(SERIALIZE_BUFFER_SIZE + CANARY_SIZE), length_(length), payload_(std::move(payload))
  {
    std::fill_n(SerializeBuffer(), SERIALIZE_BUFFER_SIZE + CANARY_SIZE, BUFFER_SENTINEL);
  }

  const std::string& UsageId() override
  {
    static const std::string id = "bounded_socket_sideband_test";
    return id;
  }

  // The extra allocation is a canary, not usable transport capacity.
  int64_t BufferSize() const override { return capacity; }

  bool Write(const uint8_t*, int64_t) override { return true; }
  bool Read(uint8_t*, int64_t, int64_t*) override { return true; }

  bool WriteLengthPrefixed(const uint8_t* bytes, int64_t byte_count) override
  {
    ++write_calls;
    last_written_bytes = byte_count;
    if (byte_count < 0 || byte_count > SERIALIZE_BUFFER_SIZE) {
      ++unsafe_write_calls;
      throw std::out_of_range("WriteSidebandMessage forwarded an unsafe length: " + std::to_string(byte_count));
    }
    return write_succeeds;
  }

  int64_t ReadLengthPrefix() override
  {
    ++prefix_reads;
    return length_;
  }

  bool ReadFromLengthPrefixed(uint8_t* bytes, int64_t length, int64_t* bytes_read) override
  {
    ++payload_reads;
    if (!read_succeeds) {
      return false;
    }
    // Stop at the unsafe transport call, before recv or protobuf can corrupt memory.
    if (length < 0 || length > SERIALIZE_BUFFER_SIZE) {
      ++unsafe_payload_reads;
      throw std::out_of_range("ReadSidebandMessage forwarded an unsafe length: " + std::to_string(length));
    }
    if (length != static_cast<int64_t>(payload_.size())) {
      throw std::logic_error("ReadSidebandMessage changed the advertised payload length");
    }
    std::copy(payload_.begin(), payload_.end(), bytes);
    *bytes_read = short_read ? length - 1 : length;
    return true;
  }

  int64_t token()
  {
    return reinterpret_cast<int64_t>(static_cast<SidebandData*>(this));
  }

  int prefix_reads = 0;
  int payload_reads = 0;
  int unsafe_payload_reads = 0;

  int write_calls = 0;
  int unsafe_write_calls = 0;
  int64_t last_written_bytes = 0;
  int64_t capacity = SERIALIZE_BUFFER_SIZE;
  bool read_succeeds = true;
  bool short_read = false;
  bool write_succeeds = true;

 private:
  int64_t length_;
  std::string payload_;
};

class DirectSidebandData : public BoundedSocketSidebandData {
 public:
  explicit DirectSidebandData(int64_t length) : BoundedSocketSidebandData(length) {}

  bool SupportsDirectReadWrite() override { return true; }
  const uint8_t* BeginDirectReadLengthPrefixed(int64_t* size) override
  {
    *size = ReadLengthPrefix();
    return SerializeBuffer();
  }
  bool FinishDirectRead() override
  {
    ++finish_reads;
    return finish_succeeds;
  }
  uint8_t* BeginDirectWrite() override
  {
    ++begin_writes;
    return SerializeBuffer();
  }
  bool FinishDirectWrite(int64_t) override { return finish_succeeds; }

  int finish_reads = 0;
  int begin_writes = 0;
  bool finish_succeeds = true;
};

class SocketTransportProbe : public SocketSidebandData {
 public:
  SocketTransportProbe() : SocketSidebandData("unused", SERIALIZE_BUFFER_SIZE, false) {}

  bool Read(uint8_t*, int64_t size, int64_t* bytes_read) override
  {
    ++payload_reads;
    *bytes_read = size;
    return true;
  }

  int payload_reads = 0;
};

struct InvalidLengthCase {
  int64_t length;
  const char* name;
};

class SidebandGrpcInvalidLengthTests : public ::testing::TestWithParam<InvalidLengthCase> {};

TEST_P(SidebandGrpcInvalidLengthTests, ReadSidebandMessage_InvalidLength_ReturnsFalseWithoutReadingPayload)
{
  ::testing::StrictMock<BoundedSocketSidebandData> sideband(GetParam().length);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("unchanged");
  const auto original_message = message.SerializeAsString();

  EXPECT_NO_THROW({
    EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  });

  EXPECT_EQ(1, sideband.prefix_reads);
  EXPECT_EQ(0, sideband.payload_reads);
  EXPECT_EQ(0, sideband.unsafe_payload_reads);
  EXPECT_EQ(original_message, message.SerializeAsString());
  const auto* buffer = sideband.SerializeBuffer();
  EXPECT_TRUE(std::all_of(buffer, buffer + SERIALIZE_BUFFER_SIZE + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }));
}

INSTANTIATE_TEST_SUITE_P(
    IntegerAndCapacityBoundaries,
    SidebandGrpcInvalidLengthTests,
    ::testing::Values(
        InvalidLengthCase{std::numeric_limits<int64_t>::min(), "Int64Min"},
        InvalidLengthCase{std::numeric_limits<int64_t>::min() + 1, "Int64MinPlusOne"},
        InvalidLengthCase{std::numeric_limits<int32_t>::min(), "Int32Min"},
        InvalidLengthCase{-2, "NegativeTwo"},
        InvalidLengthCase{-1, "NegativeOne"},
        InvalidLengthCase{SERIALIZE_BUFFER_SIZE + 1, "CapacityPlusOne"},
        InvalidLengthCase{SERIALIZE_BUFFER_SIZE + 64 * 1024, "CapacityPlus64KiB"},
        InvalidLengthCase{std::numeric_limits<int32_t>::max() - 1LL, "Int32MaxMinusOne"},
        InvalidLengthCase{std::numeric_limits<int32_t>::max(), "Int32Max"},
        InvalidLengthCase{std::numeric_limits<int32_t>::max() + 1LL, "Int32MaxPlusOne"},
        InvalidLengthCase{static_cast<int64_t>(std::numeric_limits<uint32_t>::max()), "Uint32Max"},
        InvalidLengthCase{static_cast<int64_t>(std::numeric_limits<uint32_t>::max()) + 1, "Uint32MaxPlusOne"},
        InvalidLengthCase{std::numeric_limits<int64_t>::max() - 1, "Int64MaxMinusOne"},
        InvalidLengthCase{std::numeric_limits<int64_t>::max(), "Int64Max"}),
    [](const ::testing::TestParamInfo<InvalidLengthCase>& info) { return info.param.name; });

class SidebandGrpcValidLengthTests : public ::testing::TestWithParam<int64_t> {};

TEST_P(SidebandGrpcValidLengthTests, ReadSidebandMessage_ValidLength_ReadsAndParsesExactPayload)
{
  const auto length = GetParam();
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse expected;
  if (length == 2) {
    expected.set_strategy(::ni::data_monikers::SOCKETS);
  }
  else if (length != 0) {
    // At these sizes, the string field has a one-byte tag and a three-byte length.
    expected.set_sideband_identifier(std::string(static_cast<size_t>(length - 4), 'a'));
  }
  const auto payload = expected.SerializeAsString();
  ASSERT_EQ(length, static_cast<int64_t>(payload.size()));
  ::testing::StrictMock<BoundedSocketSidebandData> sideband(length, payload);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse actual;

  EXPECT_TRUE(ReadSidebandMessage(sideband.token(), &actual));

  EXPECT_EQ(1, sideband.prefix_reads);
  EXPECT_EQ(1, sideband.payload_reads);
  EXPECT_EQ(0, sideband.unsafe_payload_reads);
  EXPECT_EQ(payload, actual.SerializeAsString());
  const auto* buffer = sideband.SerializeBuffer();
  EXPECT_TRUE(std::all_of(buffer + length, buffer + SERIALIZE_BUFFER_SIZE + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }));
}

INSTANTIATE_TEST_SUITE_P(
    ZeroAndCapacityBoundaries,
    SidebandGrpcValidLengthTests,
    ::testing::Values(0, 2, SERIALIZE_BUFFER_SIZE - 1, SERIALIZE_BUFFER_SIZE));

class SidebandGrpcWriteTests : public ::testing::Test {};

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_ValidMessageWithinCapacity_SucceedsAndSerializes)
{
  BoundedSocketSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("valid_test_identifier");
  const auto expected_size = static_cast<int64_t>(message.ByteSizeLong());
  ASSERT_GT(expected_size, 0);
  ASSERT_LE(expected_size, SERIALIZE_BUFFER_SIZE);

  int64_t written = 0;
  EXPECT_NO_THROW({
    written = WriteSidebandMessage(sideband.token(), message);
  });
  EXPECT_EQ(expected_size, written);
  EXPECT_EQ(1, sideband.write_calls);
  EXPECT_EQ(0, sideband.unsafe_write_calls);
  EXPECT_EQ(expected_size, sideband.last_written_bytes);
}

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_MessageExceedingCapacity_FailsSafelyWithoutOverflow)
{
  BoundedSocketSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier(std::string(static_cast<size_t>(SERIALIZE_BUFFER_SIZE + 1024), 'A'));
  const auto message_size = static_cast<int64_t>(message.ByteSizeLong());
  ASSERT_GT(message_size, SERIALIZE_BUFFER_SIZE);

  int64_t result = 0;
  bool threw = false;
  try {
    result = WriteSidebandMessage(sideband.token(), message);
  } catch (const std::out_of_range&) {
    threw = true;
  }

  // Pre-fix: WriteSidebandMessage forwards oversized length to WriteLengthPrefixed (or corrupts canaries).
  // Post-fix: must return <= 0 (or error), never call transport with oversized length, and never write into canaries.
  EXPECT_FALSE(threw) << "WriteSidebandMessage forwarded an oversized payload to transport without bounds checking";
  EXPECT_LE(result, 0) << "WriteSidebandMessage reported success for a message exceeding capacity";
  EXPECT_EQ(0, sideband.write_calls);
  EXPECT_EQ(0, sideband.unsafe_write_calls);

  const auto* buffer = sideband.SerializeBuffer();
  EXPECT_TRUE(std::all_of(buffer + SERIALIZE_BUFFER_SIZE,
                          buffer + SERIALIZE_BUFFER_SIZE + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }))
      << "Canary bytes past SERIALIZE_BUFFER_SIZE were overwritten during serialization";
}

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_ExactCapacity_SucceedsWithoutTouchingCanary)
{
  BoundedSocketSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier(std::string(static_cast<size_t>(SERIALIZE_BUFFER_SIZE - 4), 'a'));
  ASSERT_EQ(SERIALIZE_BUFFER_SIZE, message.ByteSizeLong());

  EXPECT_EQ(SERIALIZE_BUFFER_SIZE, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(1, sideband.write_calls);
  EXPECT_EQ(message.SerializeAsString(),
            std::string(reinterpret_cast<const char*>(sideband.SerializeBuffer()), SERIALIZE_BUFFER_SIZE));
  const auto* canary = sideband.SerializeBuffer() + SERIALIZE_BUFFER_SIZE;
  EXPECT_TRUE(std::all_of(canary, canary + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }));
}

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_OneByteAboveCapacity_DoesNotSerializeOrWrite)
{
  BoundedSocketSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier(std::string(static_cast<size_t>(SERIALIZE_BUFFER_SIZE - 3), 'a'));
  ASSERT_EQ(SERIALIZE_BUFFER_SIZE + 1, message.ByteSizeLong());

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(0, sideband.write_calls);
  const auto* buffer = sideband.SerializeBuffer();
  EXPECT_TRUE(std::all_of(buffer, buffer + SERIALIZE_BUFFER_SIZE + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }));
}

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_TransportFailure_ReturnsZero)
{
  BoundedSocketSidebandData sideband(0);
  sideband.write_succeeds = false;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("valid");

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(1, sideband.write_calls);
}

TEST(SidebandGrpcReadTests, ReadSidebandMessage_FailedPayloadRead_DoesNotParse)
{
  BoundedSocketSidebandData sideband(2);
  sideband.read_succeeds = false;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("unchanged");
  const auto original_message = message.SerializeAsString();

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(original_message, message.SerializeAsString());
}

TEST(SidebandGrpcReadTests, ReadSidebandMessage_ShortPayloadRead_DoesNotParse)
{
  BoundedSocketSidebandData sideband(2, std::string("\x08\x04", 2));
  sideband.short_read = true;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("unchanged");
  const auto original_message = message.SerializeAsString();

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(original_message, message.SerializeAsString());
}

TEST(SidebandGrpcReadTests, ReadSidebandMessage_LengthAboveIntMaxWithinCapacity_DoesNotReadPayload)
{
  const auto length = std::numeric_limits<int32_t>::max() + 1LL;
  BoundedSocketSidebandData sideband(length);
  sideband.capacity = length;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(0, sideband.payload_reads);
}

class SidebandGrpcDirectInvalidLengthTests : public SidebandGrpcInvalidLengthTests {};

TEST_P(SidebandGrpcDirectInvalidLengthTests, ReadSidebandMessage_InvalidLength_ReleasesWithoutParsing)
{
  DirectSidebandData sideband(GetParam().length);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("unchanged");
  const auto original_message = message.SerializeAsString();

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(1, sideband.finish_reads);
  EXPECT_EQ(original_message, message.SerializeAsString());
}

INSTANTIATE_TEST_SUITE_P(
    DirectCapacityBoundaries,
    SidebandGrpcDirectInvalidLengthTests,
    ::testing::Values(
        InvalidLengthCase{-1, "NegativeOne"},
        InvalidLengthCase{SERIALIZE_BUFFER_SIZE + 1, "CapacityPlusOne"},
        InvalidLengthCase{std::numeric_limits<int64_t>::max(), "Int64Max"}),
    [](const ::testing::TestParamInfo<InvalidLengthCase>& info) { return info.param.name; });

TEST(SidebandGrpcDirectTests, WriteSidebandMessage_OversizedMessage_DoesNotAcquireBuffer)
{
  DirectSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier(std::string(static_cast<size_t>(SERIALIZE_BUFFER_SIZE), 'a'));

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(0, sideband.begin_writes);
}

TEST(SidebandGrpcDirectTests, ReadSidebandMessage_ValidMessage_ParsesAndReleasesBuffer)
{
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse expected;
  expected.set_sideband_identifier("valid");
  const auto payload = expected.SerializeAsString();
  DirectSidebandData sideband(static_cast<int64_t>(payload.size()));
  std::copy(payload.begin(), payload.end(), sideband.SerializeBuffer());
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;

  EXPECT_TRUE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(payload, message.SerializeAsString());
  EXPECT_EQ(1, sideband.finish_reads);
}

TEST(SidebandGrpcDirectTests, WriteSidebandMessage_FinishFailure_ReturnsZero)
{
  DirectSidebandData sideband(0);
  sideband.finish_succeeds = false;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("valid");

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(1, sideband.begin_writes);
}

TEST(SidebandGrpcDirectTests, WriteSidebandMessage_ValidMessage_SerializesIntoDirectBuffer)
{
  DirectSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("valid");
  const auto payload = message.SerializeAsString();

  EXPECT_EQ(static_cast<int64_t>(payload.size()), WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(payload, std::string(reinterpret_cast<const char*>(sideband.SerializeBuffer()), payload.size()));
}

TEST(SidebandGrpcDirectTests, ReadSidebandMessage_FinishFailure_ReturnsFalse)
{
  DirectSidebandData sideband(0);
  sideband.finish_succeeds = false;
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(1, sideband.finish_reads);
}

TEST_F(SidebandGrpcWriteTests, WriteSidebandMessage_EmptyMessage_WritesZeroLengthFrame)
{
  BoundedSocketSidebandData sideband(0);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
  EXPECT_EQ(1, sideband.write_calls);
  EXPECT_EQ(0, sideband.last_written_bytes);
}

class SidebandSocketInvalidLengthTests : public SidebandGrpcInvalidLengthTests {};

TEST_P(SidebandSocketInvalidLengthTests, ReadFromLengthPrefixed_InvalidLength_DoesNotReadSocket)
{
  SocketTransportProbe sideband;
  uint8_t byte = BUFFER_SENTINEL;
  int64_t bytes_read = -1;

  EXPECT_FALSE(sideband.ReadFromLengthPrefixed(&byte, GetParam().length, &bytes_read));
  EXPECT_EQ(0, sideband.payload_reads);
  EXPECT_EQ(0, bytes_read);
  EXPECT_EQ(BUFFER_SENTINEL, byte);
}

INSTANTIATE_TEST_SUITE_P(
    TransportCapacityBoundaries,
    SidebandSocketInvalidLengthTests,
    ::testing::Values(
        InvalidLengthCase{-1, "NegativeOne"},
        InvalidLengthCase{SERIALIZE_BUFFER_SIZE + 1, "CapacityPlusOne"},
        InvalidLengthCase{std::numeric_limits<int64_t>::max(), "Int64Max"}),
    [](const ::testing::TestParamInfo<InvalidLengthCase>& info) { return info.param.name; });

// Shared memory stores an 8-byte length prefix at the start of the mapping, and another process can
// write that prefix, so the usable payload is the mapping size minus the prefix.
constexpr int64_t SHARED_MEMORY_MAPPING_SIZE = 4096;
constexpr int64_t SHARED_MEMORY_PAYLOAD_CAPACITY = SHARED_MEMORY_MAPPING_SIZE - static_cast<int64_t>(sizeof(int64_t));

class SharedMemorySidebandProbe {
 public:
  explicit SharedMemorySidebandProbe(const std::string& id) : sideband_(id, SHARED_MEMORY_MAPPING_SIZE)
  {
    mapping_ = sideband_.GetBuffer();
  }

  bool mapped() const { return mapping_ != nullptr; }

  void WritePrefixedPayload(int64_t length, const std::string& payload)
  {
    std::memcpy(mapping_, &length, sizeof(length));
    std::memcpy(mapping_ + sizeof(length), payload.data(), payload.size());
  }

  int64_t token() { return reinterpret_cast<int64_t>(static_cast<SidebandData*>(&sideband_)); }

 private:
  SharedMemorySidebandData sideband_;
  uint8_t* mapping_ = nullptr;
};

std::string SharedMemoryTestId()
{
  const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
  auto id = std::string("grpc_device_unit_") + info->test_suite_name() + "_" + info->name();
  std::replace(id.begin(), id.end(), '/', '_');
  return id;
}

TEST(SidebandSharedMemoryTests, BufferSize_ExcludesLengthPrefix)
{
  SharedMemorySidebandProbe sideband(SharedMemoryTestId());

  EXPECT_EQ(SHARED_MEMORY_PAYLOAD_CAPACITY, SidebandData_BufferSize(sideband.token()));
}

TEST(SidebandSharedMemoryTests, ReadSidebandMessage_LengthEqualToPayloadCapacity_Parses)
{
  SharedMemorySidebandProbe sideband(SharedMemoryTestId());
  ASSERT_TRUE(sideband.mapped());
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse expected;
  // A one-byte tag and two-byte length precede the string.
  expected.set_sideband_identifier(std::string(static_cast<size_t>(SHARED_MEMORY_PAYLOAD_CAPACITY - 3), 'a'));
  const auto payload = expected.SerializeAsString();
  ASSERT_EQ(SHARED_MEMORY_PAYLOAD_CAPACITY, static_cast<int64_t>(payload.size()));
  sideband.WritePrefixedPayload(SHARED_MEMORY_PAYLOAD_CAPACITY, payload);
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse actual;

  EXPECT_TRUE(ReadSidebandMessage(sideband.token(), &actual));
  EXPECT_EQ(payload, actual.SerializeAsString());
}

class SidebandSharedMemoryInvalidLengthTests : public SidebandGrpcInvalidLengthTests {};

TEST_P(SidebandSharedMemoryInvalidLengthTests, ReadSidebandMessage_PrefixPastMapping_ReturnsFalseWithoutParsing)
{
  SharedMemorySidebandProbe sideband(SharedMemoryTestId());
  ASSERT_TRUE(sideband.mapped());
  sideband.WritePrefixedPayload(GetParam().length, {});
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier("unchanged");
  const auto original_message = message.SerializeAsString();

  EXPECT_FALSE(ReadSidebandMessage(sideband.token(), &message));
  EXPECT_EQ(original_message, message.SerializeAsString());
}

INSTANTIATE_TEST_SUITE_P(
    MappingBoundaries,
    SidebandSharedMemoryInvalidLengthTests,
    ::testing::Values(
        InvalidLengthCase{-1, "NegativeOne"},
        InvalidLengthCase{SHARED_MEMORY_PAYLOAD_CAPACITY + 1, "PayloadCapacityPlusOne"},
        InvalidLengthCase{SHARED_MEMORY_MAPPING_SIZE, "MappingSize"},
        InvalidLengthCase{std::numeric_limits<int64_t>::max(), "Int64Max"}),
    [](const ::testing::TestParamInfo<InvalidLengthCase>& info) { return info.param.name; });

TEST(SidebandSharedMemoryTests, WriteSidebandMessage_LargerThanPayloadCapacity_ReturnsZero)
{
  SharedMemorySidebandProbe sideband(SharedMemoryTestId());
  ::ni::data_monikers::BeginMonikerSidebandStreamResponse message;
  message.set_sideband_identifier(std::string(static_cast<size_t>(SHARED_MEMORY_PAYLOAD_CAPACITY - 2), 'a'));
  ASSERT_EQ(SHARED_MEMORY_PAYLOAD_CAPACITY + 1, static_cast<int64_t>(message.ByteSizeLong()));

  EXPECT_EQ(0, WriteSidebandMessage(sideband.token(), message));
}

}  // namespace
}  // namespace unit
}  // namespace tests
}  // namespace ni

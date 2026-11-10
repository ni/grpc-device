#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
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
    return true;
  }

  int64_t ReadLengthPrefix() override
  {
    ++prefix_reads;
    return length_;
  }

  bool ReadFromLengthPrefixed(uint8_t* bytes, int64_t length, int64_t* bytes_read) override
  {
    ++payload_reads;
    // Stop at the unsafe transport call, before recv or protobuf can corrupt memory.
    if (length < 0 || length > SERIALIZE_BUFFER_SIZE) {
      ++unsafe_payload_reads;
      throw std::out_of_range("ReadSidebandMessage forwarded an unsafe length: " + std::to_string(length));
    }
    if (length != static_cast<int64_t>(payload_.size())) {
      throw std::logic_error("ReadSidebandMessage changed the advertised payload length");
    }
    std::copy(payload_.begin(), payload_.end(), bytes);
    *bytes_read = length;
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

 private:
  int64_t length_;
  std::string payload_;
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
  EXPECT_EQ(0, sideband.unsafe_write_calls);

  const auto* buffer = sideband.SerializeBuffer();
  EXPECT_TRUE(std::all_of(buffer + SERIALIZE_BUFFER_SIZE,
                          buffer + SERIALIZE_BUFFER_SIZE + BoundedSocketSidebandData::CANARY_SIZE,
                          [](uint8_t byte) { return byte == BUFFER_SENTINEL; }))
      << "Canary bytes past SERIALIZE_BUFFER_SIZE were overwritten during serialization";
}

}  // namespace
}  // namespace unit
}  // namespace tests
}  // namespace ni

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "esphome/core/frame_reader.h"

namespace esphome::grundfos_lc231 {

enum class RequestKind : uint8_t {
  OBJECT = 0,
  STRING,
  EVENT_SCAN_COMPLETE,
};

struct RequestSpec {
  RequestKind kind;
  uint32_t id;
  int32_t expected_meta;
  uint16_t expected_type_version;
  int16_t expected_data_length;
};

// LEN counts the addresses and APDU. The start, LEN itself and two CRC bytes are extra.
using GeniLength = PayloadLengthU8<LengthField{.offset = 1, .trailer = 2}>;
using GeniFrameReader = LengthFrameReader<255 + 4, FrameFormat<FrameHeader<0x24>, GeniLength>,
                                         FrameFormat<FrameHeader<0x26>, GeniLength>,
                                         FrameFormat<FrameHeader<0x27>, GeniLength>>;

inline uint16_t geni_crc16(const uint8_t *data, size_t length) {
  uint16_t value = 0xFFFF;
  for (size_t index = 0; index < length; index++) {
    value ^= static_cast<uint16_t>(data[index]) << 8;
    for (uint8_t bit = 0; bit < 8; bit++)
      value = (value & 0x8000) ? static_cast<uint16_t>((value << 1) ^ 0x1021) : static_cast<uint16_t>(value << 1);
  }
  return value ^ 0xFFFF;
}

inline uint16_t read_be16(const uint8_t *data) {
  return (static_cast<uint16_t>(data[0]) << 8) | data[1];
}

inline bool valid_geni_frame(std::span<const uint8_t> frame) {
  return frame.size() >= 6 && frame.size() == size_t(frame[1]) + 4 &&
         read_be16(frame.data() + frame.size() - 2) == geni_crc16(frame.data() + 1, frame.size() - 3);
}

// A complete, CRC-checked frame may belong to another exchange. Replies do not echo the requested ID.
inline std::optional<std::span<const uint8_t>> match_reply(std::span<const uint8_t> frame, const RequestSpec &request) {
  if (frame.size() < 8 || frame[0] != 0x24 || frame[2] != 0xF8 || frame[3] != 0xE7)
    return std::nullopt;

  if (request.kind == RequestKind::STRING) {
    const size_t encoded_length = frame[5];
    if (frame[4] != 0x07 || encoded_length < 1 || frame.size() != encoded_length + 8 || frame[5 + encoded_length] != 0)
      return std::nullopt;
    return frame.subspan(6, encoded_length - 1);
  }

  if (request.kind != RequestKind::OBJECT || frame.size() < 15 || frame[4] != 0x0A ||
      frame[5] != frame.size() - 8 || frame[10] != 0 || frame[11] != 0)
    return std::nullopt;
  const size_t length = frame[12];
  if (frame.size() != length + 15 || (request.expected_meta >= 0 && read_be16(&frame[6]) != request.expected_meta) ||
      read_be16(&frame[8]) != request.expected_type_version ||
      (request.expected_data_length >= 0 && length != static_cast<size_t>(request.expected_data_length)))
    return std::nullopt;
  return frame.subspan(13, length);
}

}  // namespace esphome::grundfos_lc231

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "esphome/core/frame_reader.h"

namespace esphome::grundfos_lc231 {

enum class RequestKind : uint8_t {
  OBJECT = 0,
  STRING,
  VERIFY_HISTORY,
  IDENTIFICATION,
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

// The link determines the sender and whether initial BLE identification reads
// use the broadcast address. A wired client addresses the discovered unit.
struct GeniRoute {
  uint8_t client;
  uint8_t unit;
  bool broadcast_identification;
  uint8_t continuation_delay_ms;
};

inline constexpr GeniRoute BLE_ROUTE{0xF8, 0xE7, true, 0};
inline constexpr uint8_t WIRED_CLIENT = 0x01;
inline constexpr GeniRoute wired_route(uint8_t unit) { return {WIRED_CLIENT, unit, false, 5}; }
inline constexpr std::array<uint8_t, 18> DISCOVERY_REQUEST{
    0x27, 0x0E, 0xFE, WIRED_CLIENT, 0x00, 0x02, 0x02, 0x03, 0x04, 0x02, 0x2E, 0x2F, 0x02, 0x02, 0x94, 0x95, 0xA2, 0xAA};

// GENIbus section 3.4, Figure 7. Source and reported unit address must agree.
// Accept only the family/type pair observed on the LC-231.
inline std::optional<uint8_t> discovery_address(std::span<const uint8_t> frame) {
  if (frame.size() != 18 || !valid_geni_frame(frame) || frame[0] != 0x24 || frame[2] != WIRED_CLIENT ||
      frame[3] < 0x20 || frame[3] > 0xE7 || frame[4] != 0 || frame[5] != 2 || frame[8] != 4 ||
      frame[9] != 2 || frame[10] != frame[3] || frame[12] != 2 || frame[13] != 2 || frame[14] != 48 || frame[15] != 2)
    return std::nullopt;
  return frame[3];
}

struct GeniRequest {
  std::array<uint8_t, 11> bytes{};
  size_t size;
};

inline GeniRequest build_get(const RequestSpec &spec, GeniRoute route) {
  const bool string = spec.kind == RequestKind::STRING;
  const bool broadcast = route.broadcast_identification && (string || spec.id == 0x59000F);
  const uint8_t destination = broadcast ? 0xFF : route.unit;
  GeniRequest request{};
  auto &b = request.bytes;
  if (string) {
    b = {0x27, 5, destination, route.client, 7, 1, uint8_t(spec.id)};
    request.size = 9;
  } else {
    b = {0x27, 7, destination, route.client, 10, 3, uint8_t(spec.id >> 16), uint8_t(spec.id >> 8), uint8_t(spec.id)};
    request.size = 11;
  }
  const uint16_t crc = geni_crc16(b.data() + 1, request.size - 3);
  b[request.size - 2] = crc >> 8;
  b[request.size - 1] = crc & 0xFF;
  return request;
}

// Unknown-item replies echo the string ID (Class 7) or data ID (Class 10).
inline const char *negative_reply(std::span<const uint8_t> frame, const RequestSpec &request,
                                  GeniRoute route = BLE_ROUTE) {
  if (frame.size() != 9 || frame[0] != 0x24 || frame[2] != route.client || frame[3] != route.unit)
    return nullptr;
  if (request.kind == RequestKind::STRING)
    return frame[4] == 7 && frame[5] == 0x81 && frame[6] == request.id ? "Unknown string ID" : nullptr;
  if (frame[4] != 10)
    return nullptr;
  if (frame[5] == 0x81 && frame[6] == (request.id >> 16))
    return "Unknown data item";
  if (frame[5] == 1 && frame[6] == 4)
    return "Operation failed";
  if (frame[5] == 1 && frame[6] == 2)
    return "Controller busy";
  return nullptr;
}

// A complete, CRC-checked frame may belong to another exchange. Replies do not echo the requested ID.
inline std::optional<std::span<const uint8_t>> match_reply(std::span<const uint8_t> frame, const RequestSpec &request,
                                                           GeniRoute route = BLE_ROUTE) {
  if (frame.size() < 8 || frame[0] != 0x24 || frame[2] != route.client || frame[3] != route.unit)
    return std::nullopt;

  if (request.kind == RequestKind::STRING) {
    const size_t encoded_length = frame[5];
    if (frame[4] != 0x07 || encoded_length < 1 || frame.size() != encoded_length + 8 || frame[5 + encoded_length] != 0)
      return std::nullopt;
    return frame.subspan(6, encoded_length - 1);
  }

  if (frame.size() < 9 || frame[4] != 0x0A || frame[5] > 0x3F || frame[5] != frame.size() - 8 || frame[6] != 0)
    return std::nullopt;
  if (request.kind == RequestKind::IDENTIFICATION) {
    if (request.id == 0x59000F && frame.size() == 61 && read_be16(&frame[7]) == 0x0105 &&
        frame[9] == 3 && read_be16(&frame[10]) == 0 && frame[12] == 123)
      return frame.subspan(13, 46);
    if ((request.id == 0x590010 && frame.size() == 61) || (request.id == 0x590011 && frame.size() == 34))
      return frame.subspan(7, frame.size() - 9);
    return std::nullopt;
  }
  if (frame.size() < 15 || frame[10] != 0 || frame[11] != 0)
    return std::nullopt;
  const size_t length = frame[12];
  if (frame.size() != length + 15 || (request.expected_meta >= 0 && read_be16(&frame[6]) != request.expected_meta) ||
      read_be16(&frame[8]) != request.expected_type_version ||
      (request.expected_data_length >= 0 && length != static_cast<size_t>(request.expected_data_length)))
    return std::nullopt;
  return frame.subspan(13, length);
}

}  // namespace esphome::grundfos_lc231

// Host test. Use ESPHome's headers and synthetic packets only.
#include "components/grundfos_lc231/geni_discovery.h"
#include "components/grundfos_lc231/geni_frame.h"

#include <cassert>
#include <vector>

using namespace esphome::grundfos_lc231;
using Bytes = std::vector<uint8_t>;

static Bytes packet(Bytes bytes) {
  bytes[1] = static_cast<uint8_t>(bytes.size() - 2);
  const auto crc = geni_crc16(bytes.data() + 1, bytes.size() - 1);
  bytes.push_back(crc >> 8);
  bytes.push_back(crc & 0xFF);
  return bytes;
}

static void check_discovery() {
  assert(valid_geni_frame(DISCOVERY_REQUEST));
  Bytes response{0x24, 0, 1, 0x20, 0, 2, 1, 0, 4, 2, 0x20, 0, 2, 2, 48, 2};
  assert(discovery_address(packet(response)) == 0x20);
  assert(!discovery_address(DISCOVERY_REQUEST));
  auto corrupt = packet(response);
  corrupt.back() ^= 1;
  assert(!discovery_address(corrupt));
  for (size_t i : {0, 2, 3, 4, 5, 8, 9, 10, 12, 13, 14, 15}) {
    auto other = response;
    other[i] ^= 1;
    assert(!discovery_address(packet(other)));
  }
  for (uint8_t invalid : {0x01, 0x1F, 0xE8, 0xFF}) {
    response[3] = response[10] = invalid;
    assert(!discovery_address(packet(response)));
  }

  GeniDiscovery discovery;
  using Action = GeniDiscovery::Action;
  // Startup spans millis() rollover and a burst of noise just before discovery.
  constexpr uint32_t boot = UINT32_MAX - 1000;
  discovery.start(boot);
  assert(!discovery.accepting(boot));
  assert(discovery.next(boot + 1999) == Action::WAIT);
  discovery.received(boot + 1999);
  assert(discovery.next(boot + 2098) == Action::WAIT);
  assert(discovery.next(boot + 2099) == Action::SEND);
  assert(discovery.accepting(boot + 3098));
  assert(!discovery.accepting(boot + 3099));
  assert(discovery.next(boot + 3099) == Action::TIMEOUT);
  assert(discovery.next(boot + 24098) == Action::WAIT);
  assert(discovery.next(boot + 24099) == Action::SEND);
  discovery.start(boot + 25000, true);
  assert(!discovery.accepting(boot + 25000));
  assert(discovery.next(boot + 45999) == Action::WAIT);
  assert(discovery.next(boot + 46000) == Action::SEND);
}

static void check_routes() {
  auto get = [](RequestSpec spec, GeniRoute route) {
    const auto request = build_get(spec, route);
    return Bytes(request.bytes.begin(), request.bytes.begin() + request.size);
  };
  const RequestSpec product{RequestKind::STRING, 1, -1, 0, -1};
  const RequestSpec identification{RequestKind::IDENTIFICATION, 0x59000F, 0, 0, 46};
  const RequestSpec level{RequestKind::OBJECT, 0x5A0003, 1, 0x0901, 13};
  const auto wired = wired_route(0xE7);
  assert(get(product, BLE_ROUTE) == Bytes({0x27, 5, 0xFF, 0xF8, 7, 1, 1, 0x54, 0x4F}));
  assert(get(product, wired) == Bytes({0x27, 5, 0xE7, 1, 7, 1, 1, 0x3E, 2}));
  assert(get(level, wired) == Bytes({0x27, 7, 0xE7, 1, 10, 3, 0x5A, 0, 3, 0x39, 0xC0}));
  assert(get({RequestKind::OBJECT, 0x5D0001, 0, 0, -1}, BLE_ROUTE) ==
         Bytes({0x27, 7, 0xE7, 0xF8, 10, 3, 0x5D, 0, 1, 0x45, 0x4C}));
  assert(get(identification, BLE_ROUTE)[2] == 0xFF);
  assert(get({RequestKind::IDENTIFICATION, 0x590010, 0, 0, 52}, BLE_ROUTE)[2] == 0xE7);
  for (auto spec : {product, identification, level}) {
    auto request = get(spec, wired_route(0x20));
    assert(request[2] == 0x20 && request[3] == 1 && valid_geni_frame(request));
  }
  const auto reply = packet({0x24, 0, 1, 0xE7, 7, 2, 'A', 0});
  assert(match_reply(reply, product, wired));
  assert(!match_reply(reply, product, BLE_ROUTE));
  assert(!match_reply(reply, product, wired_route(0x20)));
  const auto failure = packet({0x24, 0, 1, 0xE7, 10, 1, 4});
  assert(negative_reply(failure, level, wired));
  assert(!negative_reply(failure, level, BLE_ROUTE));
  assert(!negative_reply(failure, level, wired_route(0x20)));
  const RequestSpec profile{RequestKind::STRING, 0x3D, -1, 0, -1};
  const auto unsupported = packet({0x24, 0, 1, 0xE7, 7, 0x81, 0x3D});
  assert(negative_reply(unsupported, profile, wired));
  assert(!negative_reply(unsupported, profile, BLE_ROUTE));
  assert(!negative_reply(unsupported, product, wired));
  assert(!negative_reply(unsupported, level, wired));
  assert(!match_reply(unsupported, profile, wired));
}

int main() {
  check_discovery();
  check_routes();
  // Independent CRC vectors from docs/protocol.md.
  assert(valid_geni_frame(Bytes{0x27, 5, 0xFF, 0xF8, 7, 1, 1, 0x54, 0x4F}));
  assert(valid_geni_frame(Bytes{0x27, 7, 0xE7, 0xF8, 10, 3, 0x5D, 0, 1, 0x45, 0x4C}));
  const RequestSpec string_request{RequestKind::STRING, 1, -1, 0, -1};
  const RequestSpec object_request{RequestKind::OBJECT, 0x5E0000, 1, 0x0801, 2};
  const auto reply = packet({0x24, 0, 0xF8, 0xE7, 7, 3, 'O', 'K', 0});
  const auto object = packet({0x24, 0, 0xF8, 0xE7, 10, 9, 0, 1, 8, 1, 0, 0, 2, 0x24, 0x27});
  assert(!valid_geni_frame(Bytes{0x24, 0, 0, 0}));
  assert(!valid_geni_frame(std::span(reply).first(reply.size() - 1)));
  assert(!match_reply(packet({0x26, 0, 0xF8, 0xE7, 7, 1, 0}), string_request));
  const auto payload = match_reply(object, object_request);
  assert(payload && payload->size() == 2 && (*payload)[0] == 0x24 && (*payload)[1] == 0x27);
  assert(!match_reply(object, string_request));
  assert(!match_reply(reply, object_request));
  const RequestSpec bundle{RequestKind::IDENTIFICATION, 0x59000F, 0, 0, 46};
  Bytes head{0x24, 0, 0xF8, 0xE7, 10, 53, 0, 1, 5, 3, 0, 0, 123};
  head.resize(59);
  assert(match_reply(packet(head), bundle)->size() == 46);
  head[12] = 122;
  assert(!match_reply(packet(head), bundle));
  Bytes continuation{0x24, 0, 0xF8, 0xE7, 10, 53, 0};
  continuation.resize(59);
  assert(match_reply(packet(continuation), {RequestKind::IDENTIFICATION, 0x590010, 0, 0, 52})->size() == 52);
  assert(!match_reply(packet(continuation), {RequestKind::IDENTIFICATION, 0x590011, 0, 0, 25}));
  assert(negative_reply(packet({0x24, 0, 0xF8, 0xE7, 10, 1, 4}), object_request));
  assert(negative_reply(packet({0x24, 0, 0xF8, 0xE7, 10, 0x81, 0x5E}), object_request));
  assert(!negative_reply(packet({0x24, 0, 0xF8, 0xE7, 10, 0x81, 0x4D}), object_request));
  assert(!negative_reply(packet({0x24, 0, 0xF8, 0xE7, 10, 1, 4}), string_request));
  // A nonzero acknowledgement cannot be a 64-byte success, even for a variable-length object.
  Bytes wrong_ack{0x24, 0, 0xF8, 0xE7, 10, 0x40, 0, 2, 0x3A, 1, 0, 0, 57};
  wrong_ack.resize(70);
  assert(!match_reply(packet(wrong_ack), {RequestKind::OBJECT, 0x580000, 2, 0x3A01, -1}));
  for (size_t i : {2, 3, 4, 5, 7, 8, 9, 10, 11, 12}) {
    Bytes wrong(object.begin(), object.end() - 2);
    wrong[i] ^= 1;
    assert(!match_reply(packet(wrong), object_request));
  }
  assert(!match_reply(packet({0x24, 0, 0xF8, 0xE7, 7, 1, 'X'}), string_request));
  const auto empty = packet({0x24, 0, 0xF8, 0xE7, 7, 1, 0});
  assert(match_reply(empty, string_request).value().empty());
  assert(!negative_reply(empty, string_request));

  GeniFrameReader reader;
  std::vector<Bytes> results;
  auto handle = [&](const uint8_t *data, size_t length) {
    const std::span<const uint8_t> frame(data, length);
    if (!valid_geni_frame(frame))
      return false;
    if (auto value = match_reply(frame, string_request))
      results.emplace_back(value->begin(), value->end());
    return true;
  };
  auto feed = [&](std::span<const uint8_t> chunk) {
    for (auto byte : chunk)
      reader.feed(byte, handle);
  };
  const Bytes ok{'O', 'K'};
  for (size_t split = 1; split < reply.size(); ++split) {
    feed(std::span(reply).first(split));
    assert(results.empty());
    feed(std::span(reply).subspan(split));
    assert(results.size() == 1 && results.back() == ok);
    results.clear();
  }

  // Noise, corrupt CRC, a valid unrelated object, then two replies in one notification.
  Bytes stream{0, 0x11};
  stream.insert(stream.end(), reply.begin(), reply.end());
  stream.back() ^= 1;
  for (const auto *frame : {&object, &reply, &empty})
    stream.insert(stream.end(), frame->begin(), frame->end());
  feed(stream);
  assert(results.size() == 2 && results[0] == ok && results[1].empty());
  results.clear();

  // A CRC-valid unrelated frame must consume its payload, even when it contains a reply.
  Bytes nested{0x26, 0, 0xF8, 0xE7};
  nested.insert(nested.end(), reply.begin(), reply.end());
  nested = packet(nested);
  feed(nested);
  assert(results.empty());
  // Rejecting the outer CRC lets the reader resynchronize on the embedded reply.
  nested.back() ^= 1;
  feed(nested);
  assert(results.size() == 1 && results.back() == ok);
  results.clear();

  // A corrupt length hides a valid reply until the request deadline.
  feed(Bytes{0x24, 0xFF, 0xF8, 0xE7});
  feed(reply);
  assert(results.empty());
  reader.flush(handle);
  assert(results.size() == 1 && results.back() == ok);
  results.clear();

  // Resetting between exchanges drops an incomplete notification.
  feed(std::span(reply).first(4));
  reader.reset();
  feed(std::span(reply).subspan(4));
  assert(results.empty());
  Bytes large{0x24, 0, 0xF8, 0xE7, 7, 251};
  large.resize(256, 'x');
  large.push_back(0);
  feed(packet(large));
  assert(results.size() == 1 && results.back() == Bytes(250, 'x'));
}

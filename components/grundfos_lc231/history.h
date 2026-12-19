#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace esphome::grundfos_lc231 {

struct EventRecord {
  uint16_t event_id;
  uint16_t code;
  uint8_t source;
  uint8_t device;
  uint8_t condition;
  uint32_t timestamp;
  uint16_t detail;
};

struct EventCheckpoint {
  uint32_t alarms{0};
  uint32_t warnings{0};
  uint32_t gaps{0};
  uint16_t latest{0};
  uint16_t announced{0};
  bool operator==(const EventCheckpoint &) const = default;
};

// The physical order of the slots changes as the ring wraps. Index by age
// relative to the metadata, and commit only a complete, stable snapshot.
struct EventHistory {
  static constexpr uint16_t CAPACITY = 40;
  std::array<EventRecord, CAPACITY> records{};
  uint16_t latest{0};
  uint16_t count{0};
  uint64_t received{0};
  bool failed{false};

  void begin(uint16_t head, uint16_t size, uint16_t capacity) {
    latest = head;
    count = size;
    received = 0;
    failed = capacity != CAPACITY || size > CAPACITY;
  }
  void add(const EventRecord &record) {
    const uint16_t age = latest - record.event_id;
    if (failed || age >= count || (record.condition == 0 && record.code == 0 && record.timestamp == 0))
      return;
    const uint64_t bit = uint64_t{1} << age;
    if (received & bit)
      failed = true;
    received |= bit;
    records[age] = record;
  }
  bool complete(uint16_t head, uint16_t size, uint16_t capacity) const {
    return !failed && latest == head && count == size && capacity == CAPACITY &&
           received == (uint64_t{1} << count) - 1;
  }

  EventCheckpoint reconcile(std::optional<EventCheckpoint> previous) const {
    EventCheckpoint next = previous.value_or(EventCheckpoint{});
    next.latest = latest;
    const uint16_t delta = previous ? latest - previous->latest : 0;
    const uint16_t backlog = latest - next.announced;
    if (!previous) {
      next.announced = latest;  // Initial discovery must not alert on old events.
    } else if (delta >= 0x8000) {
      // Reset or ambiguous jump. Establish a new baseline, never invent occurrences.
      ++next.gaps;
      next.announced = latest;
      return next;
    } else if (delta > count || backlog > count) {
      ++next.gaps;
      next.announced = latest - count;
    }
    for (uint16_t age = 0; age < delta && age < count; ++age) {
      next.alarms += records[age].condition == 1;
      next.warnings += records[age].condition == 3;
    }
    return next;
  }

  const EventRecord *next_event(const EventCheckpoint &checkpoint) const {
    const uint16_t pending = latest - checkpoint.announced;
    return checkpoint.latest == latest && pending && pending <= count ? &records[pending - 1] : nullptr;
  }
};

}  // namespace esphome::grundfos_lc231

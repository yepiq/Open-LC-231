#pragma once

#include "geni_frame.h"

namespace esphome::grundfos_lc231 {

inline constexpr RequestSpec SESSION_REQUESTS[] = {
    {RequestKind::STRING, 0x01, -1, 0, -1},
    {RequestKind::STRING, 0x08, -1, 0, -1},
    {RequestKind::STRING, 0x09, -1, 0, -1},
    {RequestKind::STRING, 0x0A, -1, 0, -1},
    {RequestKind::STRING, 0x11, -1, 0, -1},
    {RequestKind::STRING, 0x14, -1, 0, -1},
    {RequestKind::STRING, 0x32, -1, 0, -1},
    {RequestKind::STRING, 0x34, -1, 0, -1},
    {RequestKind::STRING, 0x3A, -1, 0, -1},
    {RequestKind::OBJECT, 0x5A0000, 0x0000, 0xED05, 37},
    {RequestKind::OBJECT, 0x560001, 0x0000, 0xE301, 4},
    {RequestKind::OBJECT, 0x5B0001, 0x0001, 0x0301, 3},
    {RequestKind::OBJECT, 0x5B0002, 0x0001, 0x7C01, 9},
    {RequestKind::OBJECT, 0x5E0000, 0x0001, 0x0801, 2},
    {RequestKind::OBJECT, 0x5E0001, 0x0001, 0x0B01, 2},
    {RequestKind::OBJECT, 0x5E0002, 0x0001, 0x0D01, 3},
    {RequestKind::OBJECT, 0x5E0003, 0x0001, 0x0D01, 7},
    {RequestKind::OBJECT, 0x5E0004, 0x0001, 0x1701, 1},
    {RequestKind::OBJECT, 0x5E0064, 0x0001, 0x4101, 10},
    {RequestKind::OBJECT, 0x5E0066, 0x0001, 0x4301, 10},
    {RequestKind::OBJECT, 0x5E0067, 0x0002, 0x4D01, 2},
};

inline constexpr RequestSpec FAST_REQUESTS[] = {
    {RequestKind::OBJECT, 0x5A0003, 0x0001, 0x0901, 13},
    {RequestKind::OBJECT, 0x570045, 0x0001, 0x0002, 41},
    {RequestKind::OBJECT, 0x570047, 0x0002, 0x6801, 8},
    {RequestKind::OBJECT, 0x570085, 0x0001, 0x0002, 41},
    {RequestKind::OBJECT, 0x570087, 0x0002, 0x6801, 8},
};

inline constexpr RequestSpec REGULAR_REQUESTS[] = {
    {RequestKind::OBJECT, 0x560000, 0x0000, 0xE401, 6},
    {RequestKind::OBJECT, 0x520C00, 0x0000, 0xF502, 21},
    {RequestKind::OBJECT, 0x570001, 0x0000, 0xE801, 38},
    {RequestKind::OBJECT, 0x5D0000, 0x0000, 0xF701, 12},
    {RequestKind::OBJECT, 0x5D0001, 0x0000, 0xF802, 28},
    {RequestKind::OBJECT, 0x5D0002, 0x0000, 0xF802, 28},
    {RequestKind::OBJECT, 0x5D0051, 0x0001, 0x6001, 12},
    {RequestKind::OBJECT, 0x5D0052, 0x0001, 0x6001, 12},
    {RequestKind::OBJECT, 0x5D0093, 0x0001, 0x1403, 13},
    {RequestKind::OBJECT, 0x5D00D3, 0x0001, 0x1103, 12},
    {RequestKind::OBJECT, 0x5D00D4, 0x0001, 0x1103, 12},
    {RequestKind::OBJECT, 0x5E0065, 0x0001, 0x4201, 12},
    {RequestKind::OBJECT, 0x580000, -1, 0x3A01, -1},
    {RequestKind::OBJECT, 0x58000B, -1, 0x3A01, -1},
};

inline constexpr uint32_t HISTORY_FIRST = 0x5827D8;
inline constexpr uint32_t HISTORY_LAST = 0x5827FF;

// Select only after the previous exchange has finished. Replies carry no request ID.
class PollSchedule {
 public:
  void set_intervals(uint32_t fast, uint32_t regular, uint32_t slow) {
    fast_interval = fast;
    regular_interval = regular;
    slow_interval = slow;
  }

  void start(uint32_t now) {
    fast_ = {};
    background_ = SESSION_REQUESTS;
    next_fast_ = next_regular_ = next_slow_ = now;
    history_ = 0;
    yield_fast_ = check_history_ = false;
  }

  void start_history() { history_ = HISTORY_FIRST; }

  std::optional<RequestSpec> next(uint32_t now) {
    // When the link is slower than a fast batch, let background work advance too.
    if (fast_.empty() && !yield_fast_ && due(now, next_fast_)) {
      fast_ = FAST_REQUESTS;
      next_fast_ = now + fast_interval;
    }
    if (!fast_.empty()) {
      auto request = take_(fast_);
      yield_fast_ = fast_.empty();
      return request;
    }
    yield_fast_ = false;

    if (!background_.empty())
      return take_(background_);
    // Let a due regular batch interrupt even a slow history scan. After the
    // batch, give the history cursor one turn before another regular batch.
    if (!check_history_ && due(now, next_regular_)) {
      background_ = REGULAR_REQUESTS;
      next_regular_ = now + regular_interval;
      check_history_ = true;
      return take_(background_);
    }
    check_history_ = false;
    if (history_ != 0) {
      if (history_ <= HISTORY_LAST)
        return RequestSpec{RequestKind::OBJECT, history_++, 0x0000, 0xF402, 13};
      history_ = 0;
      return RequestSpec{RequestKind::EVENT_SCAN_COMPLETE, 0, 0, 0, 0};
    }

    if (due(now, next_slow_)) {
      next_slow_ = now + slow_interval;
      return RequestSpec{RequestKind::OBJECT, 0x5827D7, 0x0000, 0xF301, 7};
    }
    return std::nullopt;
  }

  static bool due(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }

  uint32_t fast_interval{2000};
  uint32_t regular_interval{30000};
  uint32_t slow_interval{300000};

 private:
  static RequestSpec take_(std::span<const RequestSpec> &batch) {
    const auto request = batch.front();
    batch = batch.subspan(1);
    return request;
  }

  std::span<const RequestSpec> fast_{};
  std::span<const RequestSpec> background_{};
  uint32_t next_fast_{0};
  uint32_t next_regular_{0};
  uint32_t next_slow_{0};
  uint32_t history_{0};
  bool yield_fast_{false};
  bool check_history_{false};
};

}  // namespace esphome::grundfos_lc231

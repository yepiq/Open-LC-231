#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

namespace esphome::grundfos_lc231 {

struct PumpTotals {
  uint32_t starts;
  uint32_t seconds;
};

// Only 0000 is established as clear. Preserve unknown for any other empty form.
inline std::optional<bool> active_condition(std::span<const uint8_t> data) {
  for (auto byte : data)
    if (byte != 0)
      return true;
  if (data.size() == 2)
    return false;
  return std::nullopt;
}

inline bool valid_identification(std::span<const uint8_t> data, uint8_t address = 0xE7) {
  if (data.size() != 123 || data[0] != address || data[1] > 99 || data[2] == 0 || data[2] > 53)
    return false;
  size_t offset = 10;
  for (int i = 0; i < 6; ++i) {
    if (offset + 2 > data.size())
      return false;
    const size_t size = (data[offset] << 8) | data[offset + 1];
    offset += size + 2;
    if (offset > data.size() || (size && data[offset - 1] != 0))
      return false;
  }
  return offset == data.size() - 1 && data.back() == 0;
}

inline bool valid_lock_record(std::span<const uint8_t> data) {
  return data.size() >= 3 && data.size() - 3 == size_t((data[1] << 8) | data[2]);
}

struct Energy {
  double system_j;
  double pump_1_j;
  double pump_2_j;

  bool balanced() const {
    // Permit rounding at binary64 precision, before conversion to ESPHome's float state.
    return std::abs(system_j - (pump_1_j + pump_2_j)) <= 1e-6 + system_j * 1e-12;
  }
};

inline std::optional<Energy> decode_energy(std::span<const uint8_t> data) {
  if (data.size() != 38)
    return std::nullopt;
  // Both pump values are unaligned. Read the wire bytes in big-endian order.
  auto value = [&](size_t offset) {
    uint64_t bits = 0;
    for (size_t i = 0; i < 8; ++i)
      bits = (bits << 8) | data[offset + i];
    double decoded;
    static_assert(sizeof(decoded) == sizeof(bits));
    std::memcpy(&decoded, &bits, sizeof(decoded));
    return decoded;
  };
  Energy energy{value(0), value(18), value(30)};
  for (auto joules : {energy.system_j, energy.pump_1_j, energy.pump_2_j}) {
    if (!std::isfinite(joules) || joules < 0 || joules / 3600000.0 > std::numeric_limits<float>::max())
      return std::nullopt;
  }
  return energy;
}

inline bool is_leap_year(uint16_t year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

inline uint8_t days_in_month(uint16_t year, uint8_t month) {
  static constexpr uint8_t DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12)
    return 0;
  if (month == 2 && is_leap_year(year))
    return 29;
  return DAYS[month - 1];
}

inline uint8_t iso_weekday(uint16_t year, uint8_t month, uint8_t day) {
  static constexpr uint8_t MONTH_OFFSETS[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (year == 0 || year > 9999 || day < 1 || day > days_in_month(year, month))
    return 0;
  uint32_t y = year - (month < 3);
  const uint8_t sunday_based = (y + y / 4 - y / 100 + y / 400 + MONTH_OFFSETS[month - 1] + day) % 7;
  return sunday_based == 0 ? 7 : sunday_based;
}

inline uint8_t transition_day(uint16_t year, uint8_t month, uint8_t weekday, uint8_t week) {
  const uint8_t month_days = days_in_month(year, month);
  if (month_days == 0 || weekday < 1 || weekday > 7 || week < 1 || week > 5)
    return 0;

  if (week == 5) {
    const uint8_t last_weekday = iso_weekday(year, month, month_days);
    return month_days - (last_weekday + 7 - weekday) % 7;
  }

  const uint8_t first_weekday = iso_weekday(year, month, 1);
  const uint8_t day = 1 + (weekday + 7 - first_weekday) % 7 + (week - 1) * 7;
  return day <= month_days ? day : 0;
}

// Test the seasonal interpretation independently of the reported byte. Do not infer
// anything from repeated or missing local hours on a transition date.
inline std::optional<uint8_t> seasonal_code(uint16_t year, uint8_t month, uint8_t day, const uint8_t *dst) {
  if (!iso_weekday(year, month, day))
    return std::nullopt;
  if (dst[0] == 0)
    return 0;
  const auto start = transition_day(year, dst[1], dst[2], dst[3]);
  const auto end = transition_day(year, dst[5], dst[6], dst[7]);
  if (dst[0] != 1 || start == 0 || end == 0 || dst[4] > 23 || dst[8] > 23)
    return std::nullopt;
  const int now = month * 100 + day;
  const int first = dst[1] * 100 + start;
  const int last = dst[5] * 100 + end;
  if (now == first || now == last || first == last)
    return std::nullopt;
  const bool active = first < last ? (now > first && now < last) : (now > first || now < last);
  return active ? 1 : 2;
}

// One slot per ISO weekday. A contradictory observation stays visible until reboot.
struct WeekdayEvidence {
  char flags[8] = "-------";

  bool observe(uint8_t weekday, uint8_t flag) {
    if (weekday < 1 || weekday > 7)
      return false;
    char &slot = flags[weekday - 1];
    const char observed = flag <= 1 ? '0' + flag : '!';
    if (slot == '-')
      slot = observed;
    else if (slot != observed)
      slot = '!';
    return flag == (weekday <= 5 ? 1 : 0);
  }
};

// Each check describes an observable relationship, independent of a proposed field name.
enum class Check : uint8_t {
  ENERGY, WEEKDAY, CLOCK_FIELDS, SEASON, VOLTAGE, CIO, LIMIT_1, LIMIT_2, MOTOR_1, MOTOR_2, COUNTER_1, COUNTER_2, SERVICE, COUNT
};

struct Evidence {
  enum Result : uint8_t { UNSEEN, MATCH, DIFFERENCE };
  std::array<Result, static_cast<size_t>(Check::COUNT)> results{};

  bool observe(Check check, bool match) {
    auto &result = results[static_cast<size_t>(check)];
    if (result == DIFFERENCE || (match && result == MATCH))
      return false;
    result = match ? MATCH : DIFFERENCE;
    return true;
  }
};

}  // namespace esphome::grundfos_lc231

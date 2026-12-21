#include "components/grundfos_lc231/observations.h"

#include <bit>
#include <cassert>
#include <string_view>

using namespace esphome::grundfos_lc231;

int main() {
  assert(!active_condition({}).has_value());
  assert(!active_condition(std::array<uint8_t, 1>{0}).has_value());
  assert(!active_condition(std::array<uint8_t, 4>{}).has_value());
  assert(active_condition(std::array<uint8_t, 2>{0, 0}) == false);
  assert(active_condition(std::array<uint8_t, 2>{0, 9}) == true);
  assert(active_condition(std::array<uint8_t, 4>{0, 0, 1, 0}) == true);
  std::array<uint8_t, 123> bundle{};
  bundle[0] = 0xE7;
  bundle[1] = 20;
  bundle[2] = 52;
  bundle[11] = 100;
  assert(valid_identification(bundle));
  assert(!valid_identification(bundle, 0x20));
  bundle[0] = 0x20;
  assert(valid_identification(bundle, 0x20));
  bundle[0] = 0xE7;
  bundle[11] = 101;
  assert(!valid_identification(bundle));
  assert(!valid_identification(std::span(bundle).first(122)));
  assert(valid_lock_record(std::array<uint8_t, 3>{0, 0, 0}));
  assert(!valid_lock_record(std::array<uint8_t, 3>{1, 0, 4}));
  // Synthetic 1.5 kWh = 0.5 kWh + 1 kWh, with nonzero unknown bytes.
  std::array<uint8_t, 38> frame;
  frame.fill(0xAA);
  auto put = [&](size_t offset, double value) {
    auto bits = std::bit_cast<uint64_t>(value);
    for (unsigned i = 0; i < 8; ++i)
      frame[offset + i] = bits >> (56 - 8 * i);
  };
  put(0, 5400000.0);
  put(18, 1800000.0);
  put(30, 3600000.0);
  auto energy = decode_energy(frame);
  assert(energy && energy->balanced());
  assert(energy->system_j == 5400000.0 && energy->pump_1_j == 1800000.0 && energy->pump_2_j == 3600000.0);
  assert(!decode_energy(std::span(frame).first(37)));
  put(30, 3600000.625);
  assert(!decode_energy(frame).value().balanced());
  for (double invalid : {-1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::max()}) {
    put(30, invalid);
    assert(!decode_energy(frame));
  }
  frame.fill(0);
  assert(decode_energy(frame).value().balanced());

  WeekdayEvidence observations;
  for (int day = 1; day <= 7; ++day) {
    const auto weekday = iso_weekday(2024, 1, day);
    assert(weekday == day);
    assert(observations.observe(weekday, day <= 5));
  }
  assert(std::string_view(observations.flags) == "1111100");
  assert(!observations.observe(7, 1));
  assert(observations.observe(7, 0));
  assert(!observations.observe(6, 3));
  assert(!observations.observe(0, 0));
  assert(std::string_view(observations.flags) == "11111!!");
  assert(iso_weekday(2024, 2, 29) == 4);
  assert(iso_weekday(2023, 2, 29) == 0);
  assert(iso_weekday(2024, 0, 1) == 0);
  assert(iso_weekday(2024, 13, 1) == 0);
  assert(iso_weekday(2024, 2, 0) == 0);

  const uint8_t disabled[10]{};
  const uint8_t north[] = {1, 3, 7, 5, 3, 10, 7, 5, 4, 60};
  const uint8_t south[] = {1, 10, 7, 1, 2, 4, 7, 1, 3, 60};
  assert(seasonal_code(2026, 8, 1, disabled) == 0);
  assert(seasonal_code(2026, 8, 1, north) == 1);
  assert(seasonal_code(2026, 12, 1, north) == 2);
  assert(!seasonal_code(2026, 10, 25, north));
  assert(!seasonal_code(2026, 3, 29, north));
  assert(seasonal_code(2026, 1, 1, south) == 1);
  assert(seasonal_code(2026, 7, 1, south) == 2);

  Evidence evidence;
  assert(evidence.observe(Check::ENERGY, true));
  assert(!evidence.observe(Check::ENERGY, true));
  assert(evidence.observe(Check::ENERGY, false));
  assert(!evidence.observe(Check::ENERGY, true));
  assert(evidence.results[static_cast<size_t>(Check::ENERGY)] == Evidence::DIFFERENCE);
  assert(evidence.results[static_cast<size_t>(Check::VOLTAGE)] == Evidence::UNSEEN);
}

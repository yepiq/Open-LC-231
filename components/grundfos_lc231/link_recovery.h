#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace esphome::grundfos_lc231 {

// Hold this client out of advertisement matching until the retry is due.
// DISCONNECT and CLOSE can both arrive for one physical loss.
class LinkRecovery {
 public:
  enum class Action { WAIT, RESTART_BLE, RESUME };

  bool fail(uint32_t now) {
    if (this->waiting_)
      return false;
    this->waiting_ = true;
    this->failed_at_ = now;
    if (this->failures_ < 7)
      ++this->failures_;
    return true;
  }

  uint32_t delay_ms() const {
    return this->failures_ ? std::min(uint32_t{300000}, uint32_t{5000} << (this->failures_ - 1)) : 0;
  }

  Action next(uint32_t now, bool idle) {
    if (!this->waiting_ || !idle)
      return Action::WAIT;
    // Let ESPHome finish closing the GATT connection before restarting the radio.
    if (this->failures_ >= 3 && (!this->last_restart_ || now - *this->last_restart_ >= 1800000)) {
      this->last_restart_ = now;
      return Action::RESTART_BLE;
    }
    if (now - this->failed_at_ < this->delay_ms())
      return Action::WAIT;
    this->waiting_ = false;
    return Action::RESUME;
  }

  bool waiting() const { return this->waiting_; }
  bool recovering() const { return this->failures_ != 0; }

  // A GATT connection or a successful pairing alone does not establish recovery.
  void reset() {
    this->failures_ = 0;
    this->waiting_ = false;
  }

 protected:
  uint8_t failures_{0};
  bool waiting_{false};
  uint32_t failed_at_{0};
  std::optional<uint32_t> last_restart_;
};

}  // namespace esphome::grundfos_lc231

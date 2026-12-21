#pragma once

#include <cstdint>

namespace esphome::grundfos_lc231 {

// A dedicated port can still see boot bytes or an incomplete frame. Drain RX
// before discovery. Count only complete replies within the active attempt.
class GeniDiscovery {
 public:
  enum class Action { WAIT, SEND, TIMEOUT };

  void start(uint32_t now, bool reconnect = false) {
    // An individually addressed poll can suppress discovery for 20 seconds.
    this->waiting_ = false;
    this->since_ = this->last_rx_ = now;
    this->delay_ = reconnect ? RETRY_MS : 2000;
  }
  void received(uint32_t now) { this->last_rx_ = now; }
  bool accepting(uint32_t now) const { return this->waiting_ && now - this->since_ < 1000; }
  Action next(uint32_t now) {
    if (this->waiting_) {
      if (this->accepting(now))
        return Action::WAIT;
      this->waiting_ = false;
      this->since_ = now;
      this->delay_ = RETRY_MS;
      return Action::TIMEOUT;
    }
    if (now - this->since_ < this->delay_ || now - this->last_rx_ < 100)
      return Action::WAIT;
    this->waiting_ = true;
    this->since_ = now;
    return Action::SEND;
  }

 protected:
  static constexpr uint32_t RETRY_MS = 21000;
  bool waiting_{false};
  uint32_t since_{0};
  uint32_t last_rx_{0};
  uint32_t delay_{2000};
};

}  // namespace esphome::grundfos_lc231

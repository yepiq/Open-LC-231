#include "lc231_uart.h"

#ifdef USE_LC231_UART
#include "esphome/core/log.h"

namespace esphome::grundfos_lc231 {

ESPHOME_LOG_TAG(TAG, "grundfos_lc231.uart");

void GrundfosLC231UART::setup() {
  GrundfosLC231Component::setup();
  this->discovery_.start(millis());
}

bool GrundfosLC231UART::service_transport_(uint32_t now) {
  // Bound the work per loop even if the line is noisy.
  uint8_t byte;
  for (size_t i = 0; i < 256 && this->available() && this->read_byte(&byte); ++i) {
    this->discovery_.received(now);
    if (this->ready_ || this->discovery_.accepting(now))
      this->feed_bytes_(&byte, 1);
  }
  if (this->ready_)
    return true;

  switch (this->discovery_.next(now)) {
    case GeniDiscovery::Action::SEND:
      this->frame_reader_.reset();
      this->publish_text_(PROTOCOL_STATUS, "Discovering");
      this->write_array(DISCOVERY_REQUEST.data(), DISCOVERY_REQUEST.size());
      break;
    case GeniDiscovery::Action::TIMEOUT:
      ++this->reply_timeouts_;
      this->record_error_("GENIbus discovery timeout");
      break;
    case GeniDiscovery::Action::WAIT:
      break;
  }
  return false;
}

void GrundfosLC231UART::handle_handshake_(std::span<const uint8_t> frame) {
  const auto unit = discovery_address(frame);
  if (!unit)
    return;
  if (this->route_.unit != *unit) {
    this->route_.unit = *unit;
    this->load_checkpoint_(0x4C435500U | *unit);
    this->history_valid_ = false;
  }
  this->publish_sensor_(UNIT_ADDRESS, *unit);
  this->publish_sensor_(UNIT_FAMILY, frame[14]);
  this->publish_sensor_(UNIT_TYPE, frame[15]);
  this->become_ready_();
  this->next_request_at_ = millis() + 50;
  ESP_LOGI(TAG, "Discovered LC-231 at 0x%02X", unsigned(*unit));
}

bool GrundfosLC231UART::write_frame_(std::span<uint8_t> frame) {
  this->write_array(frame.data(), frame.size());
  return true;
}

void GrundfosLC231UART::reset_transport_() { this->discovery_.start(millis(), true); }

void GrundfosLC231UART::fail_link_(const std::string &message) {
  this->reset_connection_state_();
  this->record_error_(message);
}

}  // namespace esphome::grundfos_lc231
#endif

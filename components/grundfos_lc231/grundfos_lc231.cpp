#include "grundfos_lc231.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::grundfos_lc231 {

ESPHOME_LOG_TAG(TAG, "grundfos_lc231");
namespace espbt = esphome::esp32_ble_tracker;

void GrundfosLC231Component::setup() {
  this->publish_binary_(CONNECTED, false);
  this->publish_sensor_(PROTOCOL_ERRORS, 0);
  this->publish_sensor_(RECONNECTIONS, 0);
  this->publish_sensor_(REPLY_TIMEOUTS, 0);
  this->publish_text_(PROTOCOL_STATUS, "Disconnected");
  this->publish_binary_(MONITORING_AVAILABLE, false);
  this->publish_text_(HISTORY_STATUS, "Waiting");
  const uint64_t address = this->parent()->get_address();
  const uint32_t key = 0x4C433201U ^ uint32_t(address) ^ uint32_t(address >> 32);
  this->history_preference_ = global_preferences->make_preference<EventCheckpoint>(key);
  EventCheckpoint saved{};
  if (this->history_preference_.load(&saved))
    this->checkpoint_ = saved;
}

void GrundfosLC231Component::dump_config() {
  ESP_LOGCONFIG(TAG, "Grundfos LC-231:");
  ESP_LOGCONFIG(TAG, "  Fast update interval: %" PRIu32 " ms", this->polls_.fast_interval);
  ESP_LOGCONFIG(TAG, "  Regular update interval: %" PRIu32 " ms", this->polls_.regular_interval);
  ESP_LOGCONFIG(TAG, "  Slow update interval: %" PRIu32 " ms", this->polls_.slow_interval);
  ESP_LOGCONFIG(TAG, "  Scope: read-only Class 0x07 string and Class 0x0A object requests");
}

void GrundfosLC231Component::loop() {
  const uint32_t now = millis();

  if (this->sensors_[LAST_POLL_AGE] && this->last_poll_at_ && PollSchedule::due(now, this->next_age_update_)) {
    this->publish_sensor_(LAST_POLL_AGE, (millis_64() - this->last_poll_at_) / 1000);
    this->next_age_update_ = now + (this->ready_ ? 10000 : 300000);
  }
  this->replay_history_(now);
  if (this->errors_pending_)
    this->publish_error_counts_(now);

  auto *ble = esp32_ble::global_ble;
  if (!ble->is_active())
    return;
  if (this->ble_disabled_) {
    this->ble_disabled_ = false;
    this->publish_text_(PROTOCOL_STATUS, "Disconnected");
  }
  if (this->recovery_.waiting()) {
    switch (this->recovery_.next(now, this->parent()->state() == espbt::ClientState::IDLE)) {
      case LinkRecovery::Action::RESTART_BLE:
        ESP_LOGW(TAG, "Repeated BLE failures, restarting Bluetooth and keeping the bond");
        this->restarting_ble_ = true;
        ble->disable();
        return;
      case LinkRecovery::Action::RESUME:
        this->parent()->set_enabled(true);
        break;
      case LinkRecovery::Action::WAIT:
        return;
    }
  }
  // Also catch a parent state transition without a corresponding node callback.
  if ((this->ready_ || this->setup_pending_) && !this->parent()->connected()) {
    this->link_lost_();
    return;
  }
  if (this->discovering_ && PollSchedule::due(now, this->setup_deadline_)) {
    this->fail_link_("BLE service discovery timed out");
    return;
  }

  // A connected radio alone is insufficient if polling has stalled.
  const uint64_t max_age = 2ULL * this->polls_.regular_interval + 5000;
  if (this->alarm_valid_ && now - this->last_alarm_at_ > max_age)
    this->invalidate_readings_(0x580000);
  if (this->warning_valid_ && now - this->last_warning_at_ > max_age)
    this->invalidate_readings_(0x58000B);
  if (this->level_valid_ && millis_64() - this->last_poll_at_ > 2ULL * this->polls_.fast_interval + 5000)
    this->invalidate_readings_(0x5A0003);
  if (this->setup_pending_) {
    if (this->subscribed_ && this->authenticated_)
      this->become_ready_();
    else if (PollSchedule::due(now, this->setup_deadline_))
      this->fail_link_("BLE pairing or subscription timed out");
  }

  if (this->request_pending_ && PollSchedule::due(now, this->request_deadline_)) {
    // A corrupt LEN may be hiding a complete reply inside a partial frame.
    this->frame_reader_.flush([this](const uint8_t *frame, size_t len) { return this->handle_frame_({frame, len}); });
    this->frame_reader_.reset();
    if (!this->request_pending_)
      return;
    ++this->reply_timeouts_;
    this->fail_request_("Reply timeout for " + this->format_request_id_(this->pending_request_));
    this->next_request_at_ = now + 500;
  }

  if (!this->ready_ || this->request_pending_)
    return;

  if (PollSchedule::due(now, this->next_request_at_)) {
    if (this->identification_next_) {
      const auto id = this->identification_next_;
      this->identification_next_ = 0;
      this->send_request_({RequestKind::IDENTIFICATION, id, 0, 0, -1});
    } else if (this->run_power_sample_) {
      this->send_request_({RequestKind::OBJECT, 0x570001, 0, 0xE801, 38});
    } else if (auto request = this->polls_.next(now))
      this->send_request_(*request);
  }
}

#ifdef USE_ESP32
void GrundfosLC231Component::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                                 esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_OPEN_EVT:
      if (param->open.status != ESP_GATT_OK && param->open.status != ESP_GATT_ALREADY_OPEN) {
        this->fail_link_("BLE connection failed");
      } else if (this->parent()->state() == espbt::ClientState::CONNECTED) {
        this->discovering_ = true;
        this->setup_deadline_ = millis() + 15000;
      }
      break;

    case ESP_GATTC_SEARCH_CMPL_EVT: {
      if (this->recovery_.waiting() || !esp32_ble::global_ble->is_active())
        break;
      this->discovering_ = false;
      this->setup_pending_ = true;
      this->setup_deadline_ = millis() + 15000;
      const auto service_uuid = espbt::ESPBTUUID::from_uint16(0xFE5D);
      const uint8_t characteristic_uuid_raw[16] = {0xA9, 0x7B, 0xB8, 0x85, 0x00, 0x1A, 0x28, 0xAA,
                                                    0x2A, 0x43, 0x6E, 0x03, 0xD1, 0xFF, 0x9C, 0x85};
      const auto characteristic_uuid = espbt::ESPBTUUID::from_raw(characteristic_uuid_raw);
      auto *characteristic = this->parent()->get_characteristic(service_uuid, characteristic_uuid);
      if (characteristic == nullptr) {
        this->fail_link_("Vendor characteristic was not discovered");
        break;
      }

      this->characteristic_handle_ = characteristic->handle;
      if ((characteristic->properties & ESP_GATT_CHAR_PROP_BIT_NOTIFY) == 0) {
        this->fail_link_("Vendor characteristic does not support notifications");
        break;
      }
      if (characteristic->properties & ESP_GATT_CHAR_PROP_BIT_WRITE_NR) {
        this->write_type_ = ESP_GATT_WRITE_TYPE_NO_RSP;
      } else if (characteristic->properties & ESP_GATT_CHAR_PROP_BIT_WRITE) {
        this->write_type_ = ESP_GATT_WRITE_TYPE_RSP;
      } else {
        this->fail_link_("Vendor characteristic is not writable");
        break;
      }

      // ESPHome releases the service cache after registration. Save the handle while it is valid.
      auto *cccd = this->parent()->get_config_descriptor(this->characteristic_handle_);
      if (cccd == nullptr) {
        this->fail_link_("Vendor notification descriptor was not discovered");
        break;
      }
      this->cccd_handle_ = cccd->handle;
      // BLEClientBase resets is_paired() on every connect. The peer may
      // already have completed security while services were being discovered.
      this->authenticated_ = this->parent()->is_paired();
      if (!this->authenticated_ && this->parent()->pair() != ESP_OK) {
        this->fail_link_("Could not request BLE pairing");
        break;
      }
      if (!this->recovery_.recovering())
        this->publish_text_(PROTOCOL_STATUS, this->authenticated_ ? "Subscribing" : "Pairing");
      this->notification_registration_pending_ = true;
      if (this->parent()->register_for_notify(this->characteristic_handle_) != ESP_OK)
        this->fail_link_("Could not register vendor notifications");
      break;
    }

    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      if (param->reg_for_notify.handle != this->characteristic_handle_ || !this->notification_registration_pending_)
        break;
      this->notification_registration_pending_ = false;
      if (param->reg_for_notify.status != ESP_GATT_OK) {
        this->fail_link_("Notification registration failed");
        break;
      }
      this->node_state = espbt::ClientState::ESTABLISHED;
      break;

    case ESP_GATTC_WRITE_DESCR_EVT:
      // BLEClientBase writes the CCCD asynchronously after REG_FOR_NOTIFY.
      if (!this->setup_pending_ || this->notification_registration_pending_ || param->write.handle != this->cccd_handle_)
        break;
      if (param->write.status != ESP_GATT_OK)
        this->fail_link_("Vendor notification subscription failed");
      else
        this->subscribed_ = true;
      break;

    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->characteristic_handle_)
        this->feed_notification_(param->notify.value, param->notify.value_len);
      break;

    case ESP_GATTC_CLOSE_EVT:
    case ESP_GATTC_DISCONNECT_EVT:
      this->link_lost_();
      break;

    default:
      break;
  }
}

void GrundfosLC231Component::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  if (event != ESP_GAP_BLE_AUTH_CMPL_EVT || (!this->setup_pending_ && !this->discovering_) ||
      !this->parent()->check_addr(param->ble_security.auth_cmpl.bd_addr))
    return;

  if (!param->ble_security.auth_cmpl.success) {
    char message[64];
    std::snprintf(message, sizeof(message), "BLE pairing/authentication failed (0x%02X)",
                  param->ble_security.auth_cmpl.fail_reason);
    this->fail_link_(message);
    return;
  }

  this->authenticated_ = true;
  ESP_LOGI(TAG, "BLE pairing/authentication complete");
  if (!this->subscribed_ && !this->recovery_.recovering())
    this->publish_text_(PROTOCOL_STATUS, "Subscribing");
}
#endif

void GrundfosLC231Component::ble_before_disabled_event_handler() {
  if (this->restarting_ble_) {
    // ESPHome honors a bring-up requested from its teardown callback after
    // the stack has actually been dismantled. No delayed turn-on survives
    // a subsequent maintenance switch-off.
    this->restarting_ble_ = false;
    esp32_ble::global_ble->enable();
    return;
  }
  // A manual stop cancels a held retry and stays off until manually enabled.
  if (this->recovery_.waiting())
    this->parent()->set_enabled(true);
  this->recovery_.reset();
  this->ble_disabled_ = true;
  this->reset_connection_state_();
  this->status_clear_warning();
  this->publish_text_(PROTOCOL_STATUS, "Disabled");
}

void GrundfosLC231Component::link_lost_() {
  if (this->recovery_.waiting() || !esp32_ble::global_ble->is_active())
    return;
  if (this->monitoring_available_) {
    // Normal peer disconnection. The next advertisement may reconnect immediately.
    this->reset_connection_state_();
    this->publish_text_(PROTOCOL_STATUS, "Disconnected");
  } else if (this->ready_ || this->setup_pending_ || this->discovering_) {
    this->fail_link_("BLE disconnected during setup");
  }
}

void GrundfosLC231Component::reset_connection_state_() {
  if (this->ready_ || this->level_valid_ || this->alarm_valid_ || this->warning_valid_) {
    for (const auto &request : FAST_REQUESTS)
      this->invalidate_readings_(request.id);
    for (const auto &request : REGULAR_REQUESTS)
      this->invalidate_readings_(request.id);
  }
  this->discovering_ = false;
  this->unanswered_ = 0;
  this->cio_config_.reset();
  this->motor_config_ = {};
  this->service_hours_.reset();
  this->shared_counter_.reset();
  this->terminal_mask_ = 0;
  this->characteristic_handle_ = 0;
  this->cccd_handle_ = 0;
  this->setup_pending_ = false;
  this->subscribed_ = false;
  this->notification_registration_pending_ = false;
  this->authenticated_ = false;
  this->ready_ = false;
  this->request_pending_ = false;
  this->initial_event_scan_ = true;
  this->scan_.failed = true;
  this->identification_next_ = 0;
  this->pump_one_power_.reset();
  this->energy_.reset();
  this->run_power_sample_.reset();
  this->next_power_check_ = millis();
  this->totals_ = {};
  this->level_valid_ = this->alarm_valid_ = this->warning_valid_ = false;
  this->update_monitoring_();
  this->publish_text_(HISTORY_STATUS, "Disconnected");
  this->have_controller_local_time_ = false;
  this->have_last_clock_sync_ = false;
  this->have_dst_schedule_ = false;
  this->have_standard_utc_offset_ = false;
  this->warned_zero_utc_offset_ = false;
  this->frame_reader_.reset();
  this->publish_binary_(CONNECTED, false);
}

void GrundfosLC231Component::fail_link_(const std::string &message) {
  const bool first_failure = !this->recovery_.recovering();
  if (!esp32_ble::global_ble->is_active() || !this->recovery_.fail(millis()))
    return;
  this->reset_connection_state_();
  if (first_failure)
    this->last_error_status_.reset();
  this->record_error_(message);
  // Disconnect and suspend advertisement matching, leaving the BLE switch on.
  this->parent()->set_enabled(false);
}

void GrundfosLC231Component::become_ready_() {
  this->setup_pending_ = false;
  this->ready_ = true;
  if (this->ever_ready_)
    this->publish_sensor_(RECONNECTIONS, ++this->reconnections_);
  this->ever_ready_ = true;
  this->publish_binary_(CONNECTED, true);
  if (!this->recovery_.recovering())
    this->publish_text_(PROTOCOL_STATUS, "Ready");
  const uint32_t now = millis();
  this->polls_.start(now);
  this->next_age_update_ = now;
  this->next_request_at_ = now;
  ESP_LOGI(TAG, "Vendor notifications ready; starting read-only polling");
}

void GrundfosLC231Component::send_request_(const RequestSpec &request_spec) {
#ifdef USE_ESP32
  this->pending_request_ = request_spec;
  this->frame_reader_.reset();
  std::array<uint8_t, 11> request{};
  const uint16_t request_size = this->pending_request_.kind == RequestKind::STRING ? 9 : 11;
  if (this->pending_request_.kind == RequestKind::STRING) {
    request = {0x27, 0x05, 0xFF, 0xF8, 0x07, 0x01, static_cast<uint8_t>(this->pending_request_.id), 0, 0};
  } else {
    request = {
        0x27,
        0x07,
        static_cast<uint8_t>(request_spec.id == 0x59000F ? 0xFF : 0xE7),
        0xF8,
        0x0A,
        0x03,
        static_cast<uint8_t>((this->pending_request_.id >> 16) & 0xFF),
        static_cast<uint8_t>((this->pending_request_.id >> 8) & 0xFF),
        static_cast<uint8_t>(this->pending_request_.id & 0xFF),
        0,
        0,
    };
  }
  const uint16_t crc = geni_crc16(&request[1], request_size - 3);
  request[request_size - 2] = static_cast<uint8_t>(crc >> 8);
  request[request_size - 1] = static_cast<uint8_t>(crc & 0xFF);

  const auto status = esp_ble_gattc_write_char(
      this->parent()->get_gattc_if(), this->parent()->get_conn_id(), this->characteristic_handle_,
      request_size, request.data(), this->write_type_, ESP_GATT_AUTH_REQ_NONE);
  if (status != ESP_OK) {
    this->fail_request_("Write failed for " + this->format_request_id_(this->pending_request_));
    this->next_request_at_ = millis() + 250;
    return;
  }

  ESP_LOGV(TAG, "Request %s", this->format_request_id_(this->pending_request_).c_str());
  this->request_pending_ = true;
  this->request_deadline_ = millis() + 2000;
#endif
}

void GrundfosLC231Component::finish_request_() {
  this->request_pending_ = false;
  this->next_request_at_ = millis() + 50;
}

void GrundfosLC231Component::fail_request_(const std::string &message, bool received_reply) {
  this->request_pending_ = false;
  // A negative acknowledgement still proves the link is alive.
  if (received_reply)
    this->unanswered_ = 0;
  else if (++this->unanswered_ >= 3) {
    this->fail_link_("BLE link unresponsive");
    return;
  }
  if (this->is_event_scan_request_(this->pending_request_)) {
    this->scan_.failed = true;
  } else if (this->pending_request_.id == 0x5827D7) {
    this->initial_event_scan_ = true;
    this->polls_.retry_history(millis());
    this->publish_text_(HISTORY_STATUS, "Incomplete");
  } else if (this->pending_request_.kind == RequestKind::OBJECT) {
    this->invalidate_readings_(this->pending_request_.id);
  }
  this->record_error_(message);
}

void GrundfosLC231Component::record_error_(const std::string &message) {
  const uint32_t now = millis();
  ++this->protocol_errors_;
  this->errors_pending_ = true;
  this->publish_error_counts_(now);
  if (!this->last_error_status_ || now - *this->last_error_status_ >= 60000) {
    this->last_error_status_ = now;
    this->publish_text_(PROTOCOL_STATUS, message);
    ESP_LOGW(TAG, "%s", message.c_str());
  }
  this->status_set_warning();
}

void GrundfosLC231Component::publish_error_counts_(uint32_t now) {
  if (this->last_error_report_ && now - *this->last_error_report_ < 60000)
    return;
  this->last_error_report_ = now;
  this->errors_pending_ = false;
  this->publish_sensor_(PROTOCOL_ERRORS, this->protocol_errors_);
  if (auto *timeouts = this->sensors_[REPLY_TIMEOUTS]; timeouts && timeouts->state != this->reply_timeouts_)
    timeouts->publish_state(this->reply_timeouts_);
}

void GrundfosLC231Component::feed_notification_(const uint8_t *data, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    this->frame_reader_.feed(data[i], [this](const uint8_t *frame, size_t len) {
      return this->handle_frame_({frame, len});
    });
  }
}

bool GrundfosLC231Component::handle_frame_(std::span<const uint8_t> frame) {
  if (!valid_geni_frame(frame))
    return false;  // Let the reader resynchronize within the rejected bytes.

  if (!this->request_pending_)
    return true;
  if (const char *error = negative_reply(frame, this->pending_request_)) {
    this->fail_request_(std::string(error) + " for " + this->format_request_id_(this->pending_request_), true);
    this->next_request_at_ = millis() + 50;
    return true;
  }
  const auto data = match_reply(frame, this->pending_request_);
  if (!data) {
    ESP_LOGD(TAG, "Ignoring unrelated frame while waiting for %s",
             this->format_request_id_(this->pending_request_).c_str());
    return true;  // Consume the whole frame without ending the pending request.
  }

  this->unanswered_ = 0;
  if (this->pending_request_.kind == RequestKind::IDENTIFICATION)
    this->decode_identification_(*data);
  else if (this->pending_request_.kind == RequestKind::VERIFY_HISTORY)
    this->finish_history_(data->data());
  else if (this->pending_request_.kind == RequestKind::STRING)
    this->decode_string_(static_cast<uint8_t>(this->pending_request_.id), data->data(), data->size());
  else
    this->decode_object_(this->pending_request_.id, data->data(), data->size());
  if (!this->recovery_.recovering()) {
    this->status_clear_warning();
    this->publish_text_(PROTOCOL_STATUS, "Ready");
  }
  this->finish_request_();
  if (this->identification_next_)
    this->next_request_at_ = millis();
  return true;
}

void GrundfosLC231Component::decode_identification_(std::span<const uint8_t> data) {
  const auto id = this->pending_request_.id;
  const size_t offset = id == 0x59000F ? 0 : id == 0x590010 ? 46 : 98;
  std::memcpy(this->identification_.data() + offset, data.data(), data.size());
  if (id != 0x590011) {
    this->identification_next_ = id + 1;
    return;
  }
  const auto &b = this->identification_;
  if (!valid_identification(b)) {
    ESP_LOGW(TAG, "Ignoring malformed product identification bundle");
    return;
  }
  this->publish_sensor_(UNIT_ADDRESS, b[0]);
  this->publish_sensor_(PRODUCTION_YEAR, 2000 + b[1]);
  this->publish_sensor_(PRODUCTION_WEEK, b[2]);
  this->publish_sensor_(UNIT_FAMILY, b[3]);
  this->publish_sensor_(UNIT_TYPE, b[4]);
  this->publish_sensor_(UNIT_VERSION, b[5]);
  // Use the existing text entity so large serial numbers retain every digit.
  char serial[12];
  std::snprintf(serial, sizeof(serial), "%08" PRIu32, read_u32_(&b[6]));
  this->publish_text_(SERIAL_NUMBER, serial);
}

void GrundfosLC231Component::decode_string_(uint8_t string_id, const uint8_t *data, size_t length) {
  const std::string value(reinterpret_cast<const char *>(data), length);
  switch (string_id) {
    case 0x01:
      this->publish_text_(PRODUCT_TYPE, value);
      break;
    case 0x08:
      this->publish_text_(PRODUCT_NUMBER, value);
      break;
    case 0x09:
      this->publish_text_(SERIAL_NUMBER, value);
      break;
    case 0x0A:
      if (length == 4 && data[0] >= '0' && data[0] <= '9' && data[1] >= '0' && data[1] <= '9' &&
          data[2] >= '0' && data[2] <= '9' && data[3] >= '0' && data[3] <= '9') {
        this->publish_text_(PRODUCTION_CODE, {'Y', value[0], value[1], ' ', 'W', value[2], value[3]});
      } else {
        this->publish_text_(PRODUCTION_CODE, value);
      }
      break;
    case 0x11:
      this->publish_text_(SYSTEM_NAME, value);
      break;
    case 0x14:
      this->publish_text_(GSC_VERSION, value);
      break;
    case 0x32:
      this->publish_text_(APPLICATION_SOFTWARE, value);
      break;
    case 0x34:
      this->publish_text_(MOTOR_CONTROL_SOFTWARE, value);
      break;
    case 0x3A:
      this->publish_text_(BLE_SOFTWARE, value);
      break;
    default:
      break;
  }
}

void GrundfosLC231Component::check_(Check check, bool matches, const uint8_t *data, size_t length) {
  static constexpr const char *NAMES[] = {"energy", "weekday", "clock", "season", "voltage", "CIO1", "limit1", "limit2",
                                          "motor1", "motor2", "counter1", "counter2", "service"};
  static_assert(std::size(NAMES) == static_cast<size_t>(Check::COUNT));
  if (!this->evidence_.observe(check, matches))
    return;
  std::string summary;
  for (size_t i = 0; i < std::size(NAMES); ++i) {
    if (i != 0)
      summary += ' ';
    summary += NAMES[i];
    summary += '=';
    summary += "?+!"[this->evidence_.results[i]];
  }
  this->publish_text_(EVIDENCE_CHECKS, summary);
  if (!matches) {
    auto label = NAMES[static_cast<size_t>(check)];
    this->publish_text_(LAST_COUNTEREXAMPLE, this->format_object_id_(this->pending_request_.id) + " " + label +
                                              " " + this->format_hex_(data, length));
    ESP_LOGI(TAG, "Observed a difference for %s", label);
  }
}

void GrundfosLC231Component::observe_clock_(const uint8_t *data) {
  this->publish_sensor_(RTC_BYTE_8, data[8]);
  this->publish_sensor_(RTC_BYTE_11, data[11]);
  static constexpr const char *SEASONS[] = {"DST disabled", "Daylight time", "Standard time"};
  if (data[11] < std::size(SEASONS)) {
    this->publish_text_(SEASON, SEASONS[data[11]]);
    this->publish_binary_(DST_ACTIVE, data[11] == 1);
  } else {
    this->publish_text_(SEASON, "Unknown " + std::to_string(data[11]));
    if (auto *entity = this->binary_sensors_[DST_ACTIVE])
      entity->invalidate_state();
  }
  this->publish_text_(RTC_RAW, this->format_hex_(data, 12));
  this->publish_sensor_(RTC_UNIDENTIFIED_BYTE_10, data[10]);
  if (data[10] <= 1)
    this->publish_binary_(RTC_WEEKDAY_CANDIDATE, data[10] == 1);
  else if (auto *entity = this->binary_sensors_[RTC_WEEKDAY_CANDIDATE])
    entity->invalidate_state();

  const unsigned year = read_be16(data);
  const auto weekday = iso_weekday(year, data[2], data[3]);
  const bool valid = weekday != 0 && data[4] < 24 && data[5] < 60 && data[6] < 60 && data[7] < 100;
  this->check_(Check::CLOCK_FIELDS, valid && data[9] == weekday && data[8] == 0 &&
               (!this->have_last_clock_sync_ || (this->last_clock_sync_data_[8] < 100 &&
                this->last_clock_sync_data_[9] == 0)), data, 12);
  if (!valid)
    return;
  if (this->have_dst_schedule_) {
    const auto expected = seasonal_code(year, data[2], data[3], this->dst_schedule_data_.data());
    if (expected)
      this->check_(Check::SEASON, *expected == data[11], data, 12);
  }
  const bool match = this->weekdays_.observe(weekday, data[10]);
  this->check_(Check::WEEKDAY, match, data, 12);
  char summary[96];
  std::snprintf(summary, sizeof(summary), "%04u-%02u-%02u ISO=%u flag=%u %s Mon-Sun=%s",
                year, data[2], data[3], weekday, data[10], match ? "match" : "differs", this->weekdays_.flags);
  this->publish_text_(RTC_WEEKDAY_EVIDENCE, summary);
}

void GrundfosLC231Component::decode_object_(uint32_t object_id, const uint8_t *data, size_t length) {
  // handle_frame_ has already validated type, version and length against the request.
  if (object_id >= 0x520C01 && object_id <= 0x520C07 && length == 1) {
    const auto index = object_id - 0x520C01;
    this->terminals_[index] = data[0];
    this->terminal_mask_ |= 1U << index;
    if (this->terminal_mask_ == 0x7F) {
      this->publish_text_(TERMINAL_STATES_RAW, this->format_hex_(this->terminals_.data(), 7));
      this->terminal_mask_ = 0;
    }
    return;
  }
  switch (object_id) {
    case 0x560000:
      if (length == 6) {
        this->publish_text_(PUMP_1_CONTROL_SELECTION, this->control_selection_(read_be16(&data[2])));
        this->publish_text_(PUMP_2_CONTROL_SELECTION, this->control_selection_(read_be16(&data[4])));
      }
      break;
    case 0x5A0003:
      if (length == 13) {
        const float level = read_f32_(data);
        this->level_valid_ = std::isfinite(level);
        this->update_monitoring_();
        this->last_poll_at_ = millis_64();
        if (auto *age = this->sensors_[LAST_POLL_AGE]; age != nullptr && (!age->has_state() || age->state >= 10)) {
          age->publish_state(0);
          this->next_age_update_ = millis() + 10000;
        }
        this->publish_sensor_(WATER_LEVEL, level);
        this->publish_text_(LEVEL_STATUS_RAW, this->format_hex_(data + 4, 9));
        if (data[10] <= 1)
          this->publish_binary_(ABOVE_STOP_LEVEL, data[10] == 1);
        else if (auto *entity = this->binary_sensors_[ABOVE_STOP_LEVEL])
          entity->invalidate_state();
        this->publish_binary_(PUMP_1_RUNNING, (data[11] & 0x20) != 0);
        this->publish_binary_(PUMP_2_RUNNING, (data[11] & 0x40) != 0);
      }
      break;
    case 0x520800:
      if (length == 16) {
        this->publish_text_(CIO1_CONFIG_RAW, this->format_hex_(data, length));
        this->publish_sensor_(CIO1_MINIMUM, read_f32_(data + 6));
        this->publish_sensor_(CIO1_MAXIMUM, read_f32_(data + 10));
        std::memcpy(this->cio_config_.emplace().data(), data + 2, 12);
      }
      break;
    case 0x560069:
    case 0x56006A:
      if (length == 19) {
        const bool first = object_id == 0x560069;
        this->publish_sensor_(first ? LIMIT_1_LEVEL_CANDIDATE : LIMIT_2_LEVEL_CANDIDATE, read_f32_(data + 13));
        if (this->cio_config_)
          this->check_(first ? Check::LIMIT_1 : Check::LIMIT_2,
                       std::memcmp(data + 1, this->cio_config_->data(), 12) == 0, data, length);
      }
      break;
    case 0x520C00:
      if (length == 21) {
        if (this->cio_config_)
          this->check_(Check::CIO, std::memcmp(data, this->cio_config_->data(), 12) == 0, data, length);
        this->publish_sensor_(CIO1_MAXIMUM_CANDIDATE, read_f32_(data + 8));
        this->publish_sensor_(CIO1_LEVEL, this->read_f32_(&data[12]));
        this->publish_sensor_(CIO1_INPUT_CURRENT, this->read_f32_(&data[16]));
      }
      break;
    case 0x5D0000:
      if (length == 12) {
        this->shared_counter_ = read_u32_(data);
        this->publish_sensor_(SHARED_COUNTER, *this->shared_counter_);
        this->publish_sensor_(CONTROLLER_TOTAL_ON_TIME, this->read_u32_(&data[4]) / 3600.0f);
        this->publish_sensor_(CONTROLLER_ACTIVE_PUMPING_TIME, this->read_u32_(&data[8]) / 3600.0f);
      }
      break;
    case 0x5D0001:
      this->decode_pump_counters_(0, data, length);
      break;
    case 0x5D0002:
      this->decode_pump_counters_(1, data, length);
      break;
    case 0x5D0051:
      this->decode_pump_daily_(0, data, length);
      break;
    case 0x5D0052:
      this->decode_pump_daily_(1, data, length);
      break;
    case 0x5D0093:
      if (length == 13) {
        this->check_(Check::VOLTAGE, std::memcmp(data + 4, data + 8, 4) == 0 &&
                     (data[12] != 3 || read_f32_(data + 4) == read_f32_(data) * std::sqrt(3.0f)), data, length);
        this->publish_sensor_(MAINS_PHASE_TO_NEUTRAL_VOLTAGE, this->read_f32_(&data[0]));
        this->publish_sensor_(MAINS_PHASE_TO_PHASE_VOLTAGE, this->read_f32_(&data[4]));
        this->publish_sensor_(MAINS_UNIDENTIFIED_VOLTAGE, this->read_f32_(&data[8]));
      }
      break;
    case 0x570001: {
      const auto energy = decode_energy({data, length});
      this->publish_text_(ENERGY_RAW, this->format_hex_(data, length));
      this->check_(Check::ENERGY, energy && energy->balanced(), data, length);
      if (this->run_power_sample_) {
        const auto &live = *this->run_power_sample_;
        char summary[144];
        std::snprintf(summary, sizeof(summary), "Live P1/P2 %.1f/%.1f W | 570001 total/P1/P2 %.1f/%.1f/%.1f",
                      live[0], live[1], read_f32_(data + 8), read_f32_(data + 14), read_f32_(data + 26));
        this->publish_text_(RUN_POWER_EVIDENCE, summary);
        this->run_power_sample_.reset();
      }
      // Power readings remain usable even if the cumulative counters disagree.
      for (uint8_t channel = 0; channel < 3; ++channel) {
        const float watts = read_f32_(data + (channel == 0 ? 8 : channel == 1 ? 14 : 26));
        auto *entity = channel == 0 ? this->sensors_[SYSTEM_POWER_CANDIDATE]
                                    : this->pump_sensors_[channel - 1][POWER_CANDIDATE];
        if (entity)
          entity->publish_state(std::isfinite(watts) && watts >= 0 ? watts : NAN);
      }
      this->energy_.reset();
      // A malformed counter must never create a false reset in long-term energy statistics.
      if (energy && energy->balanced()) {
        this->energy_ = energy;
        this->publish_sensor_(SYSTEM_ENERGY, energy->system_j / 3600000.0);
        this->publish_sensor_(PUMP_1_ENERGY, energy->pump_1_j / 3600000.0);
        this->publish_sensor_(PUMP_2_ENERGY, energy->pump_2_j / 3600000.0);
      }
      break;
    }
    case 0x570004:
      this->publish_text_(ALARM_SETTINGS_RAW, this->format_hex_(data, length));
      break;
    case 0x570007:
      this->publish_text_(MAINS_CONFIG_RAW, this->format_hex_(data, length));
      break;
    case 0x570074:
    case 0x5700B4:
      if (length == 15) {
        const unsigned pump = object_id == 0x570074 ? 0 : 1;
        std::memcpy(this->motor_config_[pump].emplace().data(), data, 15);
        this->publish_sensor_(pump ? PUMP_2_NOMINAL_CURRENT : PUMP_1_NOMINAL_CURRENT, read_f32_(data + 3));
        this->publish_sensor_(pump ? PUMP_2_TRIP_CLASS : PUMP_1_TRIP_CLASS, data[7]);
        this->publish_text_(pump ? MOTOR_2_RAW : MOTOR_1_RAW, this->format_hex_(data, length));
      }
      break;
    case 0x570075:
    case 0x5700B5:
      if (length == 16) {
        const unsigned pump = object_id == 0x570075 ? 0 : 1;
        const auto &base = this->motor_config_[pump];
        if (base)
          this->check_(pump ? Check::MOTOR_2 : Check::MOTOR_1, std::memcmp(base->data(), data + 1, 15) == 0,
                       data, length);
      }
      break;
    case 0x5D0041:
      if (length == 7) {
        this->publish_text_(SERVICE_CONFIG_RAW, this->format_hex_(data, length));
        if (data[0] <= 1)
          this->publish_binary_(SERVICE_ENABLED_CANDIDATE, data[0] == 1);
        else if (auto *entity = this->binary_sensors_[SERVICE_ENABLED_CANDIDATE])
          entity->invalidate_state();
        if (data[2] == 2) {
          this->service_hours_ = {read_be16(data + 3), read_be16(data + 5)};
          this->publish_sensor_(PUMP_1_SERVICE_HOURS_CANDIDATE, (*this->service_hours_)[0]);
          this->publish_sensor_(PUMP_2_SERVICE_HOURS_CANDIDATE, (*this->service_hours_)[1]);
        }
      }
      break;
    case 0x5D0044:
      if (length == 18) {
        this->publish_text_(SERVICE_STATUS_RAW, this->format_hex_(data, length));
        if (read_be16(data) == 2) {
          const auto one = read_u32_(data + 2);
          const auto two = read_u32_(data + 10);
          this->publish_sensor_(PUMP_1_SERVICE_MINUTES_CANDIDATE, one);
          this->publish_sensor_(PUMP_2_SERVICE_MINUTES_CANDIDATE, two);
          if (this->service_hours_)
            this->check_(Check::SERVICE, one == (*this->service_hours_)[0] * 60U &&
                         two == (*this->service_hours_)[1] * 60U, data, length);
        }
      }
      break;
    case 0x5D0096:
      this->publish_text_(OTHER_ELECTRICAL_RAW, this->format_hex_(data, length));
      break;
    case 0x5A0000:
      if (length == 37) {
        this->publish_text_(LEVEL_CONTROL_PREFIX_RAW, this->format_hex_(data, 9));
        this->publish_sensor_(DRY_RUNNING_LEVEL, read_f32_(data + 9));
        this->publish_sensor_(PUMP_1_STOP_LEVEL, read_f32_(data + 13));
        this->publish_sensor_(PUMP_1_START_LEVEL, read_f32_(data + 17));
        this->publish_sensor_(PUMP_2_START_LEVEL, read_f32_(data + 21));
        this->publish_sensor_(HIGH_LEVEL, read_f32_(data + 25));
        this->publish_text_(LEVEL_CONTROL_SUFFIX_RAW, this->format_hex_(data + 33, 4));
        this->publish_sensor_(PUMP_2_STOP_CANDIDATE, read_f32_(data + 33));
        this->publish_sensor_(HIGH_LEVEL_AFTER_RUN_TIME, read_be16(&data[29]));
        this->publish_sensor_(STOP_DELAY_TIME, read_be16(&data[31]));
      }
      break;
    case 0x560001:
      if (length == 4) {
        this->publish_sensor_(FORCED_START_TIME, read_be16(&data[1]));
        this->publish_text_(MANUAL_START_RETURN_MODE, this->manual_start_return_mode_(data[3]));
      }
      break;
    case 0x5B0001:
      if (length == 3) {
        this->publish_sensor_(INTER_PUMP_DELAY, data[1]);
        this->publish_sensor_(MAXIMUM_RUNNING_PUMPS, data[2]);
      }
      break;
    case 0x5B0002:
      if (length == 9) {
        this->publish_binary_(RUN_AND_PAUSE_ENABLED, data[0] != 0);
        this->publish_sensor_(MAXIMUM_RUN_TIME, this->read_u32_(&data[1]));
        this->publish_sensor_(PUMP_PAUSE_TIME, read_be16(&data[7]));
      }
      break;
    case 0x5E0000:
      this->publish_text_(CLOCK_RECORD_5E0000_RAW, this->format_hex_(data, length));
      break;
    case 0x5E0001:
      this->publish_text_(CLOCK_RECORD_5E0001_RAW, this->format_hex_(data, length));
      break;
    case 0x5E0002:
    case 0x5E0003: {
      const bool panel = object_id == 0x5E0002;
      this->publish_text_(panel ? CLOCK_RECORD_5E0002_RAW : CLOCK_RECORD_5E0003_RAW, this->format_hex_(data, length));
      const bool valid = valid_lock_record({data, length});
      this->publish_sensor_(panel ? PANEL_LOCK_MODE : PIN_MODE, valid ? data[0] : NAN);
      if (panel && valid && data[0] <= 2)
        this->publish_binary_(PANEL_LOCKED, data[0] != 0);
      else if (panel && this->binary_sensors_[PANEL_LOCKED])
        this->binary_sensors_[PANEL_LOCKED]->invalidate_state();
      break;
    }
    case 0x5E0004:
      this->publish_text_(CLOCK_RECORD_5E0004_RAW, this->format_hex_(data, length));
      break;
    case 0x5E0064:
      if (length == 10) {
        this->publish_text_(CLOCK_SETTING_RAW, this->format_hex_(data, length));
        this->publish_sensor_(RTC_CENTISECONDS_CANDIDATE, data[8]);
        this->publish_sensor_(RTC_SYNC_BYTE_9, data[9]);
        if (data[0] <= 1)
          this->publish_binary_(AUTOMATIC_TIME_SETTING, data[0] == 1);
        else if (auto *entity = this->binary_sensors_[AUTOMATIC_TIME_SETTING])
          entity->invalidate_state();
        std::memcpy(this->last_clock_sync_data_.data(), data, length);
        this->have_last_clock_sync_ = true;
        this->publish_last_clock_synchronization_();
      }
      break;
    case 0x5E0065:
      if (length == 12) {
        std::memcpy(this->controller_local_time_data_.data(), data, this->controller_local_time_data_.size());
        this->have_controller_local_time_ = true;
        this->publish_controller_local_time_();
        this->observe_clock_(data);
      }
      break;
    case 0x5E0066:
      if (length == 10) {
        std::memcpy(this->dst_schedule_data_.data(), data, length);
        this->have_dst_schedule_ = true;
        this->publish_text_(DST_RAW, this->format_hex_(data, length));
        const auto value = this->format_dst_schedule_(data, length);
        if (!value.empty())
          this->publish_text_(DST_SCHEDULE, value);
        this->publish_controller_local_time_();
        this->publish_last_clock_synchronization_();
      }
      break;
    case 0x5E0067:
      if (length == 2) {
        std::memcpy(this->standard_utc_offset_data_.data(), data, length);
        this->have_standard_utc_offset_ = true;
        if (data[0] == 0 && data[1] == 0 && !this->warned_zero_utc_offset_) {
          ESP_LOGW(TAG,
                   "UTC offset record is zero; interpreting it as UTC+00:00, but LC-231 can also report zero for "
                   "negative UTC offsets");
          this->warned_zero_utc_offset_ = true;
        }
        const auto value = this->format_utc_offset_(data, length);
        if (!value.empty())
          this->publish_text_(STANDARD_UTC_OFFSET, value);
        this->publish_controller_local_time_();
        this->publish_last_clock_synchronization_();
      }
      break;
    case 0x570045:
      this->decode_live_electrical_(0, data, length);
      break;
    case 0x570085:
      this->decode_live_electrical_(1, data, length);
      break;
    case 0x570047:
      if (length == 8) {
        this->publish_text_(POWER_FACTOR_1_RAW, this->format_hex_(data + 4, 4));
        this->publish_pump_sensor_(0, LIVE_POWER_FACTOR, this->read_f32_(&data[0]));
      }
      break;
    case 0x570087:
      if (length == 8) {
        this->publish_text_(POWER_FACTOR_2_RAW, this->format_hex_(data + 4, 4));
        this->publish_pump_sensor_(1, LIVE_POWER_FACTOR, this->read_f32_(&data[0]));
      }
      break;
    case 0x5D00D3:
      this->decode_last_run_electrical_(0, data, length);
      break;
    case 0x5D00D4:
      this->decode_last_run_electrical_(1, data, length);
      break;
    case 0x580019:
      this->publish_text_(FAULT_SUMMARY, this->format_hex_(data, length));
      this->publish_sensor_(FAULT_WARNING, read_be16(data));
      this->publish_sensor_(FAULT_ALARM, read_be16(data + 2));
      this->publish_sensor_(FAULT_PRIORITY, read_be16(data + 4));
      break;
    case 0x580000:
      this->decode_active_conditions_(true, data, length);
      break;
    case 0x58000B:
      this->decode_active_conditions_(false, data, length);
      break;
    case 0x5827D7: {
      this->publish_text_(EVENT_METADATA_RAW, this->format_hex_(data, length));
      const uint16_t latest = read_be16(data);
      const uint16_t count = read_be16(data + 2);
      const uint16_t capacity = read_be16(data + 4);
      if (this->initial_event_scan_ || !this->history_valid_ || latest != this->history_.latest ||
          count != this->history_.count || capacity != EventHistory::CAPACITY) {
        this->scan_.begin(latest, count, capacity);
        if (this->scan_.failed) {
          this->publish_text_(HISTORY_STATUS, "Unsupported ring");
          break;
        }
        this->publish_text_(HISTORY_STATUS, "Scanning");
        this->polls_.start_history();
      }
      break;
    }
    default:
      if ((object_id & 0xFFFF00) == 0x582700)
        this->decode_event_(data, length);
      break;
  }
}

void GrundfosLC231Component::update_monitoring_() {
  const bool available = this->ready_ && this->alarm_valid_ && this->warning_valid_ && this->level_valid_;
  if (available != this->monitoring_available_) {
    if (available)
      this->recovery_.reset();
    this->monitoring_available_ = available;
    this->publish_binary_(MONITORING_AVAILABLE, available);
  }
}

void GrundfosLC231Component::decode_active_conditions_(bool alarm, const uint8_t *data, size_t length) {
  const auto active = active_condition({data, length});
  const auto index = alarm ? ACTIVE_ALARM : ACTIVE_WARNING;
  if (active.has_value())
    this->publish_binary_(index, *active);
  else if (auto *entity = this->binary_sensors_[index])
    entity->invalidate_state();
  (alarm ? this->last_alarm_at_ : this->last_warning_at_) = millis();
  (alarm ? this->alarm_valid_ : this->warning_valid_) = active.has_value();
  this->update_monitoring_();
  this->publish_text_(alarm ? ACTIVE_ALARMS_RAW : ACTIVE_WARNINGS_RAW, this->format_hex_(data, length));
}

void GrundfosLC231Component::decode_pump_counters_(uint8_t pump, const uint8_t *data, size_t length) {
  if (length != 28)
    return;
  if (this->shared_counter_)
    this->check_(pump == 0 ? Check::COUNTER_1 : Check::COUNTER_2, read_u32_(data + 20) == *this->shared_counter_, data, length);
  this->totals_[pump] = PumpTotals{read_u32_(data), read_u32_(data + 8)};
  this->publish_performance_(pump);
  this->publish_pump_sensor_(pump, LIFETIME_RUNS, this->read_u32_(&data[0]));
  this->publish_pump_sensor_(pump, RUNS_LAST_HOUR, read_be16(&data[4]));
  this->publish_pump_sensor_(pump, RUNS_LAST_24_HOURS, read_be16(&data[6]));
  this->publish_pump_sensor_(pump, LIFETIME_RUNTIME, this->read_u32_(&data[8]) / 3600.0f);
  this->publish_pump_sensor_(pump, RUNTIME_LAST_24_HOURS, this->read_u32_(&data[12]) / 60.0f);
  this->publish_pump_sensor_(pump, LAST_RUN_DURATION, this->read_u32_(&data[16]) / 60.0f);
}

void GrundfosLC231Component::publish_performance_(uint8_t pump) {
  const auto totals = *this->totals_[pump];
  if (totals.starts)
    this->publish_pump_sensor_(pump, AVERAGE_CYCLE_DURATION, double(totals.seconds) / totals.starts);
  if (this->energy_) {
    const double joules = pump ? this->energy_->pump_2_j : this->energy_->pump_1_j;
    if (totals.seconds)
      this->publish_pump_sensor_(pump, AVERAGE_RUN_POWER, joules / totals.seconds);
    if (totals.starts)
      this->publish_pump_sensor_(pump, ENERGY_PER_START, joules / 3600.0 / totals.starts);
  }
  if (pump && this->totals_[0])
    this->publish_sensor_(RUNTIME_DIFFERENCE, (double(this->totals_[0]->seconds) - totals.seconds) / 60.0);
}

void GrundfosLC231Component::decode_pump_daily_(uint8_t pump, const uint8_t *data, size_t length) {
  if (length != 12)
    return;
  this->publish_pump_sensor_(pump, RUNS_TODAY, read_be16(&data[0]));
  this->publish_pump_sensor_(pump, RUNS_YESTERDAY, read_be16(&data[2]));
  this->publish_pump_sensor_(pump, RUNTIME_TODAY, this->read_u32_(&data[4]) / 60.0f);
  this->publish_pump_sensor_(pump, RUNTIME_YESTERDAY, this->read_u32_(&data[8]) / 60.0f);
}

void GrundfosLC231Component::decode_live_electrical_(uint8_t pump, const uint8_t *data, size_t length) {
  if (length != 41)
    return;
  this->publish_text_(pump ? LIVE_2_EXTRA_RAW : LIVE_1_EXTRA_RAW,
                      this->format_hex_(data + 4, 4) + this->format_hex_(data + 16, 25));
  this->publish_pump_sensor_(pump, LIVE_VOLTAGE, this->read_f32_(&data[0]));
  this->publish_pump_sensor_(pump, LIVE_CURRENT, this->read_f32_(&data[8]));
  const auto watts = read_f32_(data + 12);
  this->publish_pump_sensor_(pump, LIVE_POWER, watts);
  if (!pump) {
    this->pump_one_power_ = watts;
  } else {
    const float one = this->pump_one_power_.value_or(NAN);
    const float sum = one + watts;
    if (auto *entity = this->sensors_[SYSTEM_POWER])
      entity->publish_state(std::isfinite(sum) ? sum : NAN);
    // Compare adjacent acquisitions only. Avoid extra polling while idle.
    const uint32_t now = millis();
    if (this->text_sensors_[RUN_POWER_EVIDENCE] && std::isfinite(sum) && sum > 0 &&
        PollSchedule::due(now, this->next_power_check_)) {
      this->run_power_sample_ = {one, watts};
      this->next_power_check_ = now + 10000;
    }
    this->pump_one_power_.reset();
  }
}

void GrundfosLC231Component::decode_last_run_electrical_(uint8_t pump, const uint8_t *data, size_t length) {
  if (length != 12)
    return;
  this->publish_pump_sensor_(pump, LAST_RUN_CURRENT, this->read_f32_(&data[0]));
  this->publish_pump_sensor_(pump, LAST_RUN_POWER_FACTOR, this->read_f32_(&data[4]));
  this->publish_pump_sensor_(pump, LAST_RUN_POWER, this->read_f32_(&data[8]));
}

void GrundfosLC231Component::decode_event_(const uint8_t *data, size_t length) {
  if (length != 13)
    return;

  const EventRecord event{read_be16(&data[0]), read_be16(&data[2]), data[4], data[5], data[6],
                          this->read_u32_(&data[7]), read_be16(&data[11])};

  this->scan_.add(event);
}

void GrundfosLC231Component::finish_history_(const uint8_t *metadata) {
  if (!this->scan_.complete(read_be16(metadata), read_be16(metadata + 2), read_be16(metadata + 4))) {
    this->initial_event_scan_ = true;
    this->publish_text_(HISTORY_STATUS, "Incomplete");
    this->polls_.retry_history(millis());
    return;
  }
  this->initial_event_scan_ = false;
  this->history_ = this->scan_;
  this->history_valid_ = true;
  const auto next = this->history_.reconcile(this->checkpoint_);
  const bool changed = !this->checkpoint_ || *this->checkpoint_ != next;
  const bool gap = this->checkpoint_ && next.gaps != this->checkpoint_->gaps;
  this->checkpoint_ = next;
  this->publish_history_();
  this->publish_text_(HISTORY_STATUS, gap ? "Gap" : "Current");
  if (changed)
    this->save_checkpoint_();
}

void GrundfosLC231Component::save_checkpoint_() {
  // Save counts and both cursors as one value. ESPHome coalesces writes.
  if (!this->history_preference_.save(&*this->checkpoint_))
    this->publish_text_(HISTORY_STATUS, "Storage error");
}

std::string GrundfosLC231Component::format_record_(const EventRecord &record) {
  // Stable numeric representation, including the controller's local epoch.
  char value[48];
  std::snprintf(value, sizeof(value), "%u,%u,%u,%u,%u,%" PRIu32 ",%u", record.event_id, record.condition,
                record.code, record.source, record.device, record.timestamp, record.detail);
  return value;
}

void GrundfosLC231Component::publish_history_() {
  this->publish_sensor_(LATEST_EVENT_ID, this->history_.latest);
  this->publish_sensor_(ALARM_OCCURRENCES, this->checkpoint_->alarms);
  this->publish_sensor_(WARNING_OCCURRENCES, this->checkpoint_->warnings);
  this->publish_sensor_(HISTORY_GAPS, this->checkpoint_->gaps);
  bool have_alarm = false, have_warning = false;
  for (int page = 0; page < 8; ++page) {
    std::string value;
    for (int age = page * 5; age < (page + 1) * 5 && age < this->history_.count; ++age) {
      const auto &record = this->history_.records[age];
      if (!value.empty())
        value += '|';
      value += format_record_(record);
      if (!have_alarm && (record.condition == 1 || record.condition == 2)) {
        this->publish_event_(record);
        have_alarm = true;
      } else if (!have_warning && (record.condition == 3 || record.condition == 4)) {
        this->publish_event_(record);
        have_warning = true;
      }
    }
    this->publish_text_(static_cast<TextSensorIndex>(EVENT_PAGE_1 + page), value);
  }
}

void GrundfosLC231Component::replay_history_(uint32_t now) {
  if (!this->history_valid_ || !this->ha_synced_ || !this->text_sensors_[CONTROLLER_EVENT] ||
      !PollSchedule::due(now, this->next_replay_))
    return;
  this->next_replay_ = now + 1000;
  if (const auto *record = this->history_.next_event(*this->checkpoint_)) {
    this->publish_text_(CONTROLLER_EVENT, format_record_(*record));
    this->checkpoint_->announced = record->event_id;
    this->save_checkpoint_();
  }
}

void GrundfosLC231Component::publish_event_(const EventRecord &event) {
  const bool alarm = event.condition == 1 || event.condition == 2;

  std::string value;
  if (event.code == 9)
    value = "Phase sequence reversal";
  else if (event.code == 25)
    value = "Setup conflict";
  else {
    char code_text[24];
    std::snprintf(code_text, sizeof(code_text), "Event code %u", event.code);
    value = code_text;
  }

  value += event.condition == 1 || event.condition == 3 ? " | Appeared" : " | Cleared";
  value += " | ID " + std::to_string(event.event_id);
  if (event.source == 0) {
    value += " | Controller";
  } else if (event.source == 6 && (event.device == 1 || event.device == 2)) {
    value += event.device == 1 ? " | Pump 1" : " | Pump 2";
  } else if (event.source == 6) {
    value += " | Pump";
  }

  std::string event_time;
  if (this->have_dst_schedule_ && this->have_standard_utc_offset_) {
    event_time = this->format_event_timestamp_(event.timestamp, this->dst_schedule_data_.data(),
                                                this->standard_utc_offset_data_.data());
    if (event_time.size() >= 19) {
      std::string display_time = event_time.substr(0, 19);
      display_time[10] = ' ';
      value += " | " + display_time;
    }
  }

  if (event.code == 25 && event.detail == 1005) {
    value += " | Level control settings wrong";
  } else if (event.detail != 0) {
    char detail_text[24];
    std::snprintf(detail_text, sizeof(detail_text), " | Detail %u", event.detail);
    value += detail_text;
  }

  this->publish_text_(alarm ? LAST_ALARM : LAST_WARNING, value);
  if (!event_time.empty())
    this->publish_text_(alarm ? LAST_ALARM_TIME : LAST_WARNING_TIME, event_time);
}

void GrundfosLC231Component::publish_controller_local_time_() {
  if (!this->have_controller_local_time_ || !this->have_dst_schedule_ || !this->have_standard_utc_offset_)
    return;

  const auto *clock = this->controller_local_time_data_.data();
  const auto value = this->format_local_timestamp_(read_be16(clock), clock[2], clock[3], clock[4], clock[5],
                                                    clock[6], this->dst_schedule_data_.data(),
                                                    this->standard_utc_offset_data_.data());
  if (!value.empty())
    this->publish_text_(CONTROLLER_LOCAL_TIME, value);
}

void GrundfosLC231Component::publish_last_clock_synchronization_() {
  if (!this->have_last_clock_sync_ || !this->have_dst_schedule_ || !this->have_standard_utc_offset_)
    return;

  const auto value = this->format_clock_timestamp_(this->last_clock_sync_data_.data(), this->dst_schedule_data_.data(),
                                                    this->standard_utc_offset_data_.data());
  if (!value.empty())
    this->publish_text_(LAST_CLOCK_SYNCHRONIZATION, value);
}

// Expire only readings from the failed exchange. Counters, settings and history remain useful offline.
void GrundfosLC231Component::invalidate_readings_(uint32_t object_id) {
  auto numeric = [](sensor::Sensor *entity) {
    if (entity && entity->has_state() && !std::isnan(entity->state))
      entity->publish_state(NAN);
  };
  auto binary = [this](BinarySensorIndex index) {
    if (auto *entity = this->binary_sensors_[index])
      entity->invalidate_state();
  };
  auto text = [this](TextSensorIndex index) {
    auto *entity = this->text_sensors_[index];
    if (!entity || !entity->has_state())
      return;
    // TextSensor has no invalidate_state(). Send missing_state, including for timestamp entities.
    entity->state.clear();
    entity->set_has_state(false);
#if defined(USE_TEXT_SENSOR) && defined(USE_CONTROLLER_REGISTRY)
    ControllerRegistry::notify_text_sensor_update(entity);
#endif
  };
  if (object_id >= 0x520C01 && object_id <= 0x520C07) {
    this->terminal_mask_ = 0;
    text(TERMINAL_STATES_RAW);
  }
  switch (object_id) {
    case 0x5A0003:
      this->level_valid_ = false;
      this->update_monitoring_();
      text(LEVEL_STATUS_RAW);
      numeric(this->sensors_[WATER_LEVEL]);
      binary(ABOVE_STOP_LEVEL);
      binary(PUMP_1_RUNNING);
      binary(PUMP_2_RUNNING);
      break;
    case 0x570045:
    case 0x570085:
      text(object_id == 0x570045 ? LIVE_1_EXTRA_RAW : LIVE_2_EXTRA_RAW);
      numeric(this->sensors_[SYSTEM_POWER]);
      this->pump_one_power_.reset();
      for (auto index : {LIVE_VOLTAGE, LIVE_CURRENT, LIVE_POWER})
        numeric(this->pump_sensors_[object_id == 0x570045 ? 0 : 1][index]);
      break;
    case 0x570047:
    case 0x570087:
      text(object_id == 0x570047 ? POWER_FACTOR_1_RAW : POWER_FACTOR_2_RAW);
      numeric(this->pump_sensors_[object_id == 0x570047 ? 0 : 1][LIVE_POWER_FACTOR]);
      break;
    case 0x560000:
      text(PUMP_1_CONTROL_SELECTION);
      text(PUMP_2_CONTROL_SELECTION);
      break;
    case 0x520C00:
      numeric(this->sensors_[CIO1_MAXIMUM_CANDIDATE]);
      numeric(this->sensors_[CIO1_LEVEL]);
      numeric(this->sensors_[CIO1_INPUT_CURRENT]);
      break;
    case 0x560069:
    case 0x56006A:
      numeric(this->sensors_[object_id == 0x560069 ? LIMIT_1_LEVEL_CANDIDATE : LIMIT_2_LEVEL_CANDIDATE]);
      break;
    case 0x5D0096:
      text(OTHER_ELECTRICAL_RAW);
      break;
    case 0x570001:
      text(ENERGY_RAW);
      this->run_power_sample_.reset();
      this->energy_.reset();
      numeric(this->sensors_[SYSTEM_POWER_CANDIDATE]);
      for (auto &pump : this->pump_sensors_)
        numeric(pump[POWER_CANDIDATE]);
      break;
    case 0x580019:
      text(FAULT_SUMMARY);
      for (auto index : {FAULT_WARNING, FAULT_ALARM, FAULT_PRIORITY})
        numeric(this->sensors_[index]);
      break;
    case 0x5D0001:
    case 0x5D0002:
      this->totals_[object_id - 0x5D0001].reset();
      break;
    case 0x5D0000:
      this->shared_counter_.reset();
      break;
    case 0x5D0093:
      for (auto index : {MAINS_PHASE_TO_NEUTRAL_VOLTAGE, MAINS_PHASE_TO_PHASE_VOLTAGE, MAINS_UNIDENTIFIED_VOLTAGE})
        numeric(this->sensors_[index]);
      break;
    case 0x5E0065:
      this->have_controller_local_time_ = false;
      text(CONTROLLER_LOCAL_TIME);
      numeric(this->sensors_[RTC_UNIDENTIFIED_BYTE_10]);
      numeric(this->sensors_[RTC_BYTE_8]);
      numeric(this->sensors_[RTC_BYTE_11]);
      text(RTC_RAW);
      text(SEASON);
      binary(DST_ACTIVE);
      binary(RTC_WEEKDAY_CANDIDATE);
      break;
    case 0x580000:
    case 0x58000B:
      (object_id == 0x580000 ? this->alarm_valid_ : this->warning_valid_) = false;
      this->update_monitoring_();
      binary(object_id == 0x580000 ? ACTIVE_ALARM : ACTIVE_WARNING);
      text(object_id == 0x580000 ? ACTIVE_ALARMS_RAW : ACTIVE_WARNINGS_RAW);
      break;
  }
}

void GrundfosLC231Component::publish_sensor_(BaseSensor index, float value) {
  // A non-finite wire value must not leave the previous measurement visible.
  if (auto *entity = this->sensors_[index])
    entity->publish_state(std::isfinite(value) ? value : NAN);
}

void GrundfosLC231Component::publish_pump_sensor_(uint8_t pump, PumpSensor index, float value) {
  if (pump < 2 && this->pump_sensors_[pump][index] != nullptr)
    this->pump_sensors_[pump][index]->publish_state(std::isfinite(value) ? value : NAN);
}

void GrundfosLC231Component::publish_binary_(BinarySensorIndex index, bool value) {
  if (this->binary_sensors_[index] != nullptr)
    this->binary_sensors_[index]->publish_state(value);
}

void GrundfosLC231Component::publish_text_(TextSensorIndex index, const std::string &value) {
  auto *entity = this->text_sensors_[index];
  if (entity != nullptr && (!entity->has_state() || entity->state != value))
    entity->publish_state(value);
}

uint32_t GrundfosLC231Component::read_u32_(const uint8_t *data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | data[3];
}

float GrundfosLC231Component::read_f32_(const uint8_t *data) {
  const uint32_t bits = read_u32_(data);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

std::string GrundfosLC231Component::format_hex_(const uint8_t *data, size_t length) {
  static const char HEX[] = "0123456789abcdef";
  std::string value;
  value.reserve(length * 2);
  for (size_t index = 0; index < length; index++) {
    value.push_back(HEX[data[index] >> 4]);
    value.push_back(HEX[data[index] & 0x0F]);
  }
  return value;
}

std::string GrundfosLC231Component::format_object_id_(uint32_t object_id) {
  char value[7];
  std::snprintf(value, sizeof(value), "%06x", static_cast<unsigned int>(object_id & 0xFFFFFF));
  return value;
}

std::string GrundfosLC231Component::format_request_id_(const RequestSpec &request) {
  if (request.kind != RequestKind::STRING)
    return "object " + format_object_id_(request.id);

  char value[12];
  std::snprintf(value, sizeof(value), "string 0x%02x", static_cast<unsigned int>(request.id));
  return value;
}

std::string GrundfosLC231Component::format_local_timestamp_(uint16_t year, uint8_t month, uint8_t day,
                                                            uint8_t hour, uint8_t minute, uint8_t second,
                                                            const uint8_t *dst, const uint8_t *utc_offset) {
  const uint8_t month_days = days_in_month(year, month);
  if (month_days == 0 || day < 1 || day > month_days || hour > 23 || minute > 59 || second > 59 ||
      utc_offset[1] > 59)
    return {};

  const int standard_hours = static_cast<int8_t>(utc_offset[0]);
  int offset_minutes = standard_hours * 60;
  offset_minutes += standard_hours < 0 ? -utc_offset[1] : utc_offset[1];

  if (dst[0] != 0) {
    const uint8_t start_day = transition_day(year, dst[1], dst[2], dst[3]);
    const uint8_t end_day = transition_day(year, dst[5], dst[6], dst[7]);
    if (start_day == 0 || end_day == 0 || dst[4] > 23 || dst[8] > 23)
      return {};

    const uint32_t current_key = month * 1000000UL + day * 10000UL + hour * 100UL + minute;
    const uint32_t start_key = dst[1] * 1000000UL + start_day * 10000UL + dst[4] * 100UL;
    const uint32_t end_key = dst[5] * 1000000UL + end_day * 10000UL + dst[8] * 100UL;
    const bool daylight_saving =
        start_key < end_key ? current_key >= start_key && current_key < end_key
                            : current_key >= start_key || current_key < end_key;
    if (daylight_saving)
      offset_minutes += dst[9];
  }

  if (offset_minutes < -1439 || offset_minutes > 1439)
    return {};
  const char sign = offset_minutes < 0 ? '-' : '+';
  const unsigned absolute_offset = static_cast<unsigned>(offset_minutes < 0 ? -offset_minutes : offset_minutes);

  char value[32];
  std::snprintf(value, sizeof(value), "%04u-%02u-%02uT%02u:%02u:%02u%c%02u:%02u", static_cast<unsigned>(year),
                static_cast<unsigned>(month), static_cast<unsigned>(day), static_cast<unsigned>(hour),
                static_cast<unsigned>(minute), static_cast<unsigned>(second), sign, absolute_offset / 60,
                absolute_offset % 60);
  return value;
}

std::string GrundfosLC231Component::format_clock_timestamp_(const uint8_t *clock, const uint8_t *dst,
                                                            const uint8_t *utc_offset) {
  return format_local_timestamp_(read_be16(&clock[1]), clock[3], clock[4], clock[5], clock[6], clock[7], dst,
                                 utc_offset);
}

std::string GrundfosLC231Component::format_dst_schedule_(const uint8_t *data, size_t length) {
  if (length != 10)
    return {};

  static const char *const MONTH_NAMES[] = {"January", "February", "March", "April", "May", "June",
                                            "July", "August", "September", "October", "November", "December"};
  static const char *const WEEKDAY_NAMES[] = {"Monday", "Tuesday", "Wednesday", "Thursday",
                                              "Friday", "Saturday", "Sunday"};
  static const char *const WEEK_NAMES[] = {"first", "second", "third", "fourth", "last"};

  const bool fields_valid = data[1] >= 1 && data[1] <= 12 && data[2] >= 1 && data[2] <= 7 &&
                            data[3] >= 1 && data[3] <= 5 && data[4] <= 23 && data[5] >= 1 &&
                            data[5] <= 12 && data[6] >= 1 && data[6] <= 7 && data[7] >= 1 &&
                            data[7] <= 5 && data[8] <= 23;

  char value[192];
  if (fields_valid) {
    std::snprintf(value, sizeof(value), "%s | %s %s in %s at %02u:00 | %s %s in %s at %02u:00 | Shift: %u min",
                  data[0] != 0 ? "Enabled" : "Disabled", WEEK_NAMES[data[3] - 1], WEEKDAY_NAMES[data[2] - 1],
                  MONTH_NAMES[data[1] - 1], static_cast<unsigned>(data[4]), WEEK_NAMES[data[7] - 1],
                  WEEKDAY_NAMES[data[6] - 1], MONTH_NAMES[data[5] - 1], static_cast<unsigned>(data[8]),
                  static_cast<unsigned>(data[9]));
  } else {
    std::snprintf(value, sizeof(value),
                  "Enabled: %u | Start: month %u, weekday %u, week %u, hour %u | "
                  "End: month %u, weekday %u, week %u, hour %u | Shift: %u min",
                  static_cast<unsigned>(data[0]), static_cast<unsigned>(data[1]), static_cast<unsigned>(data[2]),
                  static_cast<unsigned>(data[3]), static_cast<unsigned>(data[4]), static_cast<unsigned>(data[5]),
                  static_cast<unsigned>(data[6]), static_cast<unsigned>(data[7]), static_cast<unsigned>(data[8]),
                  static_cast<unsigned>(data[9]));
  }
  return value;
}

std::string GrundfosLC231Component::format_utc_offset_(const uint8_t *data, size_t length) {
  if (length != 2)
    return {};
  if (data[1] > 59)
    return "Unrecognized";

  const int hours = static_cast<int8_t>(data[0]);
  const unsigned absolute_hours = static_cast<unsigned>(hours < 0 ? -hours : hours);
  char value[16];
  std::snprintf(value, sizeof(value), "UTC%c%02u:%02u", hours < 0 ? '-' : '+', absolute_hours,
                static_cast<unsigned>(data[1]));
  return value;
}

std::string GrundfosLC231Component::format_event_timestamp_(uint32_t timestamp, const uint8_t *dst,
                                                            const uint8_t *utc_offset) {
  if (timestamp == 0)
    return {};

  const std::time_t epoch = timestamp;
  // The controller encodes its local wall clock as a Unix-like scalar. Split
  // it without applying the receiver's timezone offset a second time.
  std::tm controller_time{};
  if (gmtime_r(&epoch, &controller_time) == nullptr)
    return {};

  return format_local_timestamp_(static_cast<uint16_t>(controller_time.tm_year + 1900),
                                 static_cast<uint8_t>(controller_time.tm_mon + 1),
                                 static_cast<uint8_t>(controller_time.tm_mday),
                                 static_cast<uint8_t>(controller_time.tm_hour),
                                 static_cast<uint8_t>(controller_time.tm_min),
                                 static_cast<uint8_t>(controller_time.tm_sec), dst, utc_offset);
}

bool GrundfosLC231Component::is_event_scan_request_(const RequestSpec &request) {
  return request.kind == RequestKind::OBJECT && request.id >= HISTORY_FIRST && request.id <= HISTORY_LAST;
}

std::string GrundfosLC231Component::manual_start_return_mode_(uint8_t value) {
  switch (value) {
    case 0:
      return "Auto";
    case 1:
      return "Off";
    default: {
      char text[5];
      std::snprintf(text, sizeof(text), "0x%02x", value);
      return text;
    }
  }
}

std::string GrundfosLC231Component::control_selection_(uint16_t value) {
  switch (value) {
    case 0x0000:
      return "Auto";
    case 0x0201:
      return "Off";
    case 0x0205:
      return "On";
    default: {
      char text[7];
      std::snprintf(text, sizeof(text), "0x%04x", value);
      return text;
    }
  }
}

}  // namespace esphome::grundfos_lc231

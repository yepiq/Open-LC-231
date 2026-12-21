#include "lc231_ble.h"

#ifdef USE_LC231_BLE
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/log.h"

namespace esphome::grundfos_lc231 {

ESPHOME_LOG_TAG(TAG, "grundfos_lc231.ble");
namespace espbt = esphome::esp32_ble_tracker;

void GrundfosLC231BLE::setup() {
  GrundfosLC231Component::setup();
  const uint64_t address = this->parent()->get_address();
  const uint32_t key = 0x4C433201U ^ uint32_t(address) ^ uint32_t(address >> 32);
  this->load_checkpoint_(key);
}

bool GrundfosLC231BLE::service_transport_(uint32_t now) {
  auto *ble = esp32_ble::global_ble;
  if (!ble->is_active())
    return false;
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
        return false;
      case LinkRecovery::Action::RESUME:
        this->parent()->set_enabled(true);
        break;
      case LinkRecovery::Action::WAIT:
        return false;
    }
  }
  // Also catch a parent state transition without a corresponding node callback.
  if ((this->ready_ || this->setup_pending_) && !this->parent()->connected()) {
    this->link_lost_();
    return false;
  }
  if (this->discovering_ && PollSchedule::due(now, this->setup_deadline_)) {
    this->fail_link_("BLE service discovery timed out");
    return false;
  }

  if (this->setup_pending_) {
    if (this->subscribed_ && this->authenticated_) {
      this->setup_pending_ = false;
      this->become_ready_();
    } else if (PollSchedule::due(now, this->setup_deadline_))
      this->fail_link_("BLE pairing or subscription timed out");
  }

  return true;
}

bool GrundfosLC231BLE::write_frame_(std::span<uint8_t> frame) {
  return esp_ble_gattc_write_char(this->parent()->get_gattc_if(), this->parent()->get_conn_id(),
                                  this->characteristic_handle_, frame.size(), frame.data(), this->write_type_,
                                  ESP_GATT_AUTH_REQ_NONE) == ESP_OK;
}

void GrundfosLC231BLE::reset_transport_() {
  this->discovering_ = false;
  this->characteristic_handle_ = 0;
  this->cccd_handle_ = 0;
  this->setup_pending_ = false;
  this->subscribed_ = false;
  this->notification_registration_pending_ = false;
  this->authenticated_ = false;
}

void GrundfosLC231BLE::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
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
        this->feed_bytes_(param->notify.value, param->notify.value_len);
      break;

    case ESP_GATTC_CLOSE_EVT:
    case ESP_GATTC_DISCONNECT_EVT:
      this->link_lost_();
      break;

    default:
      break;
  }
}

void GrundfosLC231BLE::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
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

void GrundfosLC231BLE::ble_before_disabled_event_handler() {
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

void GrundfosLC231BLE::link_lost_() {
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

void GrundfosLC231BLE::fail_link_(const std::string &message) {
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

}  // namespace esphome::grundfos_lc231
#endif

#pragma once

#include "esphome/core/defines.h"
#ifdef USE_LC231_BLE
#include "grundfos_lc231.h"
#include "link_recovery.h"
#include "esphome/components/ble_client/ble_client.h"
#include <esp_gap_ble_api.h>
#include <esp_gattc_api.h>

namespace esphome::grundfos_lc231 {

class GrundfosLC231BLE : public GrundfosLC231Component, public ble_client::BLEClientNode {
 public:
  GrundfosLC231BLE() : GrundfosLC231Component(BLE_ROUTE) {}
  void setup() override;
  void ble_before_disabled_event_handler();

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) override;

 protected:
  bool service_transport_(uint32_t now) override;
  bool write_frame_(std::span<uint8_t> frame) override;
  void fail_link_(const std::string &message) override;
  void reset_transport_() override;
  bool recovering_() const override { return this->recovery_.recovering(); }
  void monitoring_restored_() override { this->recovery_.reset(); }
  void link_lost_();

  uint32_t setup_deadline_{0};
  LinkRecovery recovery_;
  bool restarting_ble_{false};
  bool discovering_{false};
  uint16_t characteristic_handle_{0};
  uint16_t cccd_handle_{0};
  esp_gatt_write_type_t write_type_{ESP_GATT_WRITE_TYPE_NO_RSP};
  bool ble_disabled_{false};
  bool setup_pending_{false};
  bool subscribed_{false};
  bool notification_registration_pending_{false};
  bool authenticated_{false};
};

}  // namespace esphome::grundfos_lc231
#endif

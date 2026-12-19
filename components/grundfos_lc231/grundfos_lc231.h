#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "geni_poll.h"
#include "observations.h"
#include "history.h"
#include "link_recovery.h"
#include "esphome/core/preferences.h"

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"

#ifdef USE_ESP32
#include <esp_gap_ble_api.h>
#include <esp_gattc_api.h>
#endif

namespace esphome::grundfos_lc231 {

enum BaseSensor : uint8_t {
  WATER_LEVEL = 0,
  CIO1_LEVEL,
  CIO1_INPUT_CURRENT,
  CONTROLLER_TOTAL_ON_TIME,
  CONTROLLER_ACTIVE_PUMPING_TIME,
  MAINS_PHASE_TO_NEUTRAL_VOLTAGE,
  MAINS_PHASE_TO_PHASE_VOLTAGE,
  MAINS_UNIDENTIFIED_VOLTAGE,
  SYSTEM_ENERGY,
  PUMP_1_ENERGY,
  PUMP_2_ENERGY,
  DRY_RUNNING_LEVEL,
  PUMP_1_STOP_LEVEL,
  PUMP_1_START_LEVEL,
  PUMP_2_START_LEVEL,
  HIGH_LEVEL,
  PUMP_2_STOP_CANDIDATE,
  CIO1_MINIMUM,
  CIO1_MAXIMUM,
  CIO1_MAXIMUM_CANDIDATE,
  LIMIT_1_LEVEL_CANDIDATE,
  LIMIT_2_LEVEL_CANDIDATE,
  SHARED_COUNTER,
  RTC_BYTE_8,
  RTC_BYTE_11,
  RTC_SYNC_BYTE_9,
  RTC_CENTISECONDS_CANDIDATE,
  PUMP_1_NOMINAL_CURRENT,
  PUMP_2_NOMINAL_CURRENT,
  PUMP_1_TRIP_CLASS,
  PUMP_2_TRIP_CLASS,
  PUMP_1_SERVICE_HOURS_CANDIDATE,
  PUMP_2_SERVICE_HOURS_CANDIDATE,
  PUMP_1_SERVICE_MINUTES_CANDIDATE,
  PUMP_2_SERVICE_MINUTES_CANDIDATE,
  HIGH_LEVEL_AFTER_RUN_TIME,
  STOP_DELAY_TIME,
  FORCED_START_TIME,
  INTER_PUMP_DELAY,
  MAXIMUM_RUNNING_PUMPS,
  MAXIMUM_RUN_TIME,
  PUMP_PAUSE_TIME,
  RTC_UNIDENTIFIED_BYTE_10,
  PROTOCOL_ERRORS,
  RECONNECTIONS,
  REPLY_TIMEOUTS,
  LAST_POLL_AGE,
  UNIT_ADDRESS,
  UNIT_FAMILY,
  UNIT_TYPE,
  UNIT_VERSION,
  PRODUCTION_YEAR,
  PRODUCTION_WEEK,
  SYSTEM_POWER,
  SYSTEM_POWER_CANDIDATE,
  RUNTIME_DIFFERENCE,
  FAULT_WARNING,
  FAULT_ALARM,
  FAULT_PRIORITY,
  LATEST_EVENT_ID,
  ALARM_OCCURRENCES,
  WARNING_OCCURRENCES,
  HISTORY_GAPS,
  PANEL_LOCK_MODE,
  PIN_MODE,
  BASE_SENSOR_COUNT,
};

enum PumpSensor : uint8_t {
  LIFETIME_RUNS = 0,
  RUNS_LAST_HOUR,
  RUNS_LAST_24_HOURS,
  LIFETIME_RUNTIME,
  RUNTIME_LAST_24_HOURS,
  LAST_RUN_DURATION,
  RUNS_TODAY,
  RUNS_YESTERDAY,
  RUNTIME_TODAY,
  RUNTIME_YESTERDAY,
  LIVE_VOLTAGE,
  LIVE_CURRENT,
  LIVE_POWER,
  LIVE_POWER_FACTOR,
  LAST_RUN_CURRENT,
  LAST_RUN_POWER_FACTOR,
  LAST_RUN_POWER,
  POWER_CANDIDATE,
  AVERAGE_CYCLE_DURATION,
  AVERAGE_RUN_POWER,
  ENERGY_PER_START,
  PUMP_SENSOR_COUNT,
};

enum BinarySensorIndex : uint8_t {
  CONNECTED = 0,
  ABOVE_STOP_LEVEL,
  PUMP_1_RUNNING,
  PUMP_2_RUNNING,
  ACTIVE_ALARM,
  ACTIVE_WARNING,
  AUTOMATIC_TIME_SETTING,
  RUN_AND_PAUSE_ENABLED,
  RTC_WEEKDAY_CANDIDATE,
  SERVICE_ENABLED_CANDIDATE,
  MONITORING_AVAILABLE,
  PANEL_LOCKED,
  DST_ACTIVE,
  BINARY_SENSOR_COUNT,
};

enum TextSensorIndex : uint8_t {
  PUMP_1_CONTROL_SELECTION = 0,
  PUMP_2_CONTROL_SELECTION,
  MANUAL_START_RETURN_MODE,
  ACTIVE_ALARMS_RAW,
  ACTIVE_WARNINGS_RAW,
  LAST_ALARM,
  LAST_WARNING,
  LAST_ALARM_TIME,
  LAST_WARNING_TIME,
  PROTOCOL_STATUS,
  PRODUCT_TYPE,
  PRODUCT_NUMBER,
  SERIAL_NUMBER,
  PRODUCTION_CODE,
  APPLICATION_SOFTWARE,
  MOTOR_CONTROL_SOFTWARE,
  BLE_SOFTWARE,
  SYSTEM_NAME,
  GSC_VERSION,
  CONTROLLER_LOCAL_TIME,
  LAST_CLOCK_SYNCHRONIZATION,
  DST_SCHEDULE,
  STANDARD_UTC_OFFSET,
  LEVEL_CONTROL_PREFIX_RAW,
  CLOCK_RECORD_5E0000_RAW,
  CLOCK_RECORD_5E0001_RAW,
  CLOCK_RECORD_5E0002_RAW,
  CLOCK_RECORD_5E0003_RAW,
  CLOCK_RECORD_5E0004_RAW,
  RTC_WEEKDAY_EVIDENCE,
  RTC_RAW,
  DST_RAW,
  EVIDENCE_CHECKS,
  LAST_COUNTEREXAMPLE,
  ENERGY_RAW,
  LEVEL_CONTROL_SUFFIX_RAW,
  LEVEL_STATUS_RAW,
  SERVICE_CONFIG_RAW,
  SERVICE_STATUS_RAW,
  MOTOR_1_RAW,
  MOTOR_2_RAW,
  CIO1_CONFIG_RAW,
  TERMINAL_STATES_RAW,
  MAINS_CONFIG_RAW,
  CLOCK_SETTING_RAW,
  EVENT_METADATA_RAW,
  ALARM_SETTINGS_RAW,
  LIVE_1_EXTRA_RAW,
  LIVE_2_EXTRA_RAW,
  POWER_FACTOR_1_RAW,
  POWER_FACTOR_2_RAW,
  OTHER_ELECTRICAL_RAW,
  SEASON,
  FAULT_SUMMARY,
  HISTORY_STATUS,
  CONTROLLER_EVENT,
  EVENT_PAGE_1,
  EVENT_PAGE_2,
  EVENT_PAGE_3,
  EVENT_PAGE_4,
  EVENT_PAGE_5,
  EVENT_PAGE_6,
  EVENT_PAGE_7,
  EVENT_PAGE_8,
  RUN_POWER_EVIDENCE,
  TEXT_SENSOR_COUNT,
};

class GrundfosLC231Component : public Component, public ble_client::BLEClientNode {
 public:
  void setup() override;
  void set_ha_synced(bool synced) { this->ha_synced_ = synced; }
  void loop() override;
  void dump_config() override;
  void ble_before_disabled_event_handler();

#ifdef USE_ESP32
  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) override;
#endif

  void set_update_intervals(uint32_t fast, uint32_t regular, uint32_t slow) {
    this->polls_.set_intervals(fast, regular, slow);
  }

  void set_sensor(uint8_t index, sensor::Sensor *entity) {
    if (index < BASE_SENSOR_COUNT)
      this->sensors_[index] = entity;
  }
  void set_pump_sensor(uint8_t pump, uint8_t index, sensor::Sensor *entity) {
    if (pump < 2 && index < PUMP_SENSOR_COUNT)
      this->pump_sensors_[pump][index] = entity;
  }
  void set_binary_sensor(uint8_t index, binary_sensor::BinarySensor *entity) {
    if (index < BINARY_SENSOR_COUNT)
      this->binary_sensors_[index] = entity;
  }
  void set_text_sensor(uint8_t index, text_sensor::TextSensor *entity) {
    if (index < TEXT_SENSOR_COUNT)
      this->text_sensors_[index] = entity;
  }

 protected:
  void reset_connection_state_();
  void become_ready_();
  void send_request_(const RequestSpec &request_spec);
  void invalidate_readings_(uint32_t object_id);
  void fail_request_(const std::string &message, bool received_reply = false);
  void fail_link_(const std::string &message);
  void link_lost_();
  void publish_error_counts_(uint32_t now);
  void finish_request_();
  void record_error_(const std::string &message);

  void feed_notification_(const uint8_t *data, size_t length);
  bool handle_frame_(std::span<const uint8_t> frame);
  void decode_string_(uint8_t string_id, const uint8_t *data, size_t length);
  void decode_object_(uint32_t object_id, const uint8_t *data, size_t length);
  void check_(Check check, bool matches, const uint8_t *data, size_t length);
  void observe_clock_(const uint8_t *data);
  void decode_active_conditions_(bool alarm, const uint8_t *data, size_t length);
  void decode_pump_counters_(uint8_t pump, const uint8_t *data, size_t length);
  void decode_pump_daily_(uint8_t pump, const uint8_t *data, size_t length);
  void decode_live_electrical_(uint8_t pump, const uint8_t *data, size_t length);
  void decode_last_run_electrical_(uint8_t pump, const uint8_t *data, size_t length);
  void decode_event_(const uint8_t *data, size_t length);
  void finish_history_(const uint8_t *metadata);
  void publish_history_();
  void replay_history_(uint32_t now);
  void save_checkpoint_();
  void update_monitoring_();
  void decode_identification_(std::span<const uint8_t> data);
  void publish_performance_(uint8_t pump);
  static std::string format_record_(const EventRecord &record);
  void publish_event_(const EventRecord &event);
  void publish_controller_local_time_();
  void publish_last_clock_synchronization_();

  void publish_sensor_(BaseSensor index, float value);
  void publish_pump_sensor_(uint8_t pump, PumpSensor index, float value);
  void publish_binary_(BinarySensorIndex index, bool value);
  void publish_text_(TextSensorIndex index, const std::string &value);

  static uint32_t read_u32_(const uint8_t *data);
  static float read_f32_(const uint8_t *data);
  static std::string format_hex_(const uint8_t *data, size_t length);
  static std::string format_object_id_(uint32_t object_id);
  static std::string format_request_id_(const RequestSpec &request);
  static std::string format_local_timestamp_(uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                                             uint8_t minute, uint8_t second, const uint8_t *dst,
                                             const uint8_t *utc_offset);
  static std::string format_clock_timestamp_(const uint8_t *clock, const uint8_t *dst, const uint8_t *utc_offset);
  static std::string format_dst_schedule_(const uint8_t *data, size_t length);
  static std::string format_utc_offset_(const uint8_t *data, size_t length);
  static std::string format_event_timestamp_(uint32_t timestamp, const uint8_t *dst, const uint8_t *utc_offset);
  static bool is_event_scan_request_(const RequestSpec &request);
  static std::string manual_start_return_mode_(uint8_t value);
  static std::string control_selection_(uint16_t value);

  Evidence evidence_;
  WeekdayEvidence weekdays_;
  std::optional<std::array<uint8_t, 12>> cio_config_;
  std::array<std::optional<std::array<uint8_t, 15>>, 2> motor_config_;
  std::optional<std::array<uint16_t, 2>> service_hours_;
  std::optional<uint32_t> shared_counter_;
  std::array<uint8_t, 7> terminals_{};
  uint8_t terminal_mask_{0};
  std::array<sensor::Sensor *, BASE_SENSOR_COUNT> sensors_{};
  std::array<std::array<sensor::Sensor *, PUMP_SENSOR_COUNT>, 2> pump_sensors_{};
  std::array<binary_sensor::BinarySensor *, BINARY_SENSOR_COUNT> binary_sensors_{};
  std::array<text_sensor::TextSensor *, TEXT_SENSOR_COUNT> text_sensors_{};

  PollSchedule polls_;
  uint32_t next_request_at_{0};
  uint32_t request_deadline_{0};
  uint32_t setup_deadline_{0};
  uint64_t last_poll_at_{0};
  uint32_t next_age_update_{0};
  uint32_t reply_timeouts_{0};
  uint32_t reconnections_{0};
  LinkRecovery recovery_;
  bool restarting_ble_{false};
  bool discovering_{false};
  uint8_t unanswered_{0};
  bool errors_pending_{false};
  std::optional<uint32_t> last_error_report_;
  std::optional<uint32_t> last_error_status_;

  uint16_t characteristic_handle_{0};
  uint16_t cccd_handle_{0};
#ifdef USE_ESP32
  esp_gatt_write_type_t write_type_{ESP_GATT_WRITE_TYPE_NO_RSP};
#endif
  bool ble_disabled_{false};
  bool ever_ready_{false};
  bool setup_pending_{false};
  bool subscribed_{false};
  bool notification_registration_pending_{false};
  bool authenticated_{false};
  bool ready_{false};
  bool request_pending_{false};
  bool initial_event_scan_{true};
  EventHistory scan_{};
  EventHistory history_{};
  ESPPreferenceObject history_preference_;
  std::optional<EventCheckpoint> checkpoint_;
  bool history_valid_{false};
  bool ha_synced_{false};
  uint32_t next_replay_{0};
  uint32_t identification_next_{0};
  std::array<uint8_t, 123> identification_{};
  std::optional<Energy> energy_;
  std::array<std::optional<PumpTotals>, 2> totals_{};
  std::optional<float> pump_one_power_;
  std::optional<std::array<float, 2>> run_power_sample_;
  uint32_t next_power_check_{0};
  uint32_t last_alarm_at_{0};
  uint32_t last_warning_at_{0};
  bool alarm_valid_{false};
  bool warning_valid_{false};
  bool level_valid_{false};
  bool monitoring_available_{false};
  bool have_controller_local_time_{false};
  bool have_last_clock_sync_{false};
  bool have_dst_schedule_{false};
  bool have_standard_utc_offset_{false};
  bool warned_zero_utc_offset_{false};
  uint32_t protocol_errors_{0};

  RequestSpec pending_request_{};
  std::array<uint8_t, 7> controller_local_time_data_{};
  std::array<uint8_t, 10> last_clock_sync_data_{};
  std::array<uint8_t, 10> dst_schedule_data_{};
  std::array<uint8_t, 2> standard_utc_offset_data_{};
  GeniFrameReader frame_reader_;
};

}  // namespace esphome::grundfos_lc231

#pragma once

#include "esphome/core/defines.h"
#ifdef USE_LC231_UART
#include "esphome/components/uart/uart.h"
#include "geni_discovery.h"
#include "grundfos_lc231.h"

namespace esphome::grundfos_lc231 {

class GrundfosLC231UART : public GrundfosLC231Component, public uart::UARTDevice {
 public:
  GrundfosLC231UART() : GrundfosLC231Component(wired_route(0)) {}
  void setup() override;

 protected:
  bool service_transport_(uint32_t now) override;
  bool write_frame_(std::span<uint8_t> frame) override;
  void fail_link_(const std::string &message) override;
  void reset_transport_() override;
  void handle_handshake_(std::span<const uint8_t> frame) override;

  GeniDiscovery discovery_;
};

}  // namespace esphome::grundfos_lc231
#endif

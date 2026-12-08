#pragma once

#include "CapGpsLocationProvider.h"
#include <helpers/SensorManager.h>

#include <utility>

namespace platform_linux::radio {

class CapGpsSensorManager final : public SensorManager {
 public:
  explicit CapGpsSensorManager(std::string device_path = "/dev/ttyS0")
      : location_(std::move(device_path)) {}

  bool begin() override;
  bool querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) override;
  void loop() override;
  LocationProvider* getLocationProvider() override { return &location_; }

 private:
  CapGpsLocationProvider location_;
};

}  // namespace platform_linux::radio

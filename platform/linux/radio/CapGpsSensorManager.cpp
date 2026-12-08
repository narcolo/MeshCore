#include "CapGpsSensorManager.h"

namespace platform_linux::radio {

bool CapGpsSensorManager::begin() {
  // The Linux Companion's persisted GPS preference is applied after this
  // hook. The default is off, so do not open/read the receiver here.
  return true;  // A missing/busy GNSS UART must not fail radio startup.
}

bool CapGpsSensorManager::querySensors(uint8_t, CayenneLPP&) {
  // The first-stage GNSS screen is a local status view only. Do not add the
  // position to mesh telemetry; location sharing is a separate opt-in task.
  return true;
}

void CapGpsSensorManager::loop() { location_.loop(); }

}  // namespace platform_linux::radio

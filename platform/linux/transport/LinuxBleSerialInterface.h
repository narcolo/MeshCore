#pragma once

// Linux BLE transport implementing the Companion serial interface over
// BlueZ's D-Bus API and the Nordic UART Service profile.

#include "../../../src/helpers/BaseSerialInterface.h"
#include <cstdint>
#include <memory>

class LinuxBleSerialInterface : public BaseSerialInterface {
 public:
  // Public only so free functions in the .cpp (BlueZ D-Bus vtable
  // callbacks, which aren't members) can take an `Impl*` -- its
  // definition is still private to the .cpp (forward-declared here,
  // genuinely opaque to every other file).
  struct Impl;

  LinuxBleSerialInterface();
  // Not `override`: BaseSerialInterface (src/helpers/BaseSerialInterface.h,
  // official, unmodified) declares no destructor of its own, virtual or
  // otherwise -- a pre-existing property of every board's own
  // SerialBLEInterface too, not something to "fix" here.
  ~LinuxBleSerialInterface();

  // Mirrors SerialBLEInterface::begin() exactly (prefix + in/out name +
  // numeric PIN) -- see esp32/SerialBLEInterface.h's own doc comment on
  // this signature; "@@MAC" is not specially handled here (no efuse MAC
  // API on Linux), so callers on this platform must pass a real name.
  void begin(const char* prefix, const char* name, uint32_t pin_code);

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override;

  bool isConnected() const override;
  void loop() override;

  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;

 private:
  std::unique_ptr<Impl> impl_;
};

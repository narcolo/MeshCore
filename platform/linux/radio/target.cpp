#include "target.h"

#include <RadioLib.h>

#include "LinuxRadioLibHal.h"
#include "LinuxSX1262Init.h"

#include <helpers/ArduinoHelpers.h>  // Companion RNG interface

#include "HatPower.h"       // platform/linux/hardware/HatPower.h
#include "LinuxI2c.h"       // platform/linux/hardware/LinuxI2c.h
#include "LinuxSpi.h"       // platform/linux/hardware/LinuxSpi.h
#include "Pi4ioExpander.h"  // platform/linux/hardware/Pi4ioExpander.h

#include <memory>
#include <ctime>
#include <unistd.h>

namespace {

// Initial radio settings follow the upstream Companion build defaults.
constexpr platform_linux::radio::RadioParams kInitialRadioParams{
    /* frequencyMhz */ 869.618f,
    /* bandwidthKhz */ 62.5f,
    /* spreadingFactor */ 8,
    /* codingRate */ 8,
    /* syncWord */ 0x12,
    /* outputPowerDbm */ 22,
    /* preambleSymbols */ 17,
    /* tcxoVoltage */ 3.0f,
    /* currentLimitMa */ 140.0f,
};

// Cardputer Zero SX1262 GPIO and SPI wiring.
platform_linux::hardware::LinuxSpiDevice g_spi;
platform_linux::radio::LinuxRadioLibHal g_hal(g_spi);
Module g_module(&g_hal, RADIOLIB_NC, static_cast<std::uint32_t>(platform_linux::radio::LinuxRadioLibHal::PinNum::Irq),
                static_cast<std::uint32_t>(platform_linux::radio::LinuxRadioLibHal::PinNum::Rst),
                static_cast<std::uint32_t>(platform_linux::radio::LinuxRadioLibHal::PinNum::Busy));
CustomSX1262 g_sx1262(&g_module);

// Hardware state owned by radio_init(); torn down by radio_shutdown(),
// called both from radio_init()'s own failure-cleanup paths and from
// runtime/main.cpp's clean-exit path (see target.h).
platform_linux::hardware::HatPowerRails g_hat_power;
platform_linux::hardware::LinuxI2cBus g_i2c;
std::unique_ptr<platform_linux::hardware::Pi4ioExpander> g_pi4io;
std::unique_ptr<platform_linux::hardware::Pi4ioHatGate> g_pi4io_gate;

// Shared by radio_init()'s own failure-cleanup paths and radio_shutdown():
// reverses the PI4IO gate (best-effort) and power-rail state. SPI itself
// is closed by whichever caller still holds it open (radio_init()'s
// failure paths close it explicitly before calling this; radio_shutdown()
// closes it first too, below).
void restorePi4ioAndPower() {
  if (g_pi4io_gate) g_pi4io_gate->restore();
  g_hat_power.restore();
}

}  // namespace

SimMainBoard board;
CustomSX1262Wrapper radio_driver(g_sx1262, board);
SimRTCClock rtc_clock;
SimSensorManager sensors;

// Console output used by the Arduino compatibility helpers.
SimSerialClass Serial;

// Definitions for the Linux board and sensor interfaces.
LocationProvider* SimSensorManager::getLocationProvider() { return &sim_location_provider(); }

bool SimSensorManager::querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) {
  if ((requester_permissions & TELEM_PERM_LOCATION) && sim_location_provider().isValid()) {
    telemetry.addGPS(TELEM_CHANNEL_SELF, (float)node_lat, (float)node_lon, (float)node_altitude);
  }
  return true;
}

// Initialize the HAT power rails, optional I2C expander, and SPI radio.
bool radio_init() {
  if (!g_hat_power.enable()) {
    return false;
  }

  if (g_i2c.open("/dev/i2c-1")) {
    g_pi4io = std::make_unique<platform_linux::hardware::Pi4ioExpander>(g_i2c);
    if (g_pi4io->begin()) {
      g_pi4io_gate = std::make_unique<platform_linux::hardware::Pi4ioHatGate>(*g_pi4io);
      if (!g_pi4io_gate->enable()) {
        g_pi4io_gate.reset();
      }
    } else {
      g_pi4io.reset();
    }
  }
  // The I2C expander is optional; the radio can initialize without it.

  bool spi_opened = g_spi.open("/dev/spidev0.1", 1000000);
  if (!spi_opened) {
    spi_opened = g_spi.open("/dev/spidev0.0", 1000000);
  }
  if (!spi_opened) {
    restorePi4ioAndPower();
    return false;
  }

  if (!platform_linux::radio::initSX1262(g_sx1262, kInitialRadioParams)) {
    g_spi.close();
    restorePi4ioAndPower();
    return false;
  }

  return true;
}

void radio_pump_interrupt() { g_hal.pumpInterrupt(); }

void radio_shutdown() {
  g_spi.close();
  restorePi4ioAndPower();
}

mesh::LocalIdentity radio_new_identity() {
  static StdRNG rng;
  // seed=0 is a documented no-op in the Arduino shim's randomSeed()
  // (upstream/MeshCore-Solo/variants/sim/arduino/Arduino.h:
  // `if (seed != 0) ::srand(...)`) -- mix real time + pid, same pattern
  // tests/native/node_harness.cpp already uses, to avoid generating a
  // predictable identity from whatever unseeded state libc's rand() starts in.
  rng.begin((long)(time(nullptr) ^ (long)getpid()));
  return mesh::LocalIdentity(&rng);
}

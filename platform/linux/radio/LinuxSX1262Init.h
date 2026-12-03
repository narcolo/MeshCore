#pragma once
// SX1262 initialization shared by the real-radio target. The configured
// values come from RadioParams; the setup applies the same baseline RadioLib
// initialization calls used by the Companion radio backend.

#include <cstdint>

#include <RadioLib.h>
#include "LinuxRadioLibHal.h"

namespace platform_linux::radio {

// Modem and bring-up settings supplied to initSX1262().
struct RadioParams {
  float frequencyMhz;
  float bandwidthKhz;
  std::uint8_t spreadingFactor;
  std::uint8_t codingRate;
  std::uint8_t syncWord;
  std::int8_t outputPowerDbm;
  std::uint16_t preambleSymbols;
  float tcxoVoltage;
  float currentLimitMa;
};

// Configure a RadioLib SX1262 instance. Returns false if initialization
// fails, including after the fallback TCXO configuration attempt.
bool initSX1262(SX1262& radio, const RadioParams& params);

}  // namespace platform_linux::radio

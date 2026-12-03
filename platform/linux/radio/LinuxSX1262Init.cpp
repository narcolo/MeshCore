#include "LinuxSX1262Init.h"

namespace platform_linux::radio {

bool initSX1262(SX1262& radio, const RadioParams& params) {
  // Retry without TCXO control for modules that are already running their
  // oscillator.
  float tcxo = params.tcxoVoltage;
  int16_t status = radio.begin(params.frequencyMhz, params.bandwidthKhz, params.spreadingFactor,
                                params.codingRate, params.syncWord, params.outputPowerDbm,
                                params.preambleSymbols, tcxo, /* useRegulatorLDO */ false);
  if (status == RADIOLIB_ERR_SPI_CMD_FAILED || status == RADIOLIB_ERR_SPI_CMD_INVALID) {
    tcxo = 0.0f;
    status = radio.begin(params.frequencyMhz, params.bandwidthKhz, params.spreadingFactor,
                          params.codingRate, params.syncWord, params.outputPowerDbm,
                          params.preambleSymbols, tcxo, /* useRegulatorLDO */ false);
  }
  if (status != RADIOLIB_ERR_NONE) {
    return false;
  }

  // MeshCore packet framing uses the SX1262 CRC mode configured here.
  if (radio.setCRC(1) != RADIOLIB_ERR_NONE) {
    return false;
  }

  if (params.currentLimitMa > 0.0f) {
    if (radio.setCurrentLimit(params.currentLimitMa) != RADIOLIB_ERR_NONE) {
      return false;
    }
  }

  // This board switches the RF path through the SX1262 DIO2 pin.
  if (radio.setDio2AsRfSwitch(true) != RADIOLIB_ERR_NONE) {
    return false;
  }

  return true;
}

}  // namespace platform_linux::radio

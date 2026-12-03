#pragma once

#include <Mesh.h>

// The radio wrapper retains an Arduino SPI reference in its API. Linux
// configures SPI through LinuxSpiDevice, so this compatibility object is
// deliberately only a placeholder for the unused wrapper argument.
class SPIClass {};
inline SPIClass SPI;

#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include "SimMainBoard.h"
#include "SimRTCClock.h"
#include "SimSensorManager.h"
#include "SimLocationProvider.h"

extern SimMainBoard board;
extern CustomSX1262Wrapper radio_driver;
extern SimRTCClock rtc_clock;
extern SimSensorManager sensors;

bool radio_init();
void radio_pump_interrupt();
void radio_shutdown();
mesh::LocalIdentity radio_new_identity();

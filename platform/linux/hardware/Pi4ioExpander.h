#pragma once

// Originally from CardMesh (https://github.com/maxhayim/CardMesh),
// Copyright (c) 2026 Max Hayim, MIT License -- see NOTICE.md and
// LICENSE-CardMesh.txt in this directory. Namespace renamed from
// cardmesh::lora to platform_linux::hardware. Incorporates the
// PI4IOE5V6408 register-map correction verified against the Diodes
// DS40583 datasheet (see NOTICE.md for the full provenance of that fix) --
// this is NOT the register map the pinned CardMesh v0.3.1 commit this
// project previously depended on used.

#include <cstdint>
#include <optional>

#include "LinuxI2c.h"

namespace platform_linux::hardware {

// PI4IOE5V6408 8-bit I/O expander, register map per the datasheet
// (https://www.diodes.com/assets/Datasheets/PI4IOE5V6408.pdf). Only the P0
// snapshot/restore sequence CardputerZero's LoRa hat needs is modeled here
// -- see Pi4ioHatGate for what it's used for.
class Pi4ioExpander {
public:
    explicit Pi4ioExpander(LinuxI2cBus& bus, std::uint8_t address7 = 0x43) : bus_(bus), address_(address7) {}

    // Reads register 0x01 and checks the device acknowledged.
    bool begin();

    std::optional<std::uint8_t> readRegister8(std::uint8_t reg);
    bool writeRegister8(std::uint8_t reg, std::uint8_t value);

private:
    LinuxI2cBus& bus_;
    std::uint8_t address_;
};

// Snapshots the P0 bit of the direction/output/high-Z registers, drives P0
// as a direction=output, high-Z=disabled, level=high pin (the antenna
// switch enable) while the radio is in use, and restores the original
// register state on shutdown -- this is CardputerZero's LoRa hat gate
// signal; leaving it altered after exit affects the physical hat connector
// for whatever runs next.
class Pi4ioHatGate {
public:
    explicit Pi4ioHatGate(Pi4ioExpander& expander) : expander_(expander) {}

    bool enable();
    void restore();

private:
    Pi4ioExpander& expander_;
    bool active_ = false;
    std::uint8_t savedDirection_ = 0;
    std::uint8_t savedOutput_ = 0;
    std::uint8_t savedHighZ_ = 0;
};

}  // namespace platform_linux::hardware

// Adapted from CardMesh Linux hardware helpers; see NOTICE.md and
// LICENSE-CardMesh.txt for attribution and license. Register addresses
// follow the Diodes PI4IOE5V6408 datasheet.

#include "Pi4ioExpander.h"

#include <unistd.h>

namespace platform_linux::hardware {

bool Pi4ioExpander::begin() {
    // Register 01h: Device ID and Control (datasheet DS40583). Power-up
    // default is 1010_0010 (manufacturer ID in bits 7:4, reset-interrupt bit
    // 1 set) -- never 0 on a real device, so a zero or failed read means no
    // expander answered.
    const auto id = readRegister8(0x01);
    return id.has_value() && *id != 0;
}

std::optional<std::uint8_t> Pi4ioExpander::readRegister8(std::uint8_t reg) {
    std::uint8_t value = 0;
    if (bus_.writeThenRead(address_, &reg, 1, &value, 1)) {
        return value;
    }
    ::usleep(2000);
    if (!bus_.writeThenRead(address_, &reg, 1, &value, 1)) {
        return std::nullopt;
    }
    return value;
}

bool Pi4ioExpander::writeRegister8(std::uint8_t reg, std::uint8_t value) {
    const std::uint8_t payload[2] = {reg, value};
    // The expander occasionally NACKs a write immediately following another
    // transaction; one short-delay retry clears it reliably in practice.
    if (bus_.write(address_, payload, 2)) {
        return true;
    }
    ::usleep(2000);
    return bus_.write(address_, payload, 2);
}

// Register addresses and bit semantics verified directly against the
// PI4IOE5V6408 datasheet (Diodes DS40583 Rev 3-5, Table 2/4/5/6): every
// even address (including 02h) is reserved on this chip -- there is no
// "polarity inversion" register -- and 01h is Device ID/Control, where
// writing bit 0 issues a full software reset. An earlier register layout
// used here assumed a different (PCA9554-style) chip and would not
// reliably drive the antenna switch on real hardware.
namespace {
constexpr std::uint8_t kRegDirection = 0x03;  // 1 = output, 0 = input
constexpr std::uint8_t kRegOutput = 0x05;     // outgoing level for pins set as output
constexpr std::uint8_t kRegHighZ = 0x07;      // 1 = output disabled (high-Z), 0 = follows 05h
constexpr std::uint8_t kP0Bit = 0x01;         // P0 -> SX_ANT_SW on the Cap LoRa-1262
}  // namespace

bool Pi4ioHatGate::enable() {
    if (active_) {
        return true;
    }
    const auto direction = expander_.readRegister8(kRegDirection);
    const auto output = expander_.readRegister8(kRegOutput);
    const auto highZ = expander_.readRegister8(kRegHighZ);
    if (!direction.has_value() || !output.has_value() || !highZ.has_value()) {
        return false;
    }
    savedDirection_ = *direction;
    savedOutput_ = *output;
    savedHighZ_ = *highZ;

    // Order matters: latch the intended level and direction before
    // disabling high-Z, so the pin never glitches low while switching.
    const std::uint8_t newOutput = static_cast<std::uint8_t>(savedOutput_ | kP0Bit);
    const std::uint8_t newDirection = static_cast<std::uint8_t>(savedDirection_ | kP0Bit);
    const std::uint8_t newHighZ = static_cast<std::uint8_t>(savedHighZ_ & ~kP0Bit);

    if (!expander_.writeRegister8(kRegOutput, newOutput) || !expander_.writeRegister8(kRegDirection, newDirection) ||
        !expander_.writeRegister8(kRegHighZ, newHighZ)) {
        // Best-effort: don't leave a partial write in place.
        expander_.writeRegister8(kRegHighZ, savedHighZ_);
        expander_.writeRegister8(kRegDirection, savedDirection_);
        expander_.writeRegister8(kRegOutput, savedOutput_);
        return false;
    }

    active_ = true;
    return true;
}

void Pi4ioHatGate::restore() {
    if (!active_) {
        return;
    }
    // This controller owns only the P0 bit of each register; preserve
    // whatever other bits another I2C client may have changed meanwhile.
    const struct {
        std::uint8_t reg;
        std::uint8_t saved;
    } registers[] = {
        {kRegHighZ, savedHighZ_},
        {kRegDirection, savedDirection_},
        {kRegOutput, savedOutput_},
    };
    for (const auto& item : registers) {
        const auto current = expander_.readRegister8(item.reg);
        if (!current.has_value()) {
            continue;
        }
        const std::uint8_t restored = static_cast<std::uint8_t>((*current & ~kP0Bit) | (item.saved & kP0Bit));
        expander_.writeRegister8(item.reg, restored);
    }
    active_ = false;
}

}  // namespace platform_linux::hardware

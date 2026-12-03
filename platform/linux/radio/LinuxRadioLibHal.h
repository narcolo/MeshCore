#pragma once
// RadioLib HAL for the Cardputer Zero SX1262. GPIO and SPI operations are
// provided by the Linux hardware adapters in platform/linux/hardware.

#include <Hal.h> // RadioLibHal's actual header name (resolved via this project's own third_party/RadioLib/src)
#include <cstdint>
#include <map>
#include <memory>

#include "LinuxGpio.h"  // platform/linux/hardware/LinuxGpio.h
#include "LinuxSpi.h"   // platform/linux/hardware/LinuxSpi.h

namespace platform_linux::radio {

class LinuxRadioLibHal : public RadioLibHal {
public:
    enum class PinNum : std::uint32_t {
        Irq = 23,
        Rst = 26,
        Busy = 22,
    };

    explicit LinuxRadioLibHal(platform_linux::hardware::LinuxSpiDevice& spi);

    void pinMode(std::uint32_t pin, std::uint32_t mode) override;
    void digitalWrite(std::uint32_t pin, std::uint32_t value) override;
    // virtual, not final: TestableLinuxRadioLibHal (tests/native/
    // test_linux_radio_hal.cpp) overrides only this one method, so a unit
    // test can drive pumpInterrupt()'s real, unmodified logic against a
    // test-controlled pin level without opening any real device file.
    virtual std::uint32_t digitalRead(std::uint32_t pin);

    void attachInterrupt(std::uint32_t interruptNum, void (*interruptCb)(void), std::uint32_t mode) override;
    void detachInterrupt(std::uint32_t interruptNum) override;

    void delay(RadioLibTime_t ms) override;
    void delayMicroseconds(RadioLibTime_t us) override;
    RadioLibTime_t millis() override;
    RadioLibTime_t micros() override;
    long pulseIn(std::uint32_t pin, std::uint32_t state, RadioLibTime_t timeout) override;

    void spiBegin() override;
    void spiBeginTransaction() override;
    void spiTransfer(std::uint8_t* out, std::size_t len, std::uint8_t* in) override;
    void spiEndTransaction() override;
    void spiEnd() override;

    // Avoids a pure busy-spin in the one caller that loops on this Hal's
    // digitalRead() waiting for BUSY to clear (sx126xResetAGC(), in the
    // pinned upstream/MeshCore-Solo submodule's SX126xReset.h) -- RadioLib's
    // own default RadioLibHal::yield() is a no-op; this one actually
    // yields the CPU for a bounded, short interval instead.
    void yield() override;

    // Called once per tick, always from the same thread that calls
    // RadioLibWrapper::loop()/recvRaw()/startSendRaw() -- never from any
    // other thread. See this header's own comment above for why a plain
    // level read is correct here.
    void pumpInterrupt();

    // True once a packet is actively landing in hardware -- lets
    // RealRadioRadio's own target.h-equivalent choose a tight vs. a
    // slightly relaxed poll cadence if ever needed; not used by
    // CustomSX1262Wrapper/RadioLibWrapper itself.
    bool lastPumpInvokedCallback() const { return last_pump_invoked_callback_; }

private:
    platform_linux::hardware::LinuxSpiDevice& spi_;
    std::map<std::uint32_t, platform_linux::hardware::LinuxGpioLine> outputs_;
    std::map<std::uint32_t, platform_linux::hardware::LinuxGpioLine> inputs_;

    std::uint32_t interrupt_pin_ = RADIOLIB_NC;
    void (*interrupt_cb_)(void) = nullptr;
    bool last_pump_invoked_callback_ = false;
};

}  // namespace platform_linux::radio

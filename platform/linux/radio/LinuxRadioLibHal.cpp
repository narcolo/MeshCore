#include "LinuxRadioLibHal.h"

#include <cstring>
#include <ctime>
#include <sched.h>
#include <unistd.h>

namespace platform_linux::radio {

namespace {
constexpr const char* kGpioChip = "/dev/gpiochip0";
}

LinuxRadioLibHal::LinuxRadioLibHal(platform_linux::hardware::LinuxSpiDevice& spi)
    : RadioLibHal(/* input */ 0, /* output */ 1, /* low */ 0, /* high */ 1, /* rising */ 1, /* falling */ 2),
      spi_(spi) {}

void LinuxRadioLibHal::pinMode(std::uint32_t pin, std::uint32_t mode) {
    if (pin == RADIOLIB_NC) {
        return;
    }
    if (mode == GpioModeOutput) {
        if (outputs_.find(pin) != outputs_.end()) {
            return;
        }
        platform_linux::hardware::LinuxGpioLine line;
        if (line.requestOutput(kGpioChip, pin, false, "meshcore-cardputer-zero")) {
            outputs_.emplace(pin, std::move(line));
        }
        return;
    }
    if (inputs_.find(pin) != inputs_.end()) {
        return;
    }
    platform_linux::hardware::LinuxGpioLine line;
    if (line.requestInput(kGpioChip, pin, "meshcore-cardputer-zero")) {
        inputs_.emplace(pin, std::move(line));
    }
}

void LinuxRadioLibHal::digitalWrite(std::uint32_t pin, std::uint32_t value) {
    if (pin == RADIOLIB_NC) {
        return;
    }
    const auto found = outputs_.find(pin);
    if (found != outputs_.end()) {
        found->second.set(value != 0);
    }
}

std::uint32_t LinuxRadioLibHal::digitalRead(std::uint32_t pin) {
    if (pin == RADIOLIB_NC) {
        return 0;
    }
    const auto found = inputs_.find(pin);
    if (found == inputs_.end()) {
        return 0;
    }
    bool high = false;
    return found->second.get(&high) && high ? 1U : 0U;
}

void LinuxRadioLibHal::attachInterrupt(std::uint32_t interruptNum, void (*interruptCb)(void), std::uint32_t) {
    interrupt_pin_ = interruptNum;
    interrupt_cb_ = interruptCb;
}

void LinuxRadioLibHal::detachInterrupt(std::uint32_t interruptNum) {
    if (interrupt_pin_ == interruptNum) {
        interrupt_cb_ = nullptr;
        interrupt_pin_ = RADIOLIB_NC;
    }
}

void LinuxRadioLibHal::pumpInterrupt() {
    last_pump_invoked_callback_ = false;
    if (interrupt_cb_ == nullptr || interrupt_pin_ == RADIOLIB_NC) {
        return;
    }
    // Calls the real digitalRead() (virtual, so a test subclass can
    // override it) -- DIO1 is a latched level (see this class's header
    // comment), so a plain "is it high right now" read is the whole
    // mechanism. Invoking interrupt_cb_() more than once while DIO1 stays
    // high is harmless: RadioLibWrappers.cpp's own callback
    // (`state |= STATE_INT_READY`) is idempotent.
    if (digitalRead(interrupt_pin_) != 0) {
        interrupt_cb_();
        last_pump_invoked_callback_ = true;
    }
}

void LinuxRadioLibHal::delay(RadioLibTime_t ms) { ::usleep(static_cast<useconds_t>(ms) * 1000U); }

void LinuxRadioLibHal::delayMicroseconds(RadioLibTime_t us) { ::usleep(static_cast<useconds_t>(us)); }

RadioLibTime_t LinuxRadioLibHal::millis() {
    struct timespec time {};
    ::clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<RadioLibTime_t>(time.tv_sec * 1000ULL + time.tv_nsec / 1000000ULL);
}

RadioLibTime_t LinuxRadioLibHal::micros() {
    struct timespec time {};
    ::clock_gettime(CLOCK_MONOTONIC, &time);
    return static_cast<RadioLibTime_t>(time.tv_sec * 1000000ULL + time.tv_nsec / 1000ULL);
}

long LinuxRadioLibHal::pulseIn(std::uint32_t, std::uint32_t, RadioLibTime_t) { return 0; }

void LinuxRadioLibHal::spiBegin() {}

void LinuxRadioLibHal::spiBeginTransaction() {}

void LinuxRadioLibHal::spiTransfer(std::uint8_t* out, std::size_t len, std::uint8_t* in) {
    if (len == 0) {
        return;
    }
    if (!spi_.transfer(out, in, len) && in != nullptr) {
        std::memset(in, 0, len);
    }
}

void LinuxRadioLibHal::spiEndTransaction() {}

void LinuxRadioLibHal::spiEnd() {}

void LinuxRadioLibHal::yield() { ::sched_yield(); }

}  // namespace platform_linux::radio

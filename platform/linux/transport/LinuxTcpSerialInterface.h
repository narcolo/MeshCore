#pragma once

#include "../../../src/helpers/BaseSerialInterface.h"
#include <memory>

// Linux TCP Companion transport. Uses the same three-byte framing as the
// official SerialWifiInterface: '<' + uint16 LE length for commands and '>'
// + uint16 LE length for responses. The listener is IPv4 and nonblocking.
class LinuxTcpSerialInterface : public BaseSerialInterface {
 public:
  struct Impl;
  LinuxTcpSerialInterface();
  ~LinuxTcpSerialInterface();

  bool begin(const char* bind_address = "127.0.0.1", uint16_t port = 5000);
  uint16_t boundPort() const;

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

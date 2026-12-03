// Native entry point for the headless Companion process.
#include <Arduino.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <string>
#include <vector>
#include <unistd.h>

#if MESHCORE_REAL_RADIO
#include "../runtime/LinuxProcessLock.h"
#endif

#ifdef MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE
#include "target.h"
#endif

// Arduino sketch convention: no header declares these, every entry point
// just forward-declares and calls them (examples/companion_radio/main.cpp
// defines both).
void setup();
void loop();
#if MESHCORE_REAL_RADIO
void radio_shutdown();
#endif

namespace {
volatile sig_atomic_t keep_running = 1;

void requestShutdown(int) { keep_running = 0; }

} // namespace

bool linux_runtime_should_run() { return keep_running != 0; }

#ifdef MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE
namespace {
int bridgeFd(const char* name) {
  const char* value = std::getenv(name);
  if (!value || !*value) return -1;
  char* end = nullptr;
  long fd = std::strtol(value, &end, 10);
  if (*end || fd < 0 || fd > 0x7fffffff) return -1;
  return static_cast<int>(fd);
}

void pumpSimRadioBridge(int tx_fd, int rx_fd, std::vector<uint8_t>& rx_pending) {
  if (rx_fd >= 0) {
    uint8_t bytes[1024];
    for (;;) {
      ssize_t count = read(rx_fd, bytes, sizeof(bytes));
      if (count > 0) rx_pending.insert(rx_pending.end(), bytes, bytes + count);
      else if (count < 0 && errno == EINTR) continue;
      else break;
    }
    size_t consumed = 0;
    while (rx_pending.size() - consumed >= 1) {
      const size_t packet_size = rx_pending[consumed];
      if (!packet_size || packet_size > MAX_TRANS_UNIT) { consumed++; continue; }
      if (rx_pending.size() - consumed < packet_size + 1) break;
      radio_driver.injectRx(rx_pending.data() + consumed + 1, static_cast<int>(packet_size));
      fprintf(stderr, "SimRadio bridge injected %zu-byte packet.\n", packet_size);
      consumed += packet_size + 1;
    }
    if (consumed) rx_pending.erase(rx_pending.begin(), rx_pending.begin() + consumed);
  }

  if (tx_fd >= 0) {
    uint8_t packet[MAX_TRANS_UNIT];
    for (;;) {
      int count = radio_driver.pollTx(packet, sizeof(packet));
      if (count <= 0) break;
      fprintf(stderr, "SimRadio bridge forwarded %d-byte packet.\n", count);
      uint8_t framed[MAX_TRANS_UNIT + 1];
      framed[0] = static_cast<uint8_t>(count);
      std::memcpy(framed + 1, packet, static_cast<size_t>(count));
      size_t sent = 0;
      while (sent < static_cast<size_t>(count + 1)) {
        ssize_t n = write(tx_fd, framed + sent, static_cast<size_t>(count + 1) - sent);
        if (n > 0) sent += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else return;
      }
    }
  }
}
} // namespace
#endif

int main() {
  printf("MeshCore native Companion Radio -- Ctrl-C to quit.\n");
  struct sigaction action {};
  action.sa_handler = requestShutdown;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
#if MESHCORE_REAL_RADIO
  meshcore_linux::LinuxProcessLock singleton_lock;
  std::string lock_error;
  if (!singleton_lock.acquireRadioLock(lock_error)) {
    fprintf(stderr, "%s\n", lock_error.c_str());
    return 75;
  }
  fprintf(stderr, "Companion radio singleton lock acquired.\n");
#endif
  setup();
#ifdef MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE
  const int tx_fd = bridgeFd("MESHCORE_SIM_TX_FD");
  const int rx_fd = bridgeFd("MESHCORE_SIM_RX_FD");
  if (rx_fd >= 0) {
    const int flags = fcntl(rx_fd, F_GETFL, 0);
    if (flags >= 0) fcntl(rx_fd, F_SETFL, flags | O_NONBLOCK);
  }
  std::vector<uint8_t> rx_pending;
  if (tx_fd < 0 || rx_fd < 0) {
    fprintf(stderr, "SimRadio FD bridge enabled but MESHCORE_SIM_TX_FD/RX_FD are invalid.\n");
  } else {
    fprintf(stderr, "SimRadio process bridge active (no RF).\n");
  }
#endif
  while (keep_running) {
    loop();
#ifdef MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE
    if (tx_fd >= 0 && rx_fd >= 0) pumpSimRadioBridge(tx_fd, rx_fd, rx_pending);
#endif
    usleep(1000);
  }
#if MESHCORE_REAL_RADIO
  fprintf(stderr, "Companion received shutdown signal; releasing radio resources.\n");
  radio_shutdown();
  fprintf(stderr, "Companion radio resources released cleanly.\n");
#endif
  return 0;
}

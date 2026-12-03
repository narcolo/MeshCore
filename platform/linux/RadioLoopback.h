#pragma once
// Test-only adapter for moving queued SimRadio packets between two
// Companion processes. Production targets use the real radio adapter.

#include <SimRadio.h>
#include <cstdint>
#include <unistd.h>

namespace platform_linux {

// Drains every packet SimRadio has queued for transmission (via its
// public startSendRaw()) and writes each one, length-prefixed, to `fd`.
// Returns the number of packets written (0 if nothing was queued).
inline int pumpTxToFd(SimRadio& radio, int fd) {
  uint8_t buf[256];
  int n_packets = 0;
  for (;;) {
    int n = radio.pollTx(buf, sizeof(buf));
    if (n <= 0) break;
    uint8_t len = (uint8_t)n;
    if (write(fd, &len, 1) != 1) break;
    if (write(fd, buf, (size_t)n) != n) break;
    n_packets++;
  }
  return n_packets;
}

// Non-blocking: reads any whole, length-prefixed packets currently
// available on `fd` (as written by pumpTxToFd() on the other end) and
// injects each into `radio`'s receive queue via injectRx(). `fd` must
// already be set O_NONBLOCK by the caller. Returns the number injected.
inline int pumpFdToRx(SimRadio& radio, int fd) {
  uint8_t len;
  int n_packets = 0;
  for (;;) {
    ssize_t r = read(fd, &len, 1);
    if (r <= 0) break;
    uint8_t buf[256];
    size_t got = 0;
    while (got < len) {
      ssize_t rr = read(fd, buf + got, (size_t)len - got);
      if (rr <= 0) break;   // short read on a byte-stream pipe is possible; retry
      got += (size_t)rr;
    }
    if (got == len) {
      radio.injectRx(buf, (int)len);
      n_packets++;
    }
  }
  return n_packets;
}

}  // namespace platform_linux

#include "LinuxTcpSerialInterface.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr size_t kQueueFrames = 8;
constexpr size_t kIoBudget = 4096;
constexpr size_t kHeaderSize = 3;
constexpr size_t kMaxWireFrame = MAX_FRAME_SIZE + kHeaderSize;
}

struct LinuxTcpSerialInterface::Impl {
  struct OutFrame {
    uint8_t bytes[kMaxWireFrame];
    size_t size = 0;
    size_t sent = 0;
  };

  int listener = -1;
  int client = -1;
  bool enabled = false;
  bool configured = false;
  sockaddr_in address{};
  uint16_t port = 5000;
  uint8_t input[kMaxWireFrame]{};
  size_t input_used = 0;
  size_t input_needed = kHeaderSize;
  bool input_ready = false;
  uint8_t frame[MAX_FRAME_SIZE]{};
  size_t frame_size = 0;
  OutFrame output[kQueueFrames]{};
  size_t out_head = 0;
  size_t out_count = 0;

  static bool nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
  }

  void clearSession() {
    input_used = 0;
    input_needed = kHeaderSize;
    input_ready = false;
    frame_size = 0;
    out_head = out_count = 0;
  }

  void closeClient() {
    if (client >= 0) close(client);
    client = -1;
    clearSession();
  }

  bool listen() {
    if (listener >= 0) return true;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (!nonblocking(fd) || bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        ::listen(fd, 1) < 0) {
      close(fd);
      return false;
    }
    listener = fd;
    sockaddr_in actual{};
    socklen_t length = sizeof(actual);
    if (getsockname(listener, reinterpret_cast<sockaddr*>(&actual), &length) == 0)
      port = ntohs(actual.sin_port);
    return true;
  }

  void acceptClient() {
    if (!enabled || listener < 0) return;
    for (;;) {
      int fd = accept(listener, nullptr, nullptr);
      if (fd < 0) return;
      if (!nonblocking(fd)) { close(fd); continue; }
      if (client < 0) {
        client = fd;
        clearSession();
      } else {
        // One active client: refuse extras without disturbing the active one.
        close(fd);
      }
    }
  }

  void readClient() {
    if (client < 0 || input_ready) return;
    size_t budget = kIoBudget;
    while (budget && !input_ready) {
      if (input_used == input_needed) {
        if (input_needed == kHeaderSize) {
          const uint8_t type = input[0];
          const size_t len = static_cast<size_t>(input[1]) | (static_cast<size_t>(input[2]) << 8);
          if (type != '<' || len == 0 || len > MAX_FRAME_SIZE) { closeClient(); return; }
          input_needed += len;
        } else {
          frame_size = input_needed - kHeaderSize;
          std::memcpy(frame, input + kHeaderSize, frame_size);
          input_ready = true;
          return;
        }
      }
      ssize_t n = recv(client, input + input_used, input_needed - input_used, 0);
      if (n > 0) { input_used += static_cast<size_t>(n); budget -= static_cast<size_t>(n); continue; }
      if (n == 0) { closeClient(); return; }
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) return;
      closeClient(); return;
    }
  }

  void writeClient() {
    if (client < 0) return;
    size_t budget = kIoBudget;
    while (out_count && budget) {
      OutFrame& f = output[out_head];
      ssize_t n = send(client, f.bytes + f.sent, f.size - f.sent, MSG_NOSIGNAL);
      if (n > 0) {
        f.sent += static_cast<size_t>(n);
        budget -= static_cast<size_t>(n);
        if (f.sent == f.size) {
          f = {};
          out_head = (out_head + 1) % kQueueFrames;
          --out_count;
        }
        continue;
      }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
      closeClient(); return;
    }
  }

  void pump() {
    // Retire a disconnected peer before accepting the next queued connection.
    // This lets a reconnect complete on the next poll even when the old FIN
    // had not yet been observed on an earlier loop iteration.
    readClient();
    writeClient();
    acceptClient();
    readClient();
    writeClient();
  }
};

LinuxTcpSerialInterface::LinuxTcpSerialInterface() : impl_(new Impl()) {}
LinuxTcpSerialInterface::~LinuxTcpSerialInterface() { disable(); }

bool LinuxTcpSerialInterface::begin(const char* bind_address, uint16_t port) {
  in_addr parsed{};
  if (!bind_address || inet_pton(AF_INET, bind_address, &parsed) != 1) return false;
  impl_->address = {};
  impl_->address.sin_family = AF_INET;
  impl_->address.sin_addr = parsed;
  impl_->address.sin_port = htons(port);
  impl_->port = port;
  impl_->configured = true;
  return true;
}

uint16_t LinuxTcpSerialInterface::boundPort() const { return impl_->port; }
void LinuxTcpSerialInterface::enable() {
  if (impl_->enabled) return;
  if (!impl_->configured) begin();
  impl_->enabled = impl_->listen();
}
void LinuxTcpSerialInterface::disable() {
  impl_->enabled = false;
  impl_->closeClient();
  if (impl_->listener >= 0) close(impl_->listener);
  impl_->listener = -1;
}
bool LinuxTcpSerialInterface::isEnabled() const { return impl_->enabled; }
bool LinuxTcpSerialInterface::isConnected() const { return impl_->enabled && impl_->client >= 0; }
void LinuxTcpSerialInterface::loop() { impl_->pump(); }
bool LinuxTcpSerialInterface::isWriteBusy() const { return impl_->out_count == kQueueFrames; }

size_t LinuxTcpSerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (!impl_->enabled || impl_->client < 0 || !src || len == 0 || len > MAX_FRAME_SIZE ||
      impl_->out_count == kQueueFrames) return 0;
  size_t slot = (impl_->out_head + impl_->out_count) % kQueueFrames;
  auto& f = impl_->output[slot];
  f.bytes[0] = '>';
  f.bytes[1] = static_cast<uint8_t>(len & 0xff);
  f.bytes[2] = static_cast<uint8_t>((len >> 8) & 0xff);
  std::memcpy(f.bytes + kHeaderSize, src, len);
  f.size = kHeaderSize + len;
  f.sent = 0;
  ++impl_->out_count;
  impl_->writeClient();
  return len;
}

size_t LinuxTcpSerialInterface::checkRecvFrame(uint8_t dest[]) {
  if (!impl_->enabled || !dest) return 0;
  impl_->pump();
  if (!impl_->input_ready) return 0;
  std::memcpy(dest, impl_->frame, impl_->frame_size);
  const size_t size = impl_->frame_size;
  impl_->input_used = 0;
  impl_->input_needed = kHeaderSize;
  impl_->input_ready = false;
  impl_->frame_size = 0;
  return size;
}

#include "../platform/linux/transport/LinuxTcpSerialInterface.h"
#include "../src/helpers/MultiSerialInterface.h"

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

class FakeBleInterface : public BaseSerialInterface {
 public:
  bool enabled = false;
  bool connected = false;
  void enable() override { enabled = true; }
  void disable() override { enabled = false; connected = false; }
  bool isEnabled() const override { return enabled; }
  bool isConnected() const override { return enabled && connected; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t[], size_t len) override { return enabled ? len : 0; }
  size_t checkRecvFrame(uint8_t[]) override { return 0; }
};

static int connectTo(uint16_t port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  assert(connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
  return fd;
}

static void sendAll(int fd, const uint8_t* data, size_t len) {
  while (len) {
    ssize_t n = send(fd, data, len, 0);
    assert(n > 0);
    data += n;
    len -= static_cast<size_t>(n);
  }
}

static size_t receiveFrame(int fd, uint8_t* out, size_t cap) {
  uint8_t h[3];
  size_t have = 0;
  while (have < sizeof(h)) {
    ssize_t n = recv(fd, h + have, sizeof(h) - have, 0);
    assert(n > 0);
    have += static_cast<size_t>(n);
  }
  assert(h[0] == '>');
  size_t len = static_cast<size_t>(h[1]) | (static_cast<size_t>(h[2]) << 8);
  assert(len <= cap);
  have = 0;
  while (have < len) {
    ssize_t n = recv(fd, out + have, len - have, 0);
    assert(n > 0);
    have += static_cast<size_t>(n);
  }
  return len;
}

static size_t waitForFrame(LinuxTcpSerialInterface& server, uint8_t* out) {
  for (int i = 0; i < 500; ++i) {
    size_t n = server.checkRecvFrame(out);
    if (n) return n;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(false && "timed out waiting for Companion frame");
  return 0;
}

int main() {
  LinuxTcpSerialInterface server;
  assert(server.begin("127.0.0.1", 0));
  server.enable();
  assert(server.isEnabled());
  assert(server.boundPort() != 0);

  int client = connectTo(server.boundPort());
  server.loop();
  assert(server.isConnected());

  // Split header and payload over separate TCP writes.
  const uint8_t fragmented[] = {'<', 3, 0, 0x10, 0x20, 0x30};
  sendAll(client, fragmented, 1);
  server.loop();
  sendAll(client, fragmented + 1, 2);
  server.loop();
  sendAll(client, fragmented + 3, 1);
  server.loop();
  sendAll(client, fragmented + 4, 2);
  uint8_t out[MAX_FRAME_SIZE];
  assert(waitForFrame(server, out) == 3);
  assert(out[0] == 0x10 && out[1] == 0x20 && out[2] == 0x30);

  // Multiple complete commands in one TCP write remain separately framed.
  const uint8_t batched[] = {'<', 1, 0, 0x41, '<', 2, 0, 0x51, 0x52};
  sendAll(client, batched, sizeof(batched));
  assert(waitForFrame(server, out) == 1 && out[0] == 0x41);
  assert(waitForFrame(server, out) == 2 && out[0] == 0x51 && out[1] == 0x52);

  // Response uses the official '>' + little-endian length framing.
  const uint8_t response[] = {0xa1, 0xa2};
  assert(server.writeFrame(response, sizeof(response)) == sizeof(response));
  uint8_t response_out[MAX_FRAME_SIZE];
  assert(receiveFrame(client, response_out, sizeof(response_out)) == 2);
  assert(response_out[0] == response[0] && response_out[1] == response[1]);

  // An incomplete old session is discarded when that client disconnects.
  const uint8_t partial[] = {'<', 4, 0, 0x61};
  sendAll(client, partial, sizeof(partial));
  server.loop();
  close(client);
  server.loop();
  int client2 = connectTo(server.boundPort());
  server.loop();
  const uint8_t clean[] = {'<', 1, 0, 0x7e};
  sendAll(client2, clean, sizeof(clean));
  assert(waitForFrame(server, out) == 1 && out[0] == 0x7e);

  // Invalid oversized frame is rejected by closing only that TCP session.
  const uint8_t oversized[] = {'<', static_cast<uint8_t>(MAX_FRAME_SIZE + 1), 0};
  sendAll(client2, oversized, sizeof(oversized));
  server.loop();
  assert(!server.isConnected());
  close(client2);
  int client3 = connectTo(server.boundPort());
  int small_buffer = 1024;
  setsockopt(client3, SOL_SOCKET, SO_RCVBUF, &small_buffer, sizeof(small_buffer));
  server.loop();
  assert(server.isConnected());

  // Bounded queue and clean shutdown/re-enable.
  uint8_t large[MAX_FRAME_SIZE]{};
  for (int i = 0; i < 100000 && !server.isWriteBusy(); ++i)
    server.writeFrame(large, sizeof(large));
  assert(server.isWriteBusy());
  assert(server.writeFrame(large, sizeof(large)) == 0);
  close(client3);
  server.disable();
  assert(!server.isEnabled() && !server.isConnected());
  server.enable();
  assert(server.isEnabled());
  int client4 = connectTo(server.boundPort());
  server.loop();
  assert(server.isConnected());
  close(client4);
  server.disable();

  // TCP and BLE are independent children of the shared mux: TCP teardown
  // cannot clear a BLE connection, and a BLE disconnect cannot tear down TCP.
  LinuxTcpSerialInterface mux_tcp;
  FakeBleInterface fake_ble;
  MultiSerialInterface mux;
  assert(mux_tcp.begin("127.0.0.1", 0));
  assert(mux.addInterface(InterfaceType::Bluetooth, &fake_ble));
  assert(mux.addInterface(InterfaceType::WiFi, &mux_tcp));
  mux.enable();
  int mux_client = connectTo(mux_tcp.boundPort());
  mux.loop();
  fake_ble.connected = true;
  assert(mux.isConnected());
  close(mux_client);
  mux.loop();
  assert(mux.isConnected());
  fake_ble.connected = false;
  int mux_client2 = connectTo(mux_tcp.boundPort());
  mux.loop();
  assert(mux.isConnected());
  fake_ble.disable();
  assert(mux_tcp.isConnected() && mux.isConnected());
  close(mux_client2);
  mux.loop();
  assert(!mux.isConnected());
  mux.disable();
  return 0;
}

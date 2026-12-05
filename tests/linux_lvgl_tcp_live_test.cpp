#include "../platform/linux/app/CompanionTools.h"
#include "../platform/linux/app/CompanionUi.h"

#include <lvgl.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace meshcore_linux;

namespace {
int freePort() {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) throw std::runtime_error("socket() failed while selecting test port");
  sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    close(fd); throw std::runtime_error("bind() failed while selecting test port");
  }
  socklen_t size = sizeof(addr);
  getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &size);
  int port = ntohs(addr.sin_port);
  close(fd);
  return port;
}

pid_t startNode(const std::string& binary, const std::string& dir, int port,
                int tx_fd, int rx_fd, const int pipe_a_to_b[2], const int pipe_b_to_a[2]) {
  pid_t pid = fork();
  if (pid != 0) return pid;
  if (tx_fd == pipe_a_to_b[1]) { close(pipe_a_to_b[0]); close(pipe_b_to_a[1]); }
  else { close(pipe_a_to_b[1]); close(pipe_b_to_a[0]); }
  if (chdir(dir.c_str()) != 0) _exit(120);
  const int log_fd = open("runtime.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (log_fd >= 0) { dup2(log_fd, STDOUT_FILENO); dup2(log_fd, STDERR_FILENO); close(log_fd); }
  setenv("MESHCORE_TCP_BIND", "127.0.0.1", 1);
  setenv("MESHCORE_TCP_PORT", std::to_string(port).c_str(), 1);
  setenv("MESHCORE_SIM_TX_FD", std::to_string(tx_fd).c_str(), 1);
  setenv("MESHCORE_SIM_RX_FD", std::to_string(rx_fd).c_str(), 1);
  execl(binary.c_str(), binary.c_str(), static_cast<char*>(nullptr));
  _exit(121);
}

void require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}

bool connectClient(TcpFrameTransport& transport, CompanionTools& client, int port,
                   std::vector<Channel>& channels, std::vector<uint8_t>& public_key,
                   std::string& error) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
  while (std::chrono::steady_clock::now() < deadline) {
    error.clear();
    if (!transport.connect("127.0.0.1", static_cast<uint16_t>(port), error)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50)); continue;
    }
    client.resetSession();
    std::vector<uint8_t> self, device;
    if (!client.initialize(self, device, error, 3000)) return false;
    if (!decodeSelfPublicKey(self, public_key)) { error = "invalid Companion public key in self-info"; return false; }
    const uint8_t slots = device.size() > 3 ? device[3] : 8;
    if (!client.getChannels(slots, channels, error, 3000)) return false;
    error.clear();
    return true;
  }
  error = "SimRadio Companion TCP listener did not start";
  return false;
}

bool containsText(const std::vector<UiMessage>& messages, const std::string& text) {
  for (const auto& item : messages) if (item.text.find(text) != std::string::npos) return true;
  return false;
}
} // namespace

int main(int argc, char** argv) {
  if (argc < 2) { std::cerr << "usage: linux-lvgl-tcp-live-test SIM_COMPANION_BINARY\n"; return 2; }
  const char* temp_dir = std::getenv("TMPDIR");
  std::string temp_template = (temp_dir && *temp_dir ? temp_dir : "/tmp");
  if (temp_template.back() != '/') temp_template.push_back('/');
  temp_template += "meshcore-lvgl-live-XXXXXX";
  std::vector<char> temp_template_buf(temp_template.begin(), temp_template.end());
  temp_template_buf.push_back('\0');
  char* root_c = mkdtemp(temp_template_buf.data());
  if (!root_c) { std::cerr << "mkdtemp failed\n"; return 2; }
  const std::string root(root_c);
  const std::string node_a_dir = root + "/node-a";
  const std::string node_b_dir = root + "/node-b";
  std::filesystem::create_directories(node_a_dir);
  std::filesystem::create_directories(node_b_dir);
  int pipe_a_to_b[2], pipe_b_to_a[2];
  if (pipe(pipe_a_to_b) || pipe(pipe_b_to_a)) { std::cerr << "pipe failed\n"; return 2; }
  const int port_a = freePort(), port_b = freePort();
  pid_t node_a = startNode(argv[1], node_a_dir, port_a, pipe_a_to_b[1], pipe_b_to_a[0], pipe_a_to_b, pipe_b_to_a);
  pid_t node_b = startNode(argv[1], node_b_dir, port_b, pipe_b_to_a[1], pipe_a_to_b[0], pipe_a_to_b, pipe_b_to_a);
  close(pipe_a_to_b[0]); close(pipe_a_to_b[1]); close(pipe_b_to_a[0]); close(pipe_b_to_a[1]);

  int result = 0;
  try {
    require(node_a > 0 && node_b > 0, "failed to fork SimRadio Companion processes");
    require(createSimulatorDisplay(), "LVGL simulator display creation failed");
    std::string error;

    // Populate the receiver's official Companion queue while the GUI TCP
    // client is absent. The startup drain must discover it without a new
    // message arriving after the GUI handshake.
    TcpFrameTransport peer_transport;
    CompanionTools peer_client(peer_transport);
    std::vector<Channel> peer_channels;
    std::vector<uint8_t> peer_public_key;
    require(connectClient(peer_transport, peer_client, port_b, peer_channels, peer_public_key, error),
            "peer Companion handshake failed: " + error);
    require(peer_client.sendChannelMessage(0, "peer-queued-before-gui", 0x6a13efff, error, 3000),
            "peer pre-GUI channel send was not accepted: " + error);
    peer_transport.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    TcpFrameTransport ui_transport;
    CompanionTools ui_client(ui_transport);
    std::vector<Channel> channels;
    std::vector<uint8_t> ui_public_key;
    require(connectClient(ui_transport, ui_client, port_a, channels, ui_public_key, error), "GUI Companion handshake failed: " + error);
    require(!channels.empty() && channels[0].index == 0, "SimRadio Companion has no channel 0");
    std::cerr << "LIVE_SMOKE handshake=ok channels=" << channels.size() << " first=" << channels[0].name << '\n';

    auto ui = std::make_unique<CompanionUi>(ui_client, channels, root + "/ui-state", ui_public_key);
    ui->setStatus("TCP connected");
    ui->syncQueuedMessages();
    require(containsText(ui->messages(), "peer-queued-before-gui") && ui->unreadCount(0) == 1,
            "GUI startup sync did not recover the queued pre-launch message");
    std::cerr << "LIVE_SMOKE startup_queue_sync=ok unread=1\n";
    ui->key(UiKey::Enter); // open first channel
    ui->key(UiKey::Tab); // focus composer
    const std::string outbound = "ui-live-to-peer";
    for (unsigned char c : outbound) ui->text(c);
    ui->key(UiKey::Send);
    require(ui->draft().empty() && ui->messages().size() == 2 &&
            ui->messages()[1].state == "Accepted", "GUI channel send was not accepted");

    // The other Companion process receives this actual MeshCore group packet
    // through the pipe-linked SimRadio radios, then exposes it through its
    // normal official Companion message queue.
    require(connectClient(peer_transport, peer_client, port_b, peer_channels, peer_public_key, error),
            "peer Companion reconnect failed: " + error);
    IncomingMessage peer_received; bool available = false;
    bool got_ui_message = false;
    const auto receive_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < receive_deadline) {
      require(peer_client.syncNextMessage(peer_received, available, error, 1000), "peer queue read failed: " + error);
      if (available) {
        std::cerr << "LIVE_SMOKE peer_queue channel=" << peer_received.channel
                  << " index=" << static_cast<unsigned>(peer_received.channel_index)
                  << " text=" << peer_received.text << '\n';
        if (peer_received.channel && peer_received.channel_index == 0 && peer_received.text.find(outbound) != std::string::npos) {
          got_ui_message = true;
          break;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    require(got_ui_message, "GUI outgoing message did not reach the second SimRadio Companion");
    std::cerr << "LIVE_SMOKE outgoing=accepted peer_received=ok\n";

    require(peer_client.sendChannelMessage(0, "peer-live-reply", 0x6a13f001, error, 3000),
            "peer channel reply was not accepted: " + error);
    peer_transport.close();
    const auto gui_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < gui_deadline && !containsText(ui->messages(), "peer-live-reply")) {
      ui->pollCompanion(20);
      lv_timer_handler();
    }
    require(containsText(ui->messages(), "peer-live-reply"), "GUI did not show peer message in the open channel conversation");
    require(saveSimulatorScreenshot(root + "/live-conversation.ppm"), "failed to capture live conversation screenshot");
    std::cerr << "LIVE_SMOKE incoming=shown_in_channel conversation=ok screenshot=" << root << "/live-conversation.ppm\n";

    // Close the UI TCP session, reconnect a fresh Companion client, and
    // reconstruct the UI from its app-owned state file.
    ui.reset();
    ui_transport.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    require(connectClient(peer_transport, peer_client, port_b, peer_channels, peer_public_key, error),
            "peer reconnect before GUI disconnect test failed: " + error);
    require(peer_client.sendChannelMessage(0, "peer-queued-during-gui-disconnect", 0x6a13f002,
                                           error, 3000),
            "peer reconnect-test message was not accepted: " + error);
    peer_transport.close();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    TcpFrameTransport reconnect_transport;
    CompanionTools reconnect_client(reconnect_transport);
    std::vector<Channel> reconnect_channels;
    std::vector<uint8_t> reconnect_public_key;
    require(connectClient(reconnect_transport, reconnect_client, port_a, reconnect_channels, reconnect_public_key, error),
            "GUI Companion reconnect failed: " + error);
    CompanionUi restored_ui(reconnect_client, reconnect_channels, root + "/ui-state", reconnect_public_key);
    restored_ui.syncQueuedMessages();
    require(containsText(restored_ui.messages(), outbound) &&
            containsText(restored_ui.messages(), "peer-live-reply") &&
            containsText(restored_ui.messages(), "peer-queued-during-gui-disconnect") &&
            restored_ui.messages().size() == 4 && restored_ui.messages()[1].state == "Accepted",
            "conversation was not restored after TCP reconnect");
    std::cerr << "LIVE_SMOKE reconnect=ok restored_messages=4 startup_and_reconnect_queues=drained accepted_state=preserved\n";
  } catch (const std::exception& e) {
    std::cerr << "LIVE_SMOKE failed: " << e.what() << "\nlogs=" << root << '\n';
    result = 1;
  }

  if (node_a > 0) kill(node_a, SIGTERM);
  if (node_b > 0) kill(node_b, SIGTERM);
  int status = 0;
  if (node_a > 0) waitpid(node_a, &status, 0);
  if (node_b > 0) waitpid(node_b, &status, 0);
  if (result == 0) std::cerr << "LIVE_SMOKE result=PASS logs=" << root << '\n';
  return result;
}

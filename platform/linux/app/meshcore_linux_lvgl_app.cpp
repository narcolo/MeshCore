#include "CompanionTools.h"
#include "CompanionUi.h"
#include "UserServiceControl.h"

#include <lvgl.h>
#include <src/drivers/display/fb/lv_linux_fbdev.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

using namespace meshcore_linux;

namespace {
volatile std::sig_atomic_t shutdown_requested = 0;
void requestShutdown(int) { shutdown_requested = 1; }
}

int main(int argc, char** argv) {
  std::signal(SIGTERM, requestShutdown);
  std::signal(SIGINT, requestShutdown);
  std::string host = "127.0.0.1";
  uint16_t port = 5000;
  std::string input = "/dev/input/event0";
  std::string framebuffer = "/dev/fb0";
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--host" && i + 1 < argc) host = argv[++i];
    else if (arg == "--port" && i + 1 < argc) port = static_cast<uint16_t>(std::stoi(argv[++i]));
    else if (arg == "--input" && i + 1 < argc) input = argv[++i];
    else if (arg == "--fbdev" && i + 1 < argc) framebuffer = argv[++i];
    else if (arg == "--help") {
      std::cout << "Usage: meshcore-linux-lvgl-app [--host 127.0.0.1] [--port 5000] "
                   "[--input /dev/input/eventX] [--fbdev /dev/fb0]\n";
      return 0;
    }
  }

  lv_init();
  lv_display_t* display = lv_linux_fbdev_create();
  if (!display) { std::cerr << "LVGL framebuffer display creation failed\n"; return 1; }
  lv_display_set_resolution(display, 320, 170);
  lv_linux_fbdev_set_file(display, framebuffer.c_str());

  TcpFrameTransport transport;
  CompanionTools companion(transport);
  std::vector<uint8_t> self_info, device_info;
  std::vector<uint8_t> companion_public_key;
  std::string local_node_name;
  std::string error;
  uint8_t channel_slots = 8;
  std::vector<Channel> channels;
  std::vector<Contact> contacts;
  bool contacts_loaded = false;
  bool connected = transport.connect(host, port, error);
  if (connected) {
    connected = companion.initialize(self_info, device_info, error, 2500);
    if (connected) {
      decodeSelfPublicKey(self_info, companion_public_key);
      decodeSelfNodeName(self_info, local_node_name);
    }
    if (connected) {
      channel_slots = device_info.size() > 3 ? device_info[3] : 8;
      connected = companion.getChannels(channel_slots, channels, error, 2500);
    }
    if (connected) {
      contacts_loaded = companion.getContacts(contacts, error, 4000);
      connected = contacts_loaded;
    }
  }

  DisplaySleepControl display_sleep;
  std::string display_sleep_error;
  const bool display_sleep_ready = display_sleep.initialize(display_sleep_error);
  CompanionUi ui(companion, std::move(channels), {}, companion_public_key);
  ui.setChannelSlotCount(channel_slots);
  ui.setLocalNodeName(local_node_name);
  ui.setDisplaySleepTimeout(display_sleep.timeoutSeconds());
  if (display_sleep_ready)
    ui.setIncomingMessageActivityCallback([&display_sleep](const char*) {
      display_sleep.activity();
    });
  if (contacts_loaded) ui.setContacts(std::move(contacts));
  if (!connected) ui.setConnectionError(error);
  else if (!contacts_loaded) ui.setStatus(error);
  else if (companion_public_key.empty()) ui.setStatus("Identity unavailable; history is session-only");
  else ui.setStatus("TCP connected");
  ui.updateStatusHeader(connected);
  if (!display_sleep_ready) ui.setStatus("Display sleep unavailable: " + display_sleep_error);
  if (connected) ui.syncQueuedMessages();
  UserServiceControl service;
  EvdevKeyboard keyboard;
  std::string input_error;
  if (!keyboard.openDevice(input, input_error)) {
    ui.setStatus("Keyboard: " + input_error);
    std::cerr << input_error << '\n';
  }
  std::cerr << "MeshCore LVGL UI active at 320x170; Companion TCP "
            << (connected ? "connected" : "unavailable") << "\n";

  auto serviceStatus = [&]() {
    switch (service.state()) {
      case UserServiceState::Inactive: return std::string("Stopped");
      case UserServiceState::Activating: return std::string("Starting");
      case UserServiceState::Active: return std::string("Running");
      case UserServiceState::Deactivating: return std::string("Stopping");
      case UserServiceState::Failed: return std::string("Failed");
      default: return std::string("Unknown");
    }
  };
  service.refresh();
  uint64_t next_service_refresh = 0;
  uint64_t next_tcp_attempt = 0;
  bool companion_ready = connected;
  bool display_error_reported = false;
  while (!shutdown_requested) {
    keyboard.poll(ui, display_sleep_ready ? &display_sleep : nullptr);
    if (ui.takeDisplaySleepTimeoutChanged()) {
      std::string setting_error;
      if (!display_sleep.setTimeoutSeconds(ui.displaySleepTimeout(), setting_error))
        ui.setStatus("Display setting not saved: " + setting_error);
      else
        ui.setStatus(ui.displaySleepTimeout() == 0 ? "Display sleep off" : "Display timeout saved");
    }
    display_sleep.poll();
    if (!display_sleep.lastError().empty() && !display_error_reported) {
      ui.setStatus(display_sleep.lastError());
      display_error_reported = true;
    }
    service.poll();
    const uint64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (companion_ready && !transport.checkConnection()) {
      companion.resetSession();
      companion_ready = false;
      next_tcp_attempt = 0;
      ui.setStatus("TCP disconnected; reconnecting");
    }
    if (now >= next_service_refresh) {
      service.refresh();
      next_service_refresh = now + 1000;
    }
    ui.setServiceState(serviceStatus(), service.state() == UserServiceState::Active,
                       service.autostart(), service.operationBusy(), service.busy());
    const ServiceAction requested = ui.takeServiceAction();
    UserServiceAction operation = UserServiceAction::None;
    switch (requested) {
      case ServiceAction::Start: operation = UserServiceAction::Start; break;
      case ServiceAction::Stop: operation = UserServiceAction::Stop; break;
      case ServiceAction::Enable: operation = UserServiceAction::Enable; break;
      case ServiceAction::Disable: operation = UserServiceAction::Disable; break;
      default: break;
    }
    if (operation != UserServiceAction::None) {
      std::string operation_error;
      if (!service.request(operation, operation_error))
        ui.setStatus("Service: " + operation_error);
    }

    if (service.state() == UserServiceState::Inactive || service.state() == UserServiceState::Failed) {
      if (companion_ready) {
        transport.close();
        companion.resetSession();
        companion_ready = false;
        ui.setStatus("Companion stopped");
      }
    } else if (service.state() == UserServiceState::Active && !companion_ready && now >= next_tcp_attempt) {
      std::string reconnect_error;
      std::vector<uint8_t> reconnect_self, reconnect_device;
      std::vector<uint8_t> reconnect_public_key;
      std::string reconnect_node_name;
      std::vector<Channel> reconnect_channels;
      std::vector<Contact> reconnect_contacts;
      bool reconnect_contacts_loaded = false;
      bool ready = transport.connect(host, port, reconnect_error) &&
          companion.initialize(reconnect_self, reconnect_device, reconnect_error, 900);
      if (ready) {
        decodeSelfPublicKey(reconnect_self, reconnect_public_key);
        decodeSelfNodeName(reconnect_self, reconnect_node_name);
      }
      if (ready) {
        const uint8_t slots = reconnect_device.size() > 3 ? reconnect_device[3] : 8;
        ready = companion.getChannels(slots, reconnect_channels, reconnect_error, 900);
        if (ready) ui.setChannelSlotCount(slots);
      }
      if (ready) {
        reconnect_contacts_loaded = companion.getContacts(reconnect_contacts, reconnect_error, 2000);
        ready = reconnect_contacts_loaded;
      }
      if (ready) {
        companion_ready = true;
        if (!reconnect_public_key.empty()) ui.setCompanionPublicKey(reconnect_public_key);
        ui.setLocalNodeName(std::move(reconnect_node_name));
        ui.setChannels(std::move(reconnect_channels));
        ui.setContacts(std::move(reconnect_contacts));
        ui.setStatus("TCP connected");
        ui.syncQueuedMessages();
      } else {
        transport.close();
        ui.setStatus("Waiting for TCP: " + reconnect_error);
      }
      next_tcp_attempt = now + 750;
    }
    if (companion_ready) ui.pollCompanion(10);
    ui.updateStatusHeader(companion_ready);
    lv_timer_handler();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  keyboard.close();
  display_sleep.restoreForExit();
  transport.close();
  lv_deinit();
  return 0;
}

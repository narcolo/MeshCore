#include "CompanionTools.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <unistd.h>

using namespace meshcore_linux;

namespace {
void printHelp() {
  std::cout << "MeshCore Linux Companion tools (official Companion protocol)\n"
               "Commands: contacts | pending | ping <pubkey> | route <pubkey> |\n"
               "          trace <pubkey> | msg <pubkey> <text> | accept <pubkey> | quit\n"
               "Public keys are 64 hex characters. ping/trace/msg transmit RF.\n";
}

std::vector<uint8_t> keyFrom(const std::string& token) {
  std::vector<uint8_t> key;
  if (!parseHex(token, key) || key.size() != 32) key.clear();
  return key;
}

void printContact(const Contact& c) {
  std::cout << c.name << "  type=" << static_cast<unsigned>(c.type)
            << "  key=" << c.public_key << "  route=" << hex(c.path.data(), c.path.size()) << '\n';
}

bool contacts(CompanionTools& tools, std::vector<Contact>& list) {
  std::string error;
  if (!tools.getContacts(list, error)) { std::cerr << "contacts: " << error << '\n'; return false; }
  for (const auto& contact : list) printContact(contact);
  std::cout << list.size() << " contacts\n";
  return true;
}

void handle(CompanionTools& tools, const std::vector<Contact>& known, const std::string& line) {
  std::istringstream input(line);
  std::string command, arg;
  input >> command;
  if (command.empty()) return;
  if (command == "help") { printHelp(); return; }
  if (command == "contacts") { std::vector<Contact> list; contacts(tools, list); return; }
  if (command == "pending") {
    auto pending = tools.pendingContacts();
    for (const auto& contact : pending) printContact(contact);
    std::cout << pending.size() << " pending contact(s) in this session\n";
    return;
  }
  if (command == "accept") {
    input >> arg;
    auto key = keyFrom(arg);
    if (key.empty()) { std::cerr << "accept requires a full 64-character public key\n"; return; }
    std::string error;
    if (tools.acceptDiscovered(hex(key.data(), key.size()), error)) std::cout << "Contact added\n";
    else std::cerr << "accept: " << error << '\n';
    return;
  }
  if (command == "ping" || command == "route" || command == "trace" || command == "msg") {
    input >> arg;
    auto key = keyFrom(arg);
    if (key.empty()) { std::cerr << command << " requires a full 64-character public key\n"; return; }
    std::string error;
    std::vector<uint8_t> result;
    if (command == "ping") {
      if (tools.ping(key, result, error)) std::cout << "Status response: " << hex(result.data(), result.size()) << '\n';
      else std::cerr << "ping: " << error << '\n';
    } else if (command == "route") {
      if (tools.getAdvertPath(key, result, error)) std::cout << "Advert route response: " << hex(result.data(), result.size()) << '\n';
      else std::cerr << "route: " << error << '\n';
    } else if (command == "trace") {
      auto found = std::find_if(known.begin(), known.end(), [&](const Contact& c) { return c.public_key == hex(key.data(), key.size()); });
      if (found == known.end()) { std::cerr << "trace: contact not in current contact snapshot; run contacts\n"; return; }
      if (tools.tracePath(*found, result, error)) std::cout << "Trace response: " << hex(result.data(), result.size()) << '\n';
      else std::cerr << "trace: " << error << '\n';
    } else {
      std::string text; std::getline(input >> std::ws, text);
      if (text.empty()) { std::cerr << "msg requires text\n"; return; }
      MessageDiagnostic diagnostic;
      uint32_t timestamp = static_cast<uint32_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
      if (!tools.submitDirectMessage(key, text, timestamp, diagnostic, error)) std::cerr << "msg: " << error << '\n';
      else {
        std::cout << "Message accepted by Companion; awaiting ACK for up to " << diagnostic.timeout_ms << " ms\n";
        if (tools.waitForMessage(diagnostic.id, diagnostic, error))
          std::cout << "Message ACK confirmed, RTT=" << diagnostic.rtt_ms << " ms\n";
        else std::cout << "Message delivery unconfirmed: " << error << '\n';
      }
    }
    return;
  }
  if (command == "quit" || command == "exit") return;
  std::cerr << "Unknown command; type help\n";
}
} // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  uint16_t port = 5000;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--host" && i + 1 < argc) host = argv[++i];
    else if (arg == "--port" && i + 1 < argc) port = static_cast<uint16_t>(std::strtoul(argv[++i], nullptr, 10));
    else if (arg == "--help" || arg == "-h") { printHelp(); return 0; }
    else { std::cerr << "Unknown option: " << arg << '\n'; printHelp(); return 2; }
  }
  TcpFrameTransport transport;
  std::string error;
  if (!transport.connect(host, port, error)) { std::cerr << error << '\n'; return 1; }
  CompanionTools tools(transport);
  std::vector<uint8_t> self_info, device_info;
  if (!tools.initialize(self_info, device_info, error)) {
    std::cerr << "Companion initialization failed: " << error << '\n'; return 1;
  }
  if (self_info.size() >= 36) std::cout << "Connected identity: " << hex(&self_info[4], 32) << '\n';
  if (device_info.size() >= 80) {
    std::string version(reinterpret_cast<const char*>(&device_info[60]),
                        strnlen(reinterpret_cast<const char*>(&device_info[60]), 20));
    std::cout << "Firmware: " << version << '\n';
  }
  std::vector<Contact> known;
  contacts(tools, known);
  printHelp();
  std::cout << "meshcore> " << std::flush;
  bool quit = false;
  std::string input_buffer;
  while (!quit) {
    pollfd input_fd{STDIN_FILENO, POLLIN, 0};
    int ready = poll(&input_fd, 1, 100);
    if (ready > 0 && (input_fd.revents & (POLLIN | POLLHUP))) {
      char bytes[256];
      ssize_t n = ::read(STDIN_FILENO, bytes, sizeof(bytes));
      if (n > 0) input_buffer.append(bytes, static_cast<size_t>(n));
      size_t newline;
      while ((newline = input_buffer.find('\n')) != std::string::npos) {
        std::string line = input_buffer.substr(0, newline);
        input_buffer.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "quit" || line == "exit") { quit = true; break; }
        if (line == "contacts") contacts(tools, known);
        else handle(tools, known, line);
        std::cout << "meshcore> " << std::flush;
      }
      if (n == 0) {
        if (!input_buffer.empty()) handle(tools, known, input_buffer);
        break;
      }
    }
    Event event;
    while (tools.nextEvent(event, 1)) {
      if (event.type == EventType::NewAdvert) {
        Contact discovered;
        if (decodeContact(event.frame, discovered)) {
          std::cout << "\nPending new contact: "; printContact(discovered);
          std::cout << "Use accept " << discovered.public_key << " to add it.\nmeshcore> " << std::flush;
        }
      } else if (event.type == EventType::SendConfirmed) {
        if (event.frame.size() >= 9) {
          uint32_t ack = static_cast<uint32_t>(event.frame[1]) |
                         (static_cast<uint32_t>(event.frame[2]) << 8) |
                         (static_cast<uint32_t>(event.frame[3]) << 16) |
                         (static_cast<uint32_t>(event.frame[4]) << 24);
          bool matched = false;
          for (const auto& entry : tools.messages()) {
            if (entry.second.ack_code == ack && entry.second.state == DeliveryState::Delivered) {
              std::cout << "\nMessage #" << entry.first << " delivery confirmed by ACK, RTT="
                        << entry.second.rtt_ms << " ms\n";
              matched = true;
            }
          }
          if (!matched) std::cout << "\nACK event received for another Companion client\n";
        }
        std::cout << "meshcore> " << std::flush;
      }
    }
  }
  return 0;
}

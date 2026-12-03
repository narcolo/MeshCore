#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace meshcore_linux {

struct StoredUiMessage {
  uint32_t timestamp = 0;
  bool outgoing = false;
  std::string state;
  std::string text;
};

struct ChannelHistory {
  uint32_t unread = 0;
  std::string draft;
  std::vector<StoredUiMessage> messages;
};

// Small, versioned, app-owned atomic snapshot for the first persistent
// conversation. It records the verified full public identity and a SHA-256
// fingerprint of the channel secret; the secret itself is never written.
class ChannelHistoryStore {
 public:
  explicit ChannelHistoryStore(std::string directory);
  bool load(const std::vector<uint8_t>& companion_public_key,
            uint8_t channel_index, const std::string& channel_name,
            const std::vector<uint8_t>& secret_fingerprint,
            ChannelHistory& history, bool& matched,
            std::string& error) const;
  bool save(const std::vector<uint8_t>& companion_public_key,
            uint8_t channel_index, const std::string& channel_name,
            const std::vector<uint8_t>& secret_fingerprint,
            const ChannelHistory& history,
            std::string& error) const;
  static std::string defaultDirectory();

 private:
  std::string directory_;
  std::string pathFor(const std::vector<uint8_t>& companion_public_key,
                      uint8_t channel_index, const std::string& channel_name,
                      const std::vector<uint8_t>& secret_fingerprint) const;
};

std::vector<uint8_t> channelSecretFingerprint(const uint8_t* data, size_t length);

} // namespace meshcore_linux

#pragma once

#include <cstdint>
#include <cstddef>
#include <map>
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
  uint64_t unread = 0;
  std::string draft;
  std::vector<StoredUiMessage> messages;
};

struct ChannelHistoryIndex {
  std::string path;
  std::vector<uint8_t> companion_public_key;
  uint8_t channel_index = 0;
  std::string channel_name;
  std::vector<uint8_t> secret_fingerprint;
  bool file_exists = false;
  std::string draft;
  uint64_t unread = 0;
  uint64_t unread_offset = 0;
  uint64_t valid_end = 0;
  uint64_t state_valid_end = 0;
  std::vector<uint64_t> record_offsets;
  std::map<size_t, std::string> state_overrides;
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
  // Merge records recovered from an older backup. Existing records (and their
  // delivery state) win; matching duplicate occurrences are counted so two
  // legitimate identical messages remain distinct.
  bool mergeBackup(const std::vector<uint8_t>& companion_public_key,
                   uint8_t channel_index, const std::string& channel_name,
                   const std::vector<uint8_t>& secret_fingerprint,
                   const ChannelHistory& backup, std::string& error) const;
  bool openPaged(const std::vector<uint8_t>& companion_public_key,
                 uint8_t channel_index, const std::string& channel_name,
                 const std::vector<uint8_t>& secret_fingerprint,
                 ChannelHistoryIndex& index, bool& matched, std::string& error) const;
  bool loadPage(const ChannelHistoryIndex& index, size_t begin, size_t count,
                std::vector<StoredUiMessage>& page, std::string& error) const;
  bool append(ChannelHistoryIndex& index, const StoredUiMessage& message,
              size_t& message_index, std::string& error) const;
  bool setUnread(ChannelHistoryIndex& index, uint64_t unread, std::string& error) const;
  bool updateState(ChannelHistoryIndex& index, size_t message_index,
                   const std::string& state, std::string& error) const;
  bool setDraft(ChannelHistoryIndex& index, const std::string& draft, std::string& error) const;
  static std::string defaultDirectory();

 private:
  std::string directory_;
  std::string pathFor(const std::vector<uint8_t>& companion_public_key,
                      uint8_t channel_index, const std::string& channel_name,
                      const std::vector<uint8_t>& secret_fingerprint) const;
};

std::vector<uint8_t> channelSecretFingerprint(const uint8_t* data, size_t length);

} // namespace meshcore_linux

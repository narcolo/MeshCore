#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace meshcore_linux {

struct StoredDirectMessage {
  uint32_t sender_timestamp = 0;
  uint32_t received_timestamp = 0;
  bool outgoing = false;
  uint8_t path_len = 0xff;
  std::string state;
  std::string text;
};

struct DirectMessageHistoryIndex {
  std::string path;
  std::vector<uint8_t> local_public_key;
  std::vector<uint8_t> remote_public_key;
  std::string draft;
  bool file_exists = false;
  uint64_t unread = 0;
  uint64_t unread_offset = 0;
  uint64_t valid_end = 0;
  uint64_t state_valid_end = 0;
  std::vector<uint64_t> record_offsets;
  std::vector<uint32_t> incoming_received_timestamps;
  std::map<size_t, std::string> state_overrides;
};

class DirectMessageHistoryStore {
 public:
  explicit DirectMessageHistoryStore(std::string directory);
  bool load(const std::vector<uint8_t>& local_public_key,
            const std::vector<uint8_t>& remote_public_key,
            std::vector<StoredDirectMessage>& messages,
            uint64_t& unread,
            std::string& error) const;
  bool save(const std::vector<uint8_t>& local_public_key,
            const std::vector<uint8_t>& remote_public_key,
            const std::vector<StoredDirectMessage>& messages,
            uint64_t unread,
            std::string& error) const;
  bool mergeBackup(const std::vector<uint8_t>& local_public_key,
                   const std::vector<uint8_t>& remote_public_key,
                   const std::vector<StoredDirectMessage>& backup,
                   uint64_t backup_unread,
                   std::string& error) const;
  bool openPaged(const std::vector<uint8_t>& local_public_key,
                 const std::vector<uint8_t>& remote_public_key,
                 DirectMessageHistoryIndex& index, std::string& error,
                 bool create_if_missing = true) const;
  bool loadPage(const DirectMessageHistoryIndex& index, size_t begin, size_t count,
                std::vector<StoredDirectMessage>& page, std::string& error) const;
  bool append(DirectMessageHistoryIndex& index, const StoredDirectMessage& message,
              size_t& message_index, std::string& error) const;
  bool setUnread(DirectMessageHistoryIndex& index, uint64_t unread, std::string& error) const;
  bool updateState(DirectMessageHistoryIndex& index, size_t message_index,
                   const std::string& state, std::string& error) const;
  bool setDraft(DirectMessageHistoryIndex& index, const std::string& draft, std::string& error) const;

 private:
  std::string directory_;
  std::string pathFor(const std::vector<uint8_t>& local_public_key,
                      const std::vector<uint8_t>& remote_public_key) const;
};

} // namespace meshcore_linux

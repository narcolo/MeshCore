#pragma once

#include <cstdint>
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

class DirectMessageHistoryStore {
 public:
  explicit DirectMessageHistoryStore(std::string directory);
  bool load(const std::vector<uint8_t>& local_public_key,
            const std::vector<uint8_t>& remote_public_key,
            std::vector<StoredDirectMessage>& messages,
            uint32_t& unread,
            std::string& error) const;
  bool save(const std::vector<uint8_t>& local_public_key,
            const std::vector<uint8_t>& remote_public_key,
            const std::vector<StoredDirectMessage>& messages,
            uint32_t unread,
            std::string& error) const;

 private:
  std::string directory_;
  std::string pathFor(const std::vector<uint8_t>& local_public_key,
                      const std::vector<uint8_t>& remote_public_key) const;
};

} // namespace meshcore_linux

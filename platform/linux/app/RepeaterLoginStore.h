#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace meshcore_linux {

enum class RepeaterPasswordChoice : uint8_t { Empty = 0, Hello = 1, Custom = 2 };

struct SavedRepeaterLogin {
  RepeaterPasswordChoice choice = RepeaterPasswordChoice::Empty;
  std::string custom_password;
};

// App-owned, owner-only credential snapshot. The full local and remote public
// keys are part of both the file name and contents; private identities are
// never stored here.
class RepeaterLoginStore {
 public:
  explicit RepeaterLoginStore(std::string directory);
  bool load(const std::vector<uint8_t>& local_key, const std::vector<uint8_t>& remote_key,
            SavedRepeaterLogin& login, bool& found, std::string& error) const;
  bool save(const std::vector<uint8_t>& local_key, const std::vector<uint8_t>& remote_key,
            const SavedRepeaterLogin& login, std::string& error) const;
  bool erase(const std::vector<uint8_t>& local_key, const std::vector<uint8_t>& remote_key,
             std::string& error) const;

 private:
  std::string directory_;
  std::string pathFor(const std::vector<uint8_t>& local_key,
                      const std::vector<uint8_t>& remote_key) const;
};

} // namespace meshcore_linux

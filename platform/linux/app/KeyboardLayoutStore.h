#pragma once

#include <string>

namespace meshcore_linux {

enum class KeyboardLayout { US, PolishProgrammer };

class KeyboardLayoutStore {
 public:
  explicit KeyboardLayoutStore(std::string path = {});
  KeyboardLayout load() const;
  bool save(KeyboardLayout layout, std::string& error) const;
  const std::string& path() const { return path_; }

 private:
  std::string path_;
};

}  // namespace meshcore_linux

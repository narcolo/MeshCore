#pragma once

#include <string>

namespace meshcore_linux {

class LinuxProcessLock {
 public:
  LinuxProcessLock() = default;
  ~LinuxProcessLock();
  LinuxProcessLock(const LinuxProcessLock&) = delete;
  LinuxProcessLock& operator=(const LinuxProcessLock&) = delete;

  bool acquireRadioLock(std::string& error);
  bool acquirePath(const std::string& path, std::string& error);

 private:
  int fd_ = -1;
};

} // namespace meshcore_linux

#include "LinuxProcessLock.h"

#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace meshcore_linux {

LinuxProcessLock::~LinuxProcessLock() {
  if (fd_ >= 0) close(fd_);
}

bool LinuxProcessLock::acquireRadioLock(std::string& error) {
  const uid_t uid = getuid();
  char runtime_dir[96];
  std::snprintf(runtime_dir, sizeof(runtime_dir), "/run/user/%lu", static_cast<unsigned long>(uid));
  struct stat runtime_stat {};
  const bool runtime_ok = stat(runtime_dir, &runtime_stat) == 0 && S_ISDIR(runtime_stat.st_mode) &&
                          runtime_stat.st_uid == uid && access(runtime_dir, W_OK | X_OK) == 0;
  char path[512];
  const int n = runtime_ok
      ? std::snprintf(path, sizeof(path), "%s/meshcore-companion-radio.lock", runtime_dir)
      : std::snprintf(path, sizeof(path), "/tmp/meshcore-companion-%lu.lock",
                      static_cast<unsigned long>(uid));
  if (n < 0 || n >= static_cast<int>(sizeof(path))) {
    error = "Companion singleton lock path is too long";
    return false;
  }
  return acquirePath(path, error);
}

bool LinuxProcessLock::acquirePath(const std::string& path, std::string& error) {
  if (fd_ >= 0) { error = "This process already holds its Companion lock"; return false; }
  fd_ = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd_ < 0) {
    error = "Cannot open Companion singleton lock";
    return false;
  }
  struct stat st {};
  if (fstat(fd_, &st) != 0 || st.st_uid != getuid() || !S_ISREG(st.st_mode)) {
    error = "Companion singleton lock has unexpected owner or type";
    close(fd_); fd_ = -1;
    return false;
  }
  if (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
    error = "Another Companion instance already owns the radio lock";
    close(fd_); fd_ = -1;
    return false;
  }
  return true;
}

} // namespace meshcore_linux

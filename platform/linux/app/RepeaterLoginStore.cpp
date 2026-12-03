#include "RepeaterLoginStore.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace meshcore_linux {
namespace {
constexpr std::array<uint8_t, 4> kMagic{{'M', 'C', 'R', '1'}};
constexpr size_t kMaxPassword = 15;
uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = 0xffffffffu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
std::string keyHex(const std::vector<uint8_t>& key) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out;
  out.reserve(key.size() * 2);
  for (uint8_t b : key) { out.push_back(digits[b >> 4]); out.push_back(digits[b & 15]); }
  return out;
}
void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
uint32_t get32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
bool writeAll(int fd, const uint8_t* data, size_t size) {
  size_t at = 0;
  while (at < size) {
    const ssize_t n = ::write(fd, data + at, size - at);
    if (n > 0) at += static_cast<size_t>(n);
    else if (n < 0 && errno == EINTR) continue;
    else return false;
  }
  return true;
}
} // namespace

RepeaterLoginStore::RepeaterLoginStore(std::string directory) : directory_(std::move(directory)) {}

std::string RepeaterLoginStore::pathFor(const std::vector<uint8_t>& local,
                                        const std::vector<uint8_t>& remote) const {
  if (local.size() != 32 || remote.size() != 32 || directory_.empty()) return {};
  return directory_ + "/repeater-login-v1-" + keyHex(local) + "-" + keyHex(remote) + ".bin";
}

bool RepeaterLoginStore::load(const std::vector<uint8_t>& local, const std::vector<uint8_t>& remote,
                              SavedRepeaterLogin& login, bool& found, std::string& error) const {
  found = false;
  login = {};
  const std::string path = pathFor(local, remote);
  if (path.empty()) { error = "verified Companion and repeater keys are required"; return false; }
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    if (errno == ENOENT) return true;
    error = "cannot open saved repeater login";
    return false;
  }
  struct stat st{};
  std::array<uint8_t, 4 + 64 + 2 + kMaxPassword + 4> data{};
  size_t used = 0;
  bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 077) == 0 &&
            st.st_size >= 74 && st.st_size <= static_cast<off_t>(data.size());
  while (ok && used < static_cast<size_t>(st.st_size)) {
    const ssize_t n = ::read(fd, data.data() + used, static_cast<size_t>(st.st_size) - used);
    if (n > 0) used += static_cast<size_t>(n);
    else if (n < 0 && errno == EINTR) continue;
    else ok = false;
  }
  ::close(fd);
  if (!ok || used < 74 || !std::equal(kMagic.begin(), kMagic.end(), data.begin()) ||
      !std::equal(local.begin(), local.end(), data.begin() + 4) ||
      !std::equal(remote.begin(), remote.end(), data.begin() + 36) ||
      get32(data.data() + used - 4) != crc32(data.data(), used - 4)) {
    error = "saved repeater login is invalid or belongs to another key pair";
    return false;
  }
  const uint8_t choice = data[68], length = data[69];
  if (choice > static_cast<uint8_t>(RepeaterPasswordChoice::Custom) || length > kMaxPassword ||
      used != static_cast<size_t>(74 + length) ||
      (choice != static_cast<uint8_t>(RepeaterPasswordChoice::Custom) && length != 0) ||
      (choice == static_cast<uint8_t>(RepeaterPasswordChoice::Custom) && length == 0)) {
    error = "saved repeater login has invalid fields";
    return false;
  }
  login.choice = static_cast<RepeaterPasswordChoice>(choice);
  login.custom_password.assign(reinterpret_cast<const char*>(data.data() + 70), length);
  found = true;
  return true;
}

bool RepeaterLoginStore::save(const std::vector<uint8_t>& local, const std::vector<uint8_t>& remote,
                              const SavedRepeaterLogin& login, std::string& error) const {
  const std::string path = pathFor(local, remote);
  if (path.empty()) { error = "verified Companion and repeater keys are required"; return false; }
  const bool custom = login.choice == RepeaterPasswordChoice::Custom;
  if ((!custom && login.choice != RepeaterPasswordChoice::Empty && login.choice != RepeaterPasswordChoice::Hello) ||
      (custom && (login.custom_password.empty() || login.custom_password.size() > kMaxPassword))) {
    error = "invalid saved repeater login";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(directory_, ec);
  if (ec || ::chmod(directory_.c_str(), 0700) != 0) { error = "cannot secure repeater login storage"; return false; }
  std::vector<uint8_t> bytes(kMagic.begin(), kMagic.end());
  bytes.insert(bytes.end(), local.begin(), local.end());
  bytes.insert(bytes.end(), remote.begin(), remote.end());
  bytes.push_back(static_cast<uint8_t>(login.choice));
  bytes.push_back(static_cast<uint8_t>(custom ? login.custom_password.size() : 0));
  if (custom) bytes.insert(bytes.end(), login.custom_password.begin(), login.custom_password.end());
  put32(bytes, crc32(bytes.data(), bytes.size()));
  const std::string temp = path + ".tmp-" + std::to_string(static_cast<unsigned long>(::getpid()));
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) { error = "cannot create saved repeater login"; return false; }
  const bool ok = ::fchmod(fd, 0600) == 0 && writeAll(fd, bytes.data(), bytes.size()) && ::fsync(fd) == 0;
  const int saved_errno = errno;
  ::close(fd);
  if (!ok || ::rename(temp.c_str(), path.c_str()) != 0) {
    ::unlink(temp.c_str()); errno = saved_errno; error = "cannot persist saved repeater login"; return false;
  }
  return true;
}

bool RepeaterLoginStore::erase(const std::vector<uint8_t>& local, const std::vector<uint8_t>& remote,
                               std::string& error) const {
  const std::string path = pathFor(local, remote);
  if (path.empty()) { error = "verified Companion and repeater keys are required"; return false; }
  if (::unlink(path.c_str()) == 0 || errno == ENOENT) return true;
  error = "cannot forget saved repeater login";
  return false;
}

} // namespace meshcore_linux

#include "DirectMessageHistoryStore.h"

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
constexpr std::array<uint8_t, 4> kMagic{{'M', 'C', 'D', '1'}};
constexpr size_t kMaxMessages = 100;
constexpr size_t kMaxText = 498;
constexpr size_t kMaxFile = 80 * 1024;
void put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(v); b.push_back(v >> 8); }
void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (i * 8)));
}
uint16_t get16(const uint8_t* p) { return p[0] | (uint16_t(p[1]) << 8); }
uint32_t get32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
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
  std::string result; result.reserve(key.size() * 2);
  for (uint8_t b : key) { result.push_back(digits[b >> 4]); result.push_back(digits[b & 15]); }
  return result;
}
bool readAll(int fd, std::vector<uint8_t>& data) {
  std::array<uint8_t, 4096> chunk{};
  for (;;) {
    const ssize_t n = ::read(fd, chunk.data(), chunk.size());
    if (n > 0) {
      if (data.size() + static_cast<size_t>(n) > kMaxFile) return false;
      data.insert(data.end(), chunk.begin(), chunk.begin() + n);
    } else if (n == 0) return true;
    else if (errno != EINTR) return false;
  }
}
bool writeAll(int fd, const uint8_t* data, size_t size) {
  size_t written = 0;
  while (written < size) {
    const ssize_t n = ::write(fd, data + written, size - written);
    if (n > 0) written += static_cast<size_t>(n);
    else if (n < 0 && errno == EINTR) continue;
    else return false;
  }
  return true;
}
} // namespace

DirectMessageHistoryStore::DirectMessageHistoryStore(std::string directory)
    : directory_(std::move(directory)) {}

std::string DirectMessageHistoryStore::pathFor(const std::vector<uint8_t>& local,
                                                const std::vector<uint8_t>& remote) const {
  if (local.size() != 32 || remote.size() != 32) return {};
  return directory_ + "/direct-history-v1-" + keyHex(local) + "-" + keyHex(remote) + ".bin";
}

bool DirectMessageHistoryStore::load(const std::vector<uint8_t>& local,
                                     const std::vector<uint8_t>& remote,
                                     std::vector<StoredDirectMessage>& messages,
                                     uint32_t& unread,
                                     std::string& error) const {
  messages.clear();
  unread = 0;
  const std::string path = pathFor(local, remote);
  if (path.empty()) { error = "full Companion and contact public keys are required"; return false; }
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    if (errno == ENOENT) return true;
    error = "cannot open direct history: " + std::string(std::strerror(errno)); return false;
  }
  struct stat st{};
  std::vector<uint8_t> bytes;
  const bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 78 &&
                  static_cast<uint64_t>(st.st_size) <= kMaxFile && readAll(fd, bytes);
  ::close(fd);
  if (!ok || bytes.size() < 78 || !std::equal(kMagic.begin(), kMagic.end(), bytes.begin()) ||
      !std::equal(local.begin(), local.end(), bytes.begin() + 4) ||
      !std::equal(remote.begin(), remote.end(), bytes.begin() + 36) ||
      get32(bytes.data() + bytes.size() - 4) != crc32(bytes.data(), bytes.size() - 4)) {
    error = "direct history is invalid or belongs to a different key pair"; return false;
  }
  size_t i = 68;
  const uint16_t count = get16(bytes.data() + i); i += 2;
  unread = get32(bytes.data() + i); i += 4;
  if (count > kMaxMessages) { error = "direct history message count exceeds limit"; return false; }
  std::vector<StoredDirectMessage> decoded;
  for (uint16_t n = 0; n < count; ++n) {
    if (i + 13 > bytes.size() - 4) { error = "truncated direct history"; return false; }
    StoredDirectMessage m;
    m.sender_timestamp = get32(bytes.data() + i); i += 4;
    m.received_timestamp = get32(bytes.data() + i); i += 4;
    const uint8_t flags = bytes[i++]; m.outgoing = (flags & 1) != 0;
    m.path_len = bytes[i++];
    const uint8_t state_size = bytes[i++];
    const uint16_t text_size = get16(bytes.data() + i); i += 2;
    if (flags > 1 || state_size > 32 || text_size > kMaxText || i + state_size + text_size > bytes.size() - 4) {
      error = "invalid direct history message"; return false;
    }
    m.state.assign(reinterpret_cast<const char*>(bytes.data() + i), state_size); i += state_size;
    m.text.assign(reinterpret_cast<const char*>(bytes.data() + i), text_size); i += text_size;
    decoded.push_back(std::move(m));
  }
  if (i != bytes.size() - 4) { error = "trailing bytes in direct history"; return false; }
  messages = std::move(decoded);
  return true;
}

bool DirectMessageHistoryStore::save(const std::vector<uint8_t>& local,
                                     const std::vector<uint8_t>& remote,
                                     const std::vector<StoredDirectMessage>& messages,
                                     uint32_t unread,
                                     std::string& error) const {
  const std::string path = pathFor(local, remote);
  if (path.empty()) { error = "full Companion and contact public keys are required"; return false; }
  std::vector<uint8_t> bytes(kMagic.begin(), kMagic.end());
  bytes.insert(bytes.end(), local.begin(), local.end());
  bytes.insert(bytes.end(), remote.begin(), remote.end());
  const size_t count = std::min(messages.size(), kMaxMessages);
  put16(bytes, static_cast<uint16_t>(count));
  put32(bytes, unread);
  for (size_t j = messages.size() - count; j < messages.size(); ++j) {
    const auto& m = messages[j];
    if (m.text.size() > kMaxText || m.state.size() > 32) { error = "direct message exceeds storage limits"; return false; }
    put32(bytes, m.sender_timestamp); put32(bytes, m.received_timestamp);
    bytes.push_back(m.outgoing ? 1 : 0); bytes.push_back(m.path_len);
    bytes.push_back(static_cast<uint8_t>(m.state.size())); put16(bytes, static_cast<uint16_t>(m.text.size()));
    bytes.insert(bytes.end(), m.state.begin(), m.state.end());
    bytes.insert(bytes.end(), m.text.begin(), m.text.end());
  }
  put32(bytes, crc32(bytes.data(), bytes.size()));
  if (bytes.size() > kMaxFile) { error = "direct history exceeds storage limits"; return false; }
  std::error_code ec;
  std::filesystem::create_directories(directory_, ec);
  if (ec) { error = "cannot create direct history directory: " + ec.message(); return false; }
  ::chmod(directory_.c_str(), 0700);
  const std::string temp = path + ".tmp." + std::to_string(::getpid());
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) { error = "cannot create direct history snapshot: " + std::string(std::strerror(errno)); return false; }
  const bool ok = writeAll(fd, bytes.data(), bytes.size()) && ::fsync(fd) == 0;
  const int saved_errno = errno; ::close(fd);
  if (!ok || ::rename(temp.c_str(), path.c_str()) != 0) {
    ::unlink(temp.c_str()); error = "cannot atomically save direct history: " + std::string(std::strerror(saved_errno)); return false;
  }
  const int dirfd = ::open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dirfd >= 0) { ::fsync(dirfd); ::close(dirfd); }
  return true;
}

} // namespace meshcore_linux

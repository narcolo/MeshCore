#include "ChannelHistoryStore.h"
#include "SHA256.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>

namespace meshcore_linux {
namespace {
constexpr std::array<uint8_t, 4> kMagic{{'M', 'C', 'H', '2'}};
constexpr size_t kMaxMessages = 100;
constexpr size_t kMaxDraft = 180;
constexpr size_t kMaxMessageText = 505;
constexpr size_t kMaxFileSize = 80 * 1024;

void put8(std::vector<uint8_t>& out, uint8_t value) { out.push_back(value); }
void put16(std::vector<uint8_t>& out, uint16_t value) {
  out.push_back(static_cast<uint8_t>(value)); out.push_back(static_cast<uint8_t>(value >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8)); }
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
  std::string result;
  result.reserve(key.size() * 2);
  for (uint8_t byte : key) { result.push_back(digits[byte >> 4]); result.push_back(digits[byte & 15]); }
  return result;
}
bool writeAll(int fd, const uint8_t* data, size_t size) {
  size_t done = 0;
  while (done < size) {
    const ssize_t n = ::write(fd, data + done, size - done);
    if (n > 0) done += static_cast<size_t>(n);
    else if (n < 0 && errno == EINTR) continue;
    else return false;
  }
  return true;
}
bool readAll(int fd, std::vector<uint8_t>& data) {
  std::array<uint8_t, 4096> buffer{};
  for (;;) {
    const ssize_t n = ::read(fd, buffer.data(), buffer.size());
    if (n > 0) {
      if (data.size() + static_cast<size_t>(n) > kMaxFileSize) return false;
      data.insert(data.end(), buffer.begin(), buffer.begin() + n);
    } else if (n == 0) return true;
    else if (errno != EINTR) return false;
  }
}
} // namespace

std::vector<uint8_t> channelSecretFingerprint(const uint8_t* data, size_t length) {
  SHA256 hash;
  std::array<uint8_t, SHA256::HASH_SIZE> digest{};
  hash.update(data, length);
  hash.finalize(digest.data(), digest.size());
  return {digest.begin(), digest.end()};
}

ChannelHistoryStore::ChannelHistoryStore(std::string directory)
    : directory_(std::move(directory)) {}

std::string ChannelHistoryStore::pathFor(const std::vector<uint8_t>& key, uint8_t channel_index,
                                         const std::string& channel_name,
                                         const std::vector<uint8_t>& secret_fingerprint) const {
  if (key.size() != 32 || secret_fingerprint.size() != 32) return {};
  return directory_ + "/channel-history-v2-" + keyHex(key) + "-" +
      std::to_string(channel_index) + "-" + keyHex(std::vector<uint8_t>(channel_name.begin(), channel_name.end())) +
      "-" + keyHex(secret_fingerprint) + ".bin";
}

std::string ChannelHistoryStore::defaultDirectory() {
  const char* state = std::getenv("XDG_STATE_HOME");
  if (state && state[0] == '/') return std::string(state) + "/meshcore-cardputer";
  const char* home = std::getenv("HOME");
  if (home && home[0] == '/') return std::string(home) + "/.local/state/meshcore-cardputer";
  return "/tmp/meshcore-cardputer-state-" + std::to_string(static_cast<unsigned long>(::getuid()));
}

bool ChannelHistoryStore::load(const std::vector<uint8_t>& companion_public_key,
                               uint8_t channel_index, const std::string& channel_name,
                               const std::vector<uint8_t>& secret_fingerprint,
                               ChannelHistory& history, bool& matched,
                               std::string& error) const {
  matched = false;
  history = {};
  const std::string path = pathFor(companion_public_key, channel_index, channel_name, secret_fingerprint);
  if (path.empty()) { error = "Companion public key is not verified"; return false; }
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    if (errno == ENOENT) return true;
    error = "cannot open history: " + std::string(std::strerror(errno));
    return false;
  }
  struct stat st{};
  std::vector<uint8_t> bytes;
  const bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 82 &&
                  static_cast<uint64_t>(st.st_size) <= kMaxFileSize && readAll(fd, bytes);
  const int saved_errno = errno;
  ::close(fd);
  if (!ok) { error = "history file is unreadable or exceeds limits"; errno = saved_errno; return false; }
  if (bytes.size() < 82 || !std::equal(kMagic.begin(), kMagic.end(), bytes.begin()) ||
      get32(bytes.data() + bytes.size() - 4) != crc32(bytes.data(), bytes.size() - 4)) {
    error = "history file has an invalid header or checksum";
    return false;
  }
  size_t i = 4;
  const std::vector<uint8_t> stored_key(bytes.begin() + i, bytes.begin() + i + 32); i += 32;
  const uint8_t stored_index = bytes[i++];
  const uint8_t name_len = bytes[i++];
  const std::vector<uint8_t> stored_secret_fingerprint(bytes.begin() + i, bytes.begin() + i + 32); i += 32;
  const uint32_t unread = get32(bytes.data() + i); i += 4;
  const uint16_t draft_len = get16(bytes.data() + i); i += 2;
  const uint16_t count = get16(bytes.data() + i); i += 2;
  if (name_len > 32 || draft_len > kMaxDraft || count > kMaxMessages || i + name_len + draft_len > bytes.size() - 4) {
    error = "history file contains invalid lengths";
    return false;
  }
  const std::string stored_name(reinterpret_cast<const char*>(bytes.data() + i), name_len); i += name_len;
  const std::string draft(reinterpret_cast<const char*>(bytes.data() + i), draft_len); i += draft_len;
  ChannelHistory decoded;
  decoded.unread = unread;
  decoded.draft = draft;
  for (uint16_t n = 0; n < count; ++n) {
    if (i + 7 > bytes.size() - 4) { error = "history record is truncated"; return false; }
    StoredUiMessage message;
    message.timestamp = get32(bytes.data() + i); i += 4;
    const uint8_t direction = bytes[i++];
    const uint8_t state_len = bytes[i++];
    const uint16_t text_len = get16(bytes.data() + i); i += 2;
    if (direction > 1 || state_len > 32 || text_len > kMaxMessageText || i + state_len + text_len > bytes.size() - 4) {
      error = "history record contains invalid lengths";
      return false;
    }
    message.outgoing = direction != 0;
    message.state.assign(reinterpret_cast<const char*>(bytes.data() + i), state_len); i += state_len;
    message.text.assign(reinterpret_cast<const char*>(bytes.data() + i), text_len); i += text_len;
    decoded.messages.push_back(std::move(message));
  }
  if (i != bytes.size() - 4) { error = "history file has trailing data"; return false; }
  if (stored_key != companion_public_key || stored_index != channel_index ||
      stored_name != channel_name || stored_secret_fingerprint != secret_fingerprint) return true;
  history = std::move(decoded);
  matched = true;
  return true;
}

bool ChannelHistoryStore::save(const std::vector<uint8_t>& companion_public_key,
                               uint8_t channel_index, const std::string& channel_name,
                               const std::vector<uint8_t>& secret_fingerprint,
                               const ChannelHistory& history,
                               std::string& error) const {
  if (companion_public_key.size() != 32) { error = "Companion public key is not verified"; return false; }
  if (secret_fingerprint.size() != 32) { error = "channel secret fingerprint is invalid"; return false; }
  if (channel_name.size() > 32 || history.draft.size() > kMaxDraft || history.messages.size() > kMaxMessages) {
    error = "history exceeds storage limits";
    return false;
  }
  std::vector<uint8_t> bytes(kMagic.begin(), kMagic.end());
  bytes.insert(bytes.end(), companion_public_key.begin(), companion_public_key.end());
  put8(bytes, channel_index);
  put8(bytes, static_cast<uint8_t>(channel_name.size()));
  bytes.insert(bytes.end(), secret_fingerprint.begin(), secret_fingerprint.end());
  put32(bytes, history.unread);
  put16(bytes, static_cast<uint16_t>(history.draft.size()));
  put16(bytes, static_cast<uint16_t>(history.messages.size()));
  bytes.insert(bytes.end(), channel_name.begin(), channel_name.end());
  bytes.insert(bytes.end(), history.draft.begin(), history.draft.end());
  for (const auto& message : history.messages) {
    if (message.state.size() > 32 || message.text.size() > kMaxMessageText) {
      error = "message exceeds history limits";
      return false;
    }
    put32(bytes, message.timestamp);
    put8(bytes, message.outgoing ? 1 : 0);
    put8(bytes, static_cast<uint8_t>(message.state.size()));
    put16(bytes, static_cast<uint16_t>(message.text.size()));
    bytes.insert(bytes.end(), message.state.begin(), message.state.end());
    bytes.insert(bytes.end(), message.text.begin(), message.text.end());
  }
  put32(bytes, crc32(bytes.data(), bytes.size()));
  if (bytes.size() > kMaxFileSize) { error = "history file exceeds size limit"; return false; }

  const std::string path = pathFor(companion_public_key, channel_index, channel_name, secret_fingerprint);
  const std::filesystem::path target(path);
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  if (ec || ::chmod(target.parent_path().c_str(), 0700) != 0) {
    error = "cannot create private history directory: " + std::string(ec ? ec.message() : std::strerror(errno));
    return false;
  }
  std::string temporary = path + ".tmp.XXXXXX";
  std::vector<char> temporary_buffer(temporary.begin(), temporary.end());
  temporary_buffer.push_back('\0');
  const int fd = ::mkstemp(temporary_buffer.data());
  if (fd < 0) { error = "cannot create history file: " + std::string(std::strerror(errno)); return false; }
  temporary.assign(temporary_buffer.data());
  ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  ::fchmod(fd, 0600);
  bool written = writeAll(fd, bytes.data(), bytes.size()) && ::fsync(fd) == 0;
  const int write_errno = errno;
  ::close(fd);
  if (!written || ::rename(temporary.c_str(), path.c_str()) != 0) {
    const int rename_errno = errno;
    ::unlink(temporary.c_str());
    error = "cannot commit history file: " + std::string(std::strerror(written ? rename_errno : write_errno));
    return false;
  }
  const int dirfd = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dirfd < 0) { error = "cannot open history directory for sync"; return false; }
  const bool directory_synced = ::fsync(dirfd) == 0;
  ::close(dirfd);
  if (!directory_synced) { error = "cannot sync history directory"; return false; }
  return true;
}

} // namespace meshcore_linux

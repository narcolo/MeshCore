#include "../platform/linux/app/ChannelHistoryStore.h"
#include "../platform/linux/app/DirectMessageHistoryStore.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace meshcore_linux;

static void put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(v); b.push_back(v >> 8); }
static void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
static uint32_t testCrc(const std::vector<uint8_t>& b) {
  uint32_t crc = 0xffffffffu;
  for (uint8_t byte : b) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
static std::string hexKey(const std::vector<uint8_t>& key) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out;
  for (uint8_t b : key) { out += digits[b >> 4]; out += digits[b & 15]; }
  return out;
}

static int waitChild(pid_t pid) {
  int status = 0;
  assert(pid > 0 && waitpid(pid, &status, 0) == pid);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

int main() {
  char pattern[] = "/tmp/meshcore-history-process-XXXXXX";
  char* directory = ::mkdtemp(pattern);
  assert(directory);
  const std::string path(directory);
  {
    std::filesystem::create_directories(path);
    std::ofstream legacy(path + "/channel-history-v1.bin", std::ios::binary);
    legacy << "legacy snapshot without identity";
  }
  const std::vector<uint8_t> secret(16, 0x72);
  const std::vector<uint8_t> secret_fingerprint = channelSecretFingerprint(secret.data(), secret.size());
  const std::vector<uint8_t> public_key(32, 0x34);

  pid_t writer = ::fork();
  if (writer == 0) {
    ChannelHistoryStore store(path);
    ChannelHistory history;
    history.unread = 3;
    history.draft = "survives process exit";
    history.messages = {{101, false, "", "same"}, {102, false, "", "same"},
                        {103, true, "Accepted", "outgoing"}};
    std::string error;
    _exit(store.save(public_key, 0, "Test", secret_fingerprint, history, error) ? 0 : 1);
  }
  assert(waitChild(writer) == 0);

  pid_t reader = ::fork();
  if (reader == 0) {
    ChannelHistoryStore store(path);
    ChannelHistory history;
    bool matched = false;
    std::string error;
    if (!store.load(public_key, 0, "Test", secret_fingerprint, history, matched, error) || !matched ||
        history.unread != 3 || history.draft != "survives process exit" || history.messages.size() != 3 ||
        history.messages[0].text != "same" || history.messages[1].text != "same" ||
        history.messages[0].timestamp == history.messages[1].timestamp ||
        history.messages[2].state != "Accepted") _exit(2);
    _exit(0);
  }
  assert(waitChild(reader) == 0);

  // Same visible three-byte key prefix must not share messages, unread count,
  // or draft; slot reconfiguration must also preserve independent snapshots.
  std::vector<uint8_t> key_a(32, 0xa1), key_b(32, 0xb2);
  key_a[0] = key_b[0] = 0x31; key_a[1] = key_b[1] = 0x28; key_a[2] = key_b[2] = 0xa9;
  key_a[31] = 0x11; key_b[31] = 0x22;
  ChannelHistoryStore store(path);
  ChannelHistory state_a{4, "draft A", {{401, false, "", "message A"}}};
  ChannelHistory state_b{9, "draft B", {{901, false, "", "message B"}}};
  std::string error;
  assert(store.save(key_a, 0, "Test", secret_fingerprint, state_a, error));
  ChannelHistory loaded; bool matched = true;
  assert(store.load(key_b, 0, "Test", secret_fingerprint, loaded, matched, error));
  assert(!matched && loaded.messages.empty() && loaded.unread == 0 && loaded.draft.empty());
  assert(store.save(key_b, 0, "Test", secret_fingerprint, state_b, error));
  assert(store.load(key_a, 0, "Test", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.unread == 4 && loaded.draft == "draft A" && loaded.messages[0].text == "message A");
  assert(store.load(key_b, 0, "Test", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.unread == 9 && loaded.draft == "draft B" && loaded.messages[0].text == "message B");

  // Read a real pre-upgrade MCH2 snapshot (fixed uint16 count/length format).
  const std::string legacy_name = "Legacy";
  const auto legacy_fp = secret_fingerprint;
  const std::string legacy_path = path + "/channel-history-v2-" + hexKey(public_key) + "-6-" +
      hexKey(std::vector<uint8_t>(legacy_name.begin(), legacy_name.end())) + "-" + hexKey(legacy_fp) + ".bin";
  std::vector<uint8_t> legacy_bytes{'M', 'C', 'H', '2'};
  legacy_bytes.insert(legacy_bytes.end(), public_key.begin(), public_key.end());
  legacy_bytes.push_back(6); legacy_bytes.push_back(static_cast<uint8_t>(legacy_name.size()));
  legacy_bytes.insert(legacy_bytes.end(), legacy_fp.begin(), legacy_fp.end());
  put32(legacy_bytes, 17); put16(legacy_bytes, 9); put16(legacy_bytes, 1);
  legacy_bytes.insert(legacy_bytes.end(), legacy_name.begin(), legacy_name.end());
  legacy_bytes.insert(legacy_bytes.end(), "old draft", "old draft" + 9);
  put32(legacy_bytes, 77); legacy_bytes.push_back(1); legacy_bytes.push_back(8);
  put16(legacy_bytes, 6); legacy_bytes.insert(legacy_bytes.end(), "Accepted", "Accepted" + 8);
  legacy_bytes.insert(legacy_bytes.end(), "legacy", "legacy" + 6);
  put32(legacy_bytes, testCrc(legacy_bytes));
  { std::ofstream f(legacy_path, std::ios::binary); f.write(reinterpret_cast<const char*>(legacy_bytes.data()), legacy_bytes.size()); }
  assert(store.load(public_key, 6, legacy_name, legacy_fp, loaded, matched, error) && matched);
  assert(loaded.unread == 17 && loaded.draft == "old draft" && loaded.messages.size() == 1 &&
         loaded.messages[0].state == "Accepted" && loaded.messages[0].text == "legacy");

  // Read the previous MCD1 direct-message snapshot without rewriting it.
  const std::vector<uint8_t> legacy_remote(32, 0x45);
  const std::string legacy_dm_path = path + "/direct-history-v1-" + hexKey(public_key) + "-" +
      hexKey(legacy_remote) + ".bin";
  std::vector<uint8_t> legacy_dm{'M', 'C', 'D', '1'};
  legacy_dm.insert(legacy_dm.end(), public_key.begin(), public_key.end());
  legacy_dm.insert(legacy_dm.end(), legacy_remote.begin(), legacy_remote.end());
  put16(legacy_dm, 1); put32(legacy_dm, 23);
  put32(legacy_dm, 88); put32(legacy_dm, 99); legacy_dm.push_back(0); legacy_dm.push_back(2);
  legacy_dm.push_back(0); put16(legacy_dm, 5);
  legacy_dm.insert(legacy_dm.end(), "hello", "hello" + 5);
  put32(legacy_dm, testCrc(legacy_dm));
  { std::ofstream f(legacy_dm_path, std::ios::binary); f.write(reinterpret_cast<const char*>(legacy_dm.data()), legacy_dm.size()); }
  DirectMessageHistoryStore old_dm_store(path);
  std::vector<StoredDirectMessage> old_dm_messages;
  uint64_t old_dm_unread = 0;
  assert(old_dm_store.load(public_key, legacy_remote, old_dm_messages, old_dm_unread, error));
  assert(old_dm_unread == 23 && old_dm_messages.size() == 1 &&
         old_dm_messages[0].text == "hello" && old_dm_messages[0].received_timestamp == 99);
  std::vector<uint8_t> changed_secret(16, 0x73);
  const auto changed_fingerprint = channelSecretFingerprint(changed_secret.data(), changed_secret.size());
  assert(store.load(key_a, 0, "Test", changed_fingerprint, loaded, matched, error));
  assert(!matched && loaded.messages.empty() && loaded.unread == 0 && loaded.draft.empty());
  ChannelHistory changed_config{2, "new draft", {{201, false, "", "new config"}}};
  assert(store.save(key_a, 0, "Test", changed_fingerprint, changed_config, error));
  assert(store.load(key_a, 0, "Test", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.draft == "draft A" && loaded.messages[0].text == "message A");

  // The new format has no total-record count or 80 KiB file ceiling.
  ChannelHistory large;
  large.unread = 12345678901ULL;
  large.draft = std::string(1200, 'd');
  for (uint32_t i = 0; i < 240; ++i)
    large.messages.push_back({i + 1, (i % 2) != 0, "Accepted", std::string(480, char('a' + i % 20))});
  assert(store.save(public_key, 4, "Large", secret_fingerprint, large, error));
  assert(store.load(public_key, 4, "Large", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.messages.size() == 240 && loaded.messages.front().timestamp == 1 &&
         loaded.messages.back().timestamp == 240 && loaded.draft.size() == 1200 &&
         loaded.unread == 12345678901ULL);
  ChannelHistoryIndex empty_channel_index; bool empty_channel_match = false;
  assert(store.openPaged(public_key, 7, "Draft only", secret_fingerprint,
                        empty_channel_index, empty_channel_match, error) && empty_channel_match);
  assert(store.setDraft(empty_channel_index, "draft without messages", error));
  ChannelHistoryIndex empty_channel_reopened;
  assert(store.openPaged(public_key, 7, "Draft only", secret_fingerprint,
                         empty_channel_reopened, empty_channel_match, error));
  assert(empty_channel_reopened.draft == "draft without messages");

  ChannelHistoryIndex channel_index; bool paged_match = false;
  assert(store.openPaged(public_key, 4, "Large", secret_fingerprint, channel_index, paged_match, error) && paged_match);
  assert(channel_index.record_offsets.size() == 240);
  std::vector<StoredUiMessage> channel_page;
  assert(store.loadPage(channel_index, 224, 16, channel_page, error));
  assert(channel_page.size() == 16 && channel_page.front().timestamp == 225 && channel_page.back().timestamp == 240);
  assert(store.loadPage(channel_index, 0, 8, channel_page, error));
  assert(channel_page.size() == 8 && channel_page.front().timestamp == 1 && channel_page.back().timestamp == 8);
  struct stat before_append{}; assert(::stat(channel_index.path.c_str(), &before_append) == 0);
  size_t appended_index = 0;
  assert(store.append(channel_index, {241, true, "Accepted", "appended"}, appended_index, error));
  assert(appended_index == 240);
  struct stat after_append{}; assert(::stat(channel_index.path.c_str(), &after_append) == 0);
  assert(after_append.st_size > before_append.st_size && after_append.st_size - before_append.st_size < 128);
  const auto main_size_before_state = after_append.st_size;
  assert(store.updateState(channel_index, appended_index, "Delivered", error));
  struct stat after_state{}; assert(::stat(channel_index.path.c_str(), &after_state) == 0);
  assert(after_state.st_size == main_size_before_state);
  ChannelHistoryIndex reopened_index; bool reopened_match = false;
  assert(store.openPaged(public_key, 4, "Large", secret_fingerprint, reopened_index, reopened_match, error) && reopened_match);
  assert(store.loadPage(reopened_index, 240, 1, channel_page, error));
  assert(channel_page.size() == 1 && channel_page[0].state == "Delivered" && channel_page[0].text == "appended");
  assert(store.setDraft(reopened_index, "draft survives restart", error));
  ChannelHistoryIndex draft_reopened; assert(store.openPaged(public_key, 4, "Large", secret_fingerprint, draft_reopened, reopened_match, error));
  assert(draft_reopened.draft == "draft survives restart");

  // A failed append leaves the prior valid end and all records intact.
  pid_t failed_append = ::fork();
  if (failed_append == 0) {
    std::signal(SIGXFSZ, SIG_IGN);
    const rlimit limit{128, 128};
    if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) _exit(3);
    size_t ignored = 0;
    std::string write_error;
    _exit(store.append(channel_index, {242, true, "Accepted", "must not appear"}, ignored, write_error) ? 4 : 0);
  }
  assert(waitChild(failed_append) == 0);
  ChannelHistoryIndex after_failed_append;
  assert(store.openPaged(public_key, 4, "Large", secret_fingerprint, after_failed_append, reopened_match, error) && reopened_match);
  assert(after_failed_append.record_offsets.size() == 241);
  assert(store.loadPage(after_failed_append, 240, 1, channel_page, error));
  assert(channel_page.size() == 1 && channel_page.front().text == "appended");

  // Force a real filesystem write failure in a child process. The previous
  // committed snapshot must survive the failed temporary-file write.
  pid_t failed_writer = ::fork();
  if (failed_writer == 0) {
    std::signal(SIGXFSZ, SIG_IGN);
    const rlimit limit{128, 128};
    if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) _exit(3);
    std::string write_error;
    _exit(store.save(public_key, 4, "Large", secret_fingerprint, large, write_error) ? 4 : 0);
  }
  assert(waitChild(failed_writer) == 0);
  assert(store.load(public_key, 4, "Large", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.messages.size() == 241 && loaded.messages.back().timestamp == 241 &&
         loaded.messages.back().text == "appended");

  // Backup recovery performs a multiset merge: overlap is not duplicated,
  // exact repeated messages remain distinct, and newer current state wins.
  ChannelHistory current{8, "new draft", {{501, true, "Accepted", "kept"},
                                            {502, false, "", "same"}}};
  assert(store.save(public_key, 5, "Merge", secret_fingerprint, current, error));
  ChannelHistoryIndex merge_index; bool merge_matched = false;
  assert(store.openPaged(public_key, 5, "Merge", secret_fingerprint, merge_index, merge_matched, error));
  assert(store.updateState(merge_index, 0, "Delivered", error));
  ChannelHistory backup{10, "old draft", {{501, true, "Accepted", "kept"},
                                            {502, false, "", "same"},
                                            {502, false, "", "same"},
                                            {499, false, "", "recovered"}}};
  assert(store.mergeBackup(public_key, 5, "Merge", secret_fingerprint, backup, error));
  assert(store.mergeBackup(public_key, 5, "Merge", secret_fingerprint, backup, error));
  assert(store.load(public_key, 5, "Merge", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.messages.size() == 4 && loaded.messages[0].text == "recovered" &&
         loaded.messages[1].state == "Delivered" &&
         loaded.messages[2].text == "same" && loaded.messages[3].text == "same" &&
         loaded.unread == 8 && loaded.draft == "new draft");

  DirectMessageHistoryStore dm_store(path);
  const std::vector<uint8_t> remote(32, 0x56);
  std::vector<StoredDirectMessage> many_dms;
  for (uint32_t i = 0; i < 220; ++i)
    many_dms.push_back({i + 10, i + 20, (i % 2) != 0, static_cast<uint8_t>(i % 8),
                        "Delivered", std::string(498, char('A' + i % 20))});
  assert(dm_store.save(public_key, remote, many_dms, 9876543210ULL, error));
  DirectMessageHistoryIndex dm_empty_index;
  assert(dm_store.openPaged(public_key, std::vector<uint8_t>(32, 0x57), dm_empty_index, error, false));
  assert(dm_store.setDraft(dm_empty_index, "direct draft without messages", error));
  DirectMessageHistoryIndex dm_empty_reopened;
  assert(dm_store.openPaged(public_key, std::vector<uint8_t>(32, 0x57), dm_empty_reopened, error, false));
  assert(dm_empty_reopened.draft == "direct draft without messages");

  DirectMessageHistoryIndex dm_index;
  assert(dm_store.openPaged(public_key, remote, dm_index, error));
  assert(dm_index.record_offsets.size() == 220);
  std::vector<StoredDirectMessage> dm_page;
  assert(dm_store.loadPage(dm_index, 204, 16, dm_page, error));
  assert(dm_page.size() == 16 && dm_page.front().sender_timestamp == 214 && dm_page.back().sender_timestamp == 229);
  struct stat dm_before{}; assert(::stat(dm_index.path.c_str(), &dm_before) == 0);
  size_t dm_append_index = 0;
  assert(dm_store.append(dm_index, {230, 231, true, 0xff, "Accepted", "appended DM"}, dm_append_index, error));
  assert(dm_append_index == 220);
  struct stat dm_after{}; assert(::stat(dm_index.path.c_str(), &dm_after) == 0);
  assert(dm_after.st_size > dm_before.st_size && dm_after.st_size - dm_before.st_size < 128);
  assert(dm_store.updateState(dm_index, dm_append_index, "Delivered", error));
  struct stat dm_after_state{}; assert(::stat(dm_index.path.c_str(), &dm_after_state) == 0 && dm_after_state.st_size == dm_after.st_size);
  DirectMessageHistoryIndex dm_reopened; assert(dm_store.openPaged(public_key, remote, dm_reopened, error));
  assert(dm_store.loadPage(dm_reopened, 220, 1, dm_page, error));
  assert(dm_page.size() == 1 && dm_page[0].state == "Delivered" && dm_page[0].text == "appended DM");
  assert(dm_store.setDraft(dm_reopened, "DM draft survives restart", error));
  DirectMessageHistoryIndex dm_draft_reopened; assert(dm_store.openPaged(public_key, remote, dm_draft_reopened, error));
  assert(dm_draft_reopened.draft == "DM draft survives restart");
  std::vector<StoredDirectMessage> loaded_dms;
  uint64_t dm_unread = 0;
  assert(dm_store.load(public_key, remote, loaded_dms, dm_unread, error));
  assert(loaded_dms.size() == 221 && loaded_dms.front().sender_timestamp == 10 &&
         loaded_dms.back().sender_timestamp == 230 && loaded_dms.front().text.size() == 498 &&
         dm_unread == 9876543210ULL);
  auto newer_dms = loaded_dms;
  newer_dms[0].state = "Delivered";
  assert(dm_store.save(public_key, remote, newer_dms, dm_unread, error));
  DirectMessageHistoryIndex merge_dm_index;
  assert(dm_store.openPaged(public_key, remote, merge_dm_index, error));
  assert(dm_store.updateState(merge_dm_index, 0, "Delivered", error));
  auto backup_dms = loaded_dms;
  backup_dms[0].state = "Accepted";
  backup_dms.push_back({1, 2, false, 1, "", "recovered"});
  assert(dm_store.mergeBackup(public_key, remote, backup_dms, 9876543211ULL, error));
  assert(dm_store.mergeBackup(public_key, remote, backup_dms, 9876543211ULL, error));
  assert(dm_store.load(public_key, remote, loaded_dms, dm_unread, error));
  assert(loaded_dms.size() == 222 && loaded_dms[0].text == "recovered" &&
         loaded_dms[1].state == "Delivered" && dm_unread == 9876543210ULL);
  std::ifstream preserved_legacy(path + "/channel-history-v1.bin", std::ios::binary);
  const std::string legacy((std::istreambuf_iterator<char>(preserved_legacy)), std::istreambuf_iterator<char>());
  assert(legacy == "legacy snapshot without identity");
  std::filesystem::remove_all(path);
  return 0;
}

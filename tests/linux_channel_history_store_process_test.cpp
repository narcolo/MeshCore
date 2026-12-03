#include "../platform/linux/app/ChannelHistoryStore.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace meshcore_linux;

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
  std::vector<uint8_t> changed_secret(16, 0x73);
  const auto changed_fingerprint = channelSecretFingerprint(changed_secret.data(), changed_secret.size());
  assert(store.load(key_a, 0, "Test", changed_fingerprint, loaded, matched, error));
  assert(!matched && loaded.messages.empty() && loaded.unread == 0 && loaded.draft.empty());
  ChannelHistory changed_config{2, "new draft", {{201, false, "", "new config"}}};
  assert(store.save(key_a, 0, "Test", changed_fingerprint, changed_config, error));
  assert(store.load(key_a, 0, "Test", secret_fingerprint, loaded, matched, error) && matched);
  assert(loaded.draft == "draft A" && loaded.messages[0].text == "message A");
  std::ifstream preserved_legacy(path + "/channel-history-v1.bin", std::ios::binary);
  const std::string legacy((std::istreambuf_iterator<char>(preserved_legacy)), std::istreambuf_iterator<char>());
  assert(legacy == "legacy snapshot without identity");
  std::filesystem::remove_all(path);
  return 0;
}

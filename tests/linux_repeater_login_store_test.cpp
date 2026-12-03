#include "../platform/linux/app/RepeaterLoginStore.h"

#include <cassert>
#include <filesystem>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace meshcore_linux;

int main() {
  const std::string dir = "/tmp/meshcore-repeater-login-store-test-" + std::to_string(::getpid());
  std::filesystem::remove_all(dir);
  RepeaterLoginStore store(dir);
  std::vector<uint8_t> local(32, 0x31), repeater_a(32, 0x44), repeater_b(32, 0x45);
  SavedRepeaterLogin login;
  bool found = true;
  std::string error;
  assert(store.load(local, repeater_a, login, found, error) && !found);

  login.choice = RepeaterPasswordChoice::Empty;
  assert(store.save(local, repeater_a, login, error));
  RepeaterLoginStore relaunched_store(dir); // a fresh GUI instance sees prior choice
  assert(relaunched_store.load(local, repeater_a, login, found, error) && found);
  assert(login.choice == RepeaterPasswordChoice::Empty && login.custom_password.empty());
  assert(store.load(local, repeater_b, login, found, error) && !found);
  std::vector<uint8_t> other_local(32, 0x32);
  assert(store.load(other_local, repeater_a, login, found, error) && !found);

  login.choice = RepeaterPasswordChoice::Custom;
  login.custom_password = "private-pass";
  assert(store.save(local, repeater_a, login, error));
  assert(relaunched_store.load(local, repeater_a, login, found, error) && found);
  assert(login.choice == RepeaterPasswordChoice::Custom && login.custom_password == "private-pass");
  struct stat st{};
  assert(::stat(dir.c_str(), &st) == 0 && (st.st_mode & 077) == 0);
  bool saw_file = false;
  for (const auto& item : std::filesystem::directory_iterator(dir)) {
    assert(::stat(item.path().c_str(), &st) == 0 && (st.st_mode & 077) == 0);
    saw_file = true;
  }
  assert(saw_file);
  assert(store.erase(local, repeater_a, error));
  assert(store.load(local, repeater_a, login, found, error) && !found);
  std::filesystem::remove_all(dir);
  return 0;
}

#include "../platform/linux/runtime/LinuxProcessLock.h"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <signal.h>

using meshcore_linux::LinuxProcessLock;

int main() {
  char dir_template[] = "/tmp/meshcore-process-lock-XXXXXX";
  const char* dir = mkdtemp(dir_template);
  assert(dir);
  const std::string lock_path = std::string(dir) + "/radio.lock";
  int ready[2];
  assert(pipe(ready) == 0);
  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    close(ready[0]);
    LinuxProcessLock lock;
    std::string error;
    if (!lock.acquirePath(lock_path, error)) _exit(2);
    const char byte = '1';
    if (write(ready[1], &byte, 1) != 1) _exit(3);
    for (;;) pause();
  }
  close(ready[1]);
  char byte = 0;
  assert(read(ready[0], &byte, 1) == 1 && byte == '1');
  close(ready[0]);

  LinuxProcessLock second;
  std::string error;
  assert(!second.acquirePath(lock_path, error));
  assert(error.find("already owns") != std::string::npos);

  assert(kill(child, SIGTERM) == 0);
  int status = 0;
  assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status));
  assert(second.acquirePath(lock_path, error));
  std::filesystem::remove_all(dir);
}

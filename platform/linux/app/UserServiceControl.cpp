#include "UserServiceControl.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace meshcore_linux {
namespace {
constexpr const char* kUnit = "meshcore-companion.service";
const char* verb(UserServiceAction action) {
  switch (action) {
    case UserServiceAction::Start: return "start";
    case UserServiceAction::Stop: return "stop";
    case UserServiceAction::Enable: return "enable";
    case UserServiceAction::Disable: return "disable";
    default: return nullptr;
  }
}
}

UserServiceControl::UserServiceControl(std::string systemctl_path)
    : systemctl_path_(std::move(systemctl_path)) {}

UserServiceControl::~UserServiceControl() {
  if (output_fd_ >= 0) close(output_fd_);
  // Do not cancel or stop the Companion when the GUI exits. Reap only our
  // short-lived systemctl child if it has already completed.
  if (child_ > 0) {
    int status = 0;
    if (waitpid(child_, &status, WNOHANG) == 0) child_ = -1;
  }
}

bool UserServiceControl::spawn(const char* operation, bool query, std::string& error) {
  if (child_ > 0) { error = "A service operation is already in progress"; return false; }
  int pipefd[2];
  if (pipe(pipefd) != 0) { error = "Cannot create systemd control pipe"; return false; }
  const pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]); close(pipefd[1]); error = "Cannot start systemd control command"; return false;
  }
  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]); close(pipefd[1]);
    if (query) {
      char* const argv[] = {const_cast<char*>(systemctl_path_.c_str()), const_cast<char*>("--user"),
          const_cast<char*>("show"), const_cast<char*>("--property=ActiveState"),
          const_cast<char*>("--property=UnitFileState"), const_cast<char*>("--value"),
          const_cast<char*>(kUnit), nullptr};
      execv(argv[0], argv);
    } else {
      char* const argv[] = {const_cast<char*>(systemctl_path_.c_str()), const_cast<char*>("--user"),
          const_cast<char*>(operation), const_cast<char*>(kUnit), nullptr};
      execv(argv[0], argv);
    }
    _exit(127);
  }
  close(pipefd[1]);
  const int flags = fcntl(pipefd[0], F_GETFL, 0);
  if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
  child_ = static_cast<int>(pid);
  output_fd_ = pipefd[0];
  child_is_query_ = query;
  output_.clear();
  return true;
}

bool UserServiceControl::request(UserServiceAction action, std::string& error) {
  const char* operation = verb(action);
  if (!operation) { error = "Unsupported service operation"; return false; }
  if (!spawn(operation, false, error)) return false;
  switch (action) {
    case UserServiceAction::Start: message_ = "Starting Companion..."; break;
    case UserServiceAction::Stop: message_ = "Stopping Companion..."; break;
    case UserServiceAction::Enable: message_ = "Enabling start on boot..."; break;
    case UserServiceAction::Disable: message_ = "Disabling start on boot..."; break;
    default: break;
  }
  return true;
}

void UserServiceControl::refresh() {
  if (child_ > 0) return;
  std::string ignored;
  if (spawn(nullptr, true, ignored)) message_ = "Checking Companion service";
}

void UserServiceControl::finishChild() {
  int status = 0;
  const pid_t result = waitpid(child_, &status, WNOHANG);
  if (result != child_) return;
  child_ = -1;
  if (output_fd_ >= 0) { close(output_fd_); output_fd_ = -1; }
  if (child_is_query_) {
    size_t begin = 0;
    const size_t end = output_.find('\n');
    const std::string active = output_.substr(begin, end == std::string::npos ? end : end - begin);
    begin = end == std::string::npos ? output_.size() : end + 1;
    const size_t end2 = output_.find('\n', begin);
    const std::string enabled = output_.substr(begin, end2 == std::string::npos ? end2 : end2 - begin);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      state_ = active == "active" ? UserServiceState::Active :
               active == "activating" ? UserServiceState::Activating :
               active == "deactivating" ? UserServiceState::Deactivating :
               active == "failed" ? UserServiceState::Failed : UserServiceState::Inactive;
      autostart_ = enabled == "enabled" || enabled == "enabled-runtime";
      if (state_ == UserServiceState::Active) message_ = "Companion running";
      else if (state_ == UserServiceState::Activating) message_ = "Starting Companion...";
      else if (state_ == UserServiceState::Failed) message_ = "Companion startup failed";
      else message_ = "Companion stopped";
    } else {
      state_ = UserServiceState::Unknown;
      message_ = "Service status unavailable";
    }
  } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    message_ = output_.empty() ? "Service operation failed" : output_;
    state_ = UserServiceState::Failed;
  } else {
    message_ = "Service setting updated";
  }
  output_.clear();
}

void UserServiceControl::poll() {
  if (child_ <= 0) return;
  char buffer[256];
  for (;;) {
    const ssize_t n = read(output_fd_, buffer, sizeof(buffer));
    if (n > 0) {
      if (output_.size() < 2048) output_.append(buffer, static_cast<size_t>(n));
    } else if (n < 0 && errno == EINTR) continue;
    else break;
  }
  finishChild();
}

} // namespace meshcore_linux

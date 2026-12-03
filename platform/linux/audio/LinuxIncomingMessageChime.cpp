#include "LinuxIncomingMessageChime.h"
#include <helpers/TxtDataHelpers.h>

#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <cstdio>

extern char** environ;

namespace meshcore_linux::audio {
namespace {
constexpr auto kBurstWindow = std::chrono::milliseconds(55);
constexpr char kPlayerVolume[] = "0.65";

void closeIfOpen(int fd) {
  if (fd >= 0) close(fd);
}
} // namespace

LinuxIncomingMessageChime::~LinuxIncomingMessageChime() { stop(); }

bool LinuxIncomingMessageChime::start() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (started_) return true;
  pcm_ = renderApprovedChime();
  if (pcm_.empty()) {
    std::fprintf(stderr, "Incoming chime disabled: embedded PCM is empty.\n");
    return false;
  }
  stopping_ = false;
  try {
    worker_ = std::thread(&LinuxIncomingMessageChime::workerMain, this);
  } catch (const std::exception& error) {
    pcm_.clear();
    std::fprintf(stderr, "Incoming chime worker failed to start: %s.\n", error.what());
    return false;
  }
  started_ = true;
  std::fprintf(stderr, "Incoming chime worker started.\n");
  return true;
}

void LinuxIncomingMessageChime::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_) return;
    stopping_ = true;
    pending_ = false;
  }
  wake_.notify_one();
  if (worker_.joinable()) worker_.join();
  std::lock_guard<std::mutex> lock(mutex_);
  started_ = false;
  playing_ = false;
  pcm_.clear();
}

void LinuxIncomingMessageChime::onQueued(MyMesh::IncomingQueueKind kind,
                                         uint8_t text_type) noexcept {
  // CLI requests/replies also use the Companion's contact-message queue.
  // Only user-authored plain and signed-plain DMs should make a sound.
  if (kind == MyMesh::IncomingQueueKind::Direct &&
      text_type != TXT_TYPE_PLAIN && text_type != TXT_TYPE_SIGNED_PLAIN) return;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_ || stopping_ || pending_ || playing_) return;
    pending_ = true;
    pending_kind_ = kind;
  }
  wake_.notify_one();
}

void LinuxIncomingMessageChime::queueCallback(void* context,
                                              MyMesh::IncomingQueueKind kind,
                                              uint8_t text_type) noexcept {
  if (context) static_cast<LinuxIncomingMessageChime*>(context)->onQueued(kind, text_type);
}

void LinuxIncomingMessageChime::workerMain() {
  // If pw-play exits early, EPIPE must remain local to this worker thread.
  sigset_t sigpipe;
  sigemptyset(&sigpipe);
  sigaddset(&sigpipe, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &sigpipe, nullptr);

  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    wake_.wait(lock, [&] { return stopping_ || pending_; });
    if (stopping_) break;
    const auto until = std::chrono::steady_clock::now() + kBurstWindow;
    wake_.wait_until(lock, until, [&] { return stopping_; });
    if (stopping_) break;
    const auto kind = pending_kind_;
    pending_ = false;
    playing_ = true;
    lock.unlock();
    std::fprintf(stderr, "Playing retained incoming %s message chime.\n",
                 kind == MyMesh::IncomingQueueKind::Channel ? "channel" : "direct");
    playPcm();
    lock.lock();
    playing_ = false;
  }
}

void LinuxIncomingMessageChime::playPcm() {
  int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    std::fprintf(stderr, "Incoming chime failed to create pipe: %s.\n", std::strerror(errno));
    return;
  }

  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions) != 0) {
    closeIfOpen(pipe_fds[0]); closeIfOpen(pipe_fds[1]);
    std::fprintf(stderr, "Incoming chime failed to initialize player actions.\n");
    return;
  }
  posix_spawn_file_actions_adddup2(&actions, pipe_fds[0], STDIN_FILENO);
  posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
  posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
  char* const argv[] = {
      const_cast<char*>("pw-play"), const_cast<char*>("--raw"),
      const_cast<char*>("--rate"), const_cast<char*>("48000"),
      const_cast<char*>("--channels"), const_cast<char*>("1"),
      const_cast<char*>("--format"), const_cast<char*>("s16"),
      const_cast<char*>("--volume"), const_cast<char*>(kPlayerVolume),
      const_cast<char*>("-"), nullptr};
  pid_t child = -1;
  const int spawn_error = posix_spawnp(&child, "pw-play", &actions, nullptr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  closeIfOpen(pipe_fds[0]);
  if (spawn_error != 0) {
    closeIfOpen(pipe_fds[1]);
    std::fprintf(stderr, "Incoming chime could not start pw-play: %s.\n", std::strerror(spawn_error));
    return;
  }

  const uint8_t* data = reinterpret_cast<const uint8_t*>(pcm_.data());
  size_t remaining = pcm_.size() * sizeof(int16_t);
  int write_error = 0;
  while (remaining > 0) {
    const ssize_t count = write(pipe_fds[1], data, remaining);
    if (count > 0) { data += count; remaining -= static_cast<size_t>(count); }
    else if (count < 0 && errno == EINTR) continue;
    else { write_error = count < 0 ? errno : EIO; break; }
  }
  closeIfOpen(pipe_fds[1]);
  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) { }
  if (write_error != 0) {
    std::fprintf(stderr, "Incoming chime audio pipe write failed: %s.\n", std::strerror(write_error));
  } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    std::fprintf(stderr, "pw-play exited unsuccessfully (status=%d).\n", status);
  } else {
    std::fprintf(stderr, "Incoming chime playback completed.\n");
  }
}

} // namespace meshcore_linux::audio

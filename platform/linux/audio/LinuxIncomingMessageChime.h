#pragma once

#include "ChisperC7.h"
#include <MyMesh.h>

#include <condition_variable>
#include <mutex>
#include <thread>

namespace meshcore_linux::audio {

class LinuxIncomingMessageChime {
public:
  LinuxIncomingMessageChime() = default;
  ~LinuxIncomingMessageChime();
  LinuxIncomingMessageChime(const LinuxIncomingMessageChime&) = delete;
  LinuxIncomingMessageChime& operator=(const LinuxIncomingMessageChime&) = delete;

  // Safe to call during setup. Failure disables audio only; it never prevents
  // the Companion/radio from starting.
  bool start();
  void stop();
  void onQueued(MyMesh::IncomingQueueKind kind, uint8_t text_type) noexcept;
  static void queueCallback(void* context, MyMesh::IncomingQueueKind kind,
                            uint8_t text_type) noexcept;

private:
  void workerMain();
  void playPcm();

  std::vector<int16_t> pcm_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread worker_;
  bool started_ = false;
  bool stopping_ = false;
  bool pending_ = false;
  bool playing_ = false;
  MyMesh::IncomingQueueKind pending_kind_ = MyMesh::IncomingQueueKind::Channel;
};

} // namespace meshcore_linux::audio

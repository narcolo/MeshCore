#include "platform/linux/audio/ChisperC7.h"

#include <iostream>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Usage: notification-chime-preview <output.wav>\n";
    return 2;
  }
  const auto pcm = meshcore_linux::audio::renderApprovedChime();
  std::string error;
  if (!meshcore_linux::audio::writeMonoPcm16Wave(
          argv[1], pcm, meshcore_linux::audio::kSampleRate, &error)) {
    std::cerr << error << '\n';
    return 1;
  }
  std::cout << argv[1] << ": one C7 strike, mono PCM16, 48 kHz, "
            << pcm.size() * 1000 / meshcore_linux::audio::kSampleRate << " ms\n";
  return 0;
}

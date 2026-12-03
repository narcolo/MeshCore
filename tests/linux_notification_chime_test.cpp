#include "platform/linux/audio/ChisperC7.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>

int main() {
  using meshcore_linux::audio::kSampleRate;
  using meshcore_linux::audio::renderApprovedChime;

  const auto pcm = renderApprovedChime();
  assert(kSampleRate == 48000);
  assert(pcm.size() == 75259); // 1.568 seconds, including the smooth reverb tail.
  assert(pcm == renderApprovedChime());
  assert(pcm.front() == 0); // Clean 1 ms attack reconstructed at capture boundary.
  const auto peak = std::max_element(pcm.begin(), pcm.end(), [](int16_t a, int16_t b) {
    return std::abs(static_cast<int>(a)) < std::abs(static_cast<int>(b));
  });
  assert(peak != pcm.end() && std::abs(static_cast<int>(*peak)) == 8287);
  assert(std::any_of(pcm.begin(), pcm.end(), [](int16_t sample) { return sample < 0; }));
  assert(std::any_of(pcm.begin(), pcm.end(), [](int16_t sample) { return sample > 0; }));

  // The first 100 ms must contain a C7-range fundamental (about 2093 Hz).
  size_t crossings = 0;
  for (size_t i = 1; i < kSampleRate / 10; ++i)
    if (pcm[i - 1] <= 0 && pcm[i] > 0) ++crossings;
  const double estimated_hz = crossings * 10.0;
  assert(estimated_hz > 2000.0 && estimated_hz < 2200.0);
  return 0;
}

#include "ChisperC7.h"

#include <cstdio>
#include <iterator>
#include <limits>

namespace meshcore_linux::audio {
namespace {
#include "ChisperC7Samples.inc"

void putU16(FILE* fp, uint16_t value) {
  fputc(value & 0xff, fp);
  fputc((value >> 8) & 0xff, fp);
}

void putU32(FILE* fp, uint32_t value) {
  putU16(fp, static_cast<uint16_t>(value & 0xffff));
  putU16(fp, static_cast<uint16_t>(value >> 16));
}
} // namespace

std::vector<int16_t> renderApprovedChime() {
  return {std::begin(kApprovedC7Pcm), std::end(kApprovedC7Pcm)};
}

bool writeMonoPcm16Wave(const std::string& path, const std::vector<int16_t>& samples,
                        uint32_t sample_rate, std::string* error) {
  auto fail = [&](const char* message) {
    if (error) *error = message;
    return false;
  };
  if (sample_rate == 0 || samples.size() > (std::numeric_limits<uint32_t>::max() - 36) / 2)
    return fail("invalid WAV dimensions");
  FILE* fp = std::fopen(path.c_str(), "wb");
  if (!fp) return fail("cannot open output WAV");
  const uint32_t data_size = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
  std::fwrite("RIFF", 1, 4, fp);
  putU32(fp, 36 + data_size);
  std::fwrite("WAVEfmt ", 1, 8, fp);
  putU32(fp, 16);
  putU16(fp, 1); // PCM
  putU16(fp, 1); // mono
  putU32(fp, sample_rate);
  putU32(fp, sample_rate * 2);
  putU16(fp, 2);
  putU16(fp, 16);
  std::fwrite("data", 1, 4, fp);
  putU32(fp, data_size);
  const size_t wrote = std::fwrite(samples.data(), sizeof(int16_t), samples.size(), fp);
  const bool write_ok = wrote == samples.size();
  const bool close_ok = std::fclose(fp) == 0;
  if (!write_ok || !close_ok) return fail("failed writing WAV data");
  return true;
}

} // namespace meshcore_linux::audio

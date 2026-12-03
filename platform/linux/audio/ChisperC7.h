#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace meshcore_linux::audio {

constexpr uint32_t kSampleRate = 48000;

// Captured mono PCM16 for one C7 strike from Chisper's Notification Two-Tone
// Vibraphone preset, with delay disabled. Returned samples are the exact
// runtime/preview waveform.
std::vector<int16_t> renderApprovedChime();

bool writeMonoPcm16Wave(const std::string& path,
                        const std::vector<int16_t>& samples,
                        uint32_t sample_rate = kSampleRate,
                        std::string* error = nullptr);

} // namespace meshcore_linux::audio

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiny {

// Loads a WAV file (PCM 8/16/24/32, float 32/64, mono/stereo/multichannel) and converts it
// to 16 kHz mono float suitable for tinyasr.
bool loadWav16kMono(const std::wstring& path, std::vector<float>& out, std::wstring& error);

// Writes a 16 kHz PCM16 WAV file. When `right` is non-null, the result is stereo with
// left = `left` and right = `right` (the shorter channel is padded with silence).
bool writeWavPcm16(const std::wstring& path, const std::vector<int16_t>& left,
                   const std::vector<int16_t>* right, std::wstring& error);

}  // namespace tiny

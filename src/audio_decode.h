#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace tiny {

enum class DecodeStatus { Ok, Canceled, Error };

// Decodes an audio file of any format supported by Windows Media Foundation (MP3, M4A/AAC,
// WMA, FLAC, WAV, ...) into 16 kHz mono float. WAV files are handled by the built-in reader
// first, then Media Foundation is tried as a fallback for everything else.
DecodeStatus decodeAudioFile16kMono(const std::wstring& path, std::vector<float>& out, std::wstring& error,
                                    const std::atomic<bool>* cancel = nullptr);

}  // namespace tiny

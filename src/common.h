#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tiny {

std::wstring utf8ToWide(std::string_view text);
std::string wideToUtf8(std::wstring_view text);
std::wstring lowerWide(std::wstring_view text);
std::wstring upperWide(std::wstring_view text);
std::wstring trimWide(std::wstring_view text);
std::wstring formatTime(uint64_t seconds);
std::wstring hexEncode(std::wstring_view text);
std::wstring hexDecode(std::wstring_view text);
std::wstring executableDir();
std::wstring modelsDirectory();
std::wstring appDataDirectory();
bool fileExists(const std::wstring& path);
bool directoryExists(const std::wstring& path);
std::wstring fileNameOf(const std::wstring& path);
std::wstring normalizeNewlines(std::wstring_view text);

}  // namespace tiny

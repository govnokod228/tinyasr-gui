#include "common.h"

#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace tiny {

std::wstring utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

namespace {

std::wstring mapCase(std::wstring_view text, DWORD flags) {
    if (text.empty()) return {};
    // The C runtime's towlower()/towupper() only fold ASCII in the default "C" locale, so
    // use the Unicode-aware Win32 mapping to make search work for Cyrillic, Greek, etc.
    std::wstring src(text);
    const int cap = static_cast<int>(text.size()) * 2 + 4;
    std::wstring out(static_cast<size_t>(cap), L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, flags, src.data(), static_cast<int>(src.size()), out.data(), cap,
                          nullptr, nullptr, 0);
    if (n <= 0) {
        out = src;
        for (auto& c : out) c = static_cast<wchar_t>(flags == LCMAP_LOWERCASE ? std::towlower(c) : std::towupper(c));
        return out;
    }
    out.resize(static_cast<size_t>(n));
    return out;
}

}  // namespace

std::wstring lowerWide(std::wstring_view text) {
    return mapCase(text, LCMAP_LOWERCASE);
}

std::wstring upperWide(std::wstring_view text) {
    return mapCase(text, LCMAP_UPPERCASE);
}

std::wstring trimWide(std::wstring_view text) {
    size_t a = 0, b = text.size();
    while (a < b && (text[a] == L' ' || text[a] == L'\t' || text[a] == L'\r' || text[a] == L'\n')) ++a;
    while (b > a && (text[b - 1] == L' ' || text[b - 1] == L'\t' || text[b - 1] == L'\r' || text[b - 1] == L'\n')) --b;
    return std::wstring(text.substr(a, b - a));
}

std::wstring formatTime(uint64_t seconds) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%02llu:%02llu", static_cast<unsigned long long>(seconds / 60),
             static_cast<unsigned long long>(seconds % 60));
    return buf;
}

std::wstring hexEncode(std::wstring_view text) {
    static const wchar_t* digits = L"0123456789abcdef";
    std::string bytes = wideToUtf8(text);
    std::wstring out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

std::wstring hexDecode(std::wstring_view text) {
    auto val = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    };
    std::string bytes;
    bytes.reserve(text.size() / 2);
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        int hi = val(text[i]), lo = val(text[i + 1]);
        if (hi < 0 || lo < 0) return {};
        bytes.push_back(static_cast<char>((hi << 4) | lo));
    }
    return utf8ToWide(bytes);
}

std::wstring executableDir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    std::wstring path(buf, n);
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

bool fileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool directoryExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring modelsDirectory() {
    std::wstring local = executableDir() + L"\\models";
    if (directoryExists(local)) return local;
    // Running from a build directory next to the distribution folder.
    std::wstring parent = executableDir() + L"\\..\\models";
    if (directoryExists(parent)) return parent;
    return local;
}

std::wstring appDataDirectory() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, static_cast<DWORD>(std::size(buf)));
    std::wstring dir = (n > 0 && n < std::size(buf)) ? std::wstring(buf, n) + L"\\TinyASR" : executableDir() + L"\\data";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);
    return dir;
}

std::wstring fileNameOf(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring normalizeNewlines(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size() + 32);
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (c == L'\r') continue;
        if (c == L'\n') {
            out += L"\r\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace tiny

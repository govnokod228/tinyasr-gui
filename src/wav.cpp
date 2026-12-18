#include "wav.h"

#include "common.h"
#include "resampler.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace tiny {

namespace {

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

bool loadWav16kMono(const std::wstring& path, std::vector<float>& out, std::wstring& error) {
    out.clear();
    std::ifstream file(std::filesystem::path(path), std::ios::binary | std::ios::ate);
    if (!file) {
        error = L"Could not open the WAV file";
        return false;
    }
    std::streamoff sz = file.tellg();
    if (sz <= 0) {
        error = L"File is empty";
        return false;
    }
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> data(static_cast<size_t>(sz));
    if (!file.read(reinterpret_cast<char*>(data.data()), sz)) {
        error = L"Could not read the WAV file";
        return false;
    }
    if (data.size() < 12 || memcmp(data.data(), "RIFF", 4) != 0 || memcmp(data.data() + 8, "WAVE", 4) != 0) {
        error = L"File is not a WAV (RIFF/WAVE)";
        return false;
    }

    bool haveFmt = false;
    const uint8_t* fmt = nullptr;
    uint32_t fmtSize = 0;
    const uint8_t* pcm = nullptr;
    uint32_t pcmSize = 0;
    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const uint8_t* chunk = data.data() + pos;
        uint32_t size = rd32(chunk + 4);
        pos += 8;
        if (pos + size > data.size()) size = static_cast<uint32_t>(data.size() - pos);
        if (memcmp(chunk, "fmt ", 4) == 0 && size >= 16) {
            fmt = data.data() + pos;
            fmtSize = size;
            haveFmt = true;
        } else if (memcmp(chunk, "data", 4) == 0) {
            pcm = data.data() + pos;
            pcmSize = size;
        }
        pos += size + (size & 1);
    }
    if (!haveFmt || !pcm || pcmSize == 0) {
        error = L"WAV file has no format or audio data";
        return false;
    }

    uint16_t tag = rd16(fmt);
    uint16_t channels = rd16(fmt + 2);
    uint32_t rate = rd32(fmt + 4);
    uint16_t blockAlign = rd16(fmt + 12);
    uint16_t bits = rd16(fmt + 14);
    bool isFloat = false, isPcm = false;
    if (tag == 1) isPcm = true;
    else if (tag == 3) isFloat = true;
    else if (tag == 0xFFFE && fmtSize >= 40) {
        // KSDATAFORMAT_SUBTYPE_PCM / IEEE_FLOAT GUIDs.
        static const uint8_t pcmGuid[16] = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        static const uint8_t fltGuid[16] = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        if (memcmp(fmt + 24, pcmGuid, 16) == 0) isPcm = true;
        if (memcmp(fmt + 24, fltGuid, 16) == 0) isFloat = true;
    }
    if (channels < 1 || channels > 8 || rate < 4000 || rate > 384000 || blockAlign < channels) {
        error = L"Unsupported WAV format";
        return false;
    }
    const uint32_t bytesPer = bits / 8;
    const bool supported = (isPcm && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) ||
                           (isFloat && (bits == 32 || bits == 64));
    if (!supported || bytesPer * channels > blockAlign) {
        error = L"Unsupported WAV bit depth";
        return false;
    }

    const size_t frames = pcmSize / blockAlign;
    if (frames == 0) {
        error = L"WAV file contains no audio";
        return false;
    }
    std::vector<float> mono(frames, 0.0f);
    auto readSample = [&](const uint8_t* p) -> float {
        if (isFloat) {
            if (bits == 32) {
                float v;
                memcpy(&v, p, sizeof(v));
                return v;
            }
            double v;
            memcpy(&v, p, sizeof(v));
            return static_cast<float>(v);
        }
        if (bits == 8) return (static_cast<int>(*p) - 128) / 128.0f;
        if (bits == 16) {
            int16_t v = static_cast<int16_t>(rd16(p));
            return v / 32768.0f;
        }
        if (bits == 24) {
            int32_t v = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(p[2]) << 16);
            if (v & 0x800000) v |= ~0xFFFFFF;
            return v / 8388608.0f;
        }
        int32_t v = static_cast<int32_t>(rd32(p));
        return static_cast<float>(v / 2147483648.0);
    };
    for (size_t i = 0; i < frames; ++i) {
        const uint8_t* base = pcm + i * blockAlign;
        float sum = 0.0f;
        for (uint16_t ch = 0; ch < channels; ++ch) sum += readSample(base + ch * bytesPer);
        mono[i] = std::clamp(sum / static_cast<float>(channels), -1.0f, 1.0f);
    }

    if (rate == 16000) {
        out = std::move(mono);
        return true;
    }
    SincResampler resampler(static_cast<int>(rate), 16000);
    resampler.process(mono.data(), mono.size(), out);
    std::vector<float> tail;
    resampler.flush(tail);
    out.insert(out.end(), tail.begin(), tail.end());
    return true;
}

bool writeWavPcm16(const std::wstring& path, const std::vector<int16_t>& left,
                   const std::vector<int16_t>* right, std::wstring& error) {
    const uint16_t channels = right ? 2 : 1;
    const uint32_t frames = static_cast<uint32_t>(right ? std::max(left.size(), right->size()) : left.size());
    if (frames == 0) {
        error = L"No recorded audio";
        return false;
    }
    std::ofstream file(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!file) {
        error = L"Could not open the file for writing";
        return false;
    }
    const uint32_t sampleRate = 16000;
    const uint16_t bits = 16;
    const uint32_t dataSize = frames * channels * 2;
    auto w16 = [&](uint16_t v) {
        char b[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
        file.write(b, 2);
    };
    auto w32 = [&](uint32_t v) {
        char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                     static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
        file.write(b, 4);
    };
    file.write("RIFF", 4);
    w32(36 + dataSize);
    file.write("WAVE", 4);
    file.write("fmt ", 4);
    w32(16);
    w16(1);  // PCM
    w16(channels);
    w32(sampleRate);
    w32(sampleRate * channels * 2);
    w16(static_cast<uint16_t>(channels * 2));
    w16(bits);
    file.write("data", 4);
    w32(dataSize);

    if (!right) {
        file.write(reinterpret_cast<const char*>(left.data()), static_cast<std::streamsize>(left.size() * 2));
    } else {
        std::vector<int16_t> block;
        const size_t blockFrames = 4096;
        block.resize(blockFrames * 2);
        uint32_t done = 0;
        while (done < frames) {
            const size_t n = std::min<size_t>(blockFrames, frames - done);
            for (size_t i = 0; i < n; ++i) {
                const size_t idx = done + i;
                block[2 * i] = idx < left.size() ? left[idx] : 0;
                block[2 * i + 1] = idx < right->size() ? (*right)[idx] : 0;
            }
            file.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(n * 2 * 2));
            done += static_cast<uint32_t>(n);
        }
    }
    if (!file.good()) {
        error = L"Error writing WAV file";
        return false;
    }
    return true;
}

}  // namespace tiny

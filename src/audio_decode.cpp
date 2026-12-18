#include "audio_decode.h"

#include "common.h"
#include "resampler.h"
#include "wav.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace tiny {

namespace {

template <class T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

bool cancelled(const std::atomic<bool>* cancel) {
    return cancel && cancel->load();
}

struct FormatState {
    bool valid = false;
    bool isFloat = false;
    uint32_t channels = 0;
    uint32_t rate = 0;
    uint32_t bits = 0;
    SincResampler resampler{48000, 16000};
    bool fast16kMonoFloat = false;

    bool configure(IMFMediaType* type) {
        valid = false;
        fast16kMonoFloat = false;
        if (!type) return false;
        GUID sub{};
        if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &sub))) return false;
        isFloat = IsEqualGUID(sub, MFAudioFormat_Float) != 0;
        bool isPcm = IsEqualGUID(sub, MFAudioFormat_PCM) != 0;
        if (!isFloat && !isPcm) return false;
        if (FAILED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
            FAILED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
            FAILED(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits))) {
            return false;
        }
        if (channels < 1 || channels > 8 || rate < 4000 || rate > 384000) return false;
        if (isFloat && bits != 32 && bits != 64) return false;
        if (isPcm && bits != 8 && bits != 16 && bits != 24 && bits != 32) return false;
        fast16kMonoFloat = isFloat && bits == 32 && channels == 1 && rate == 16000;
        if (!fast16kMonoFloat) resampler.reset(static_cast<int>(rate), 16000);
        valid = true;
        return true;
    }
};

float readFloatSample(const BYTE* p, uint32_t bits) {
    if (bits == 32) {
        float v;
        memcpy(&v, p, sizeof(v));
        return v;
    }
    double v;
    memcpy(&v, p, sizeof(v));
    return static_cast<float>(v);
}

float readPcmSample(const BYTE* p, uint32_t bits) {
    switch (bits) {
        case 8: return (static_cast<int>(*p) - 128) / 128.0f;
        case 16: {
            int16_t v;
            memcpy(&v, p, sizeof(v));
            return v / 32768.0f;
        }
        case 24: {
            int32_t v = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(p[2]) << 16);
            if (v & 0x800000) v |= ~0xFFFFFF;
            return v / 8388608.0f;
        }
        case 32: {
            int32_t v;
            memcpy(&v, p, sizeof(v));
            return static_cast<float>(v / 2147483648.0);
        }
        default: return 0.0f;
    }
}

void appendSampleBuffer(const BYTE* data, size_t bytes, FormatState& st, std::vector<float>& out,
                        std::vector<float>& mono) {
    if (!data || bytes == 0 || !st.valid) return;
    if (st.fast16kMonoFloat) {
        const size_t count = bytes / 4;
        const size_t old = out.size();
        out.resize(old + count);
        memcpy(out.data() + old, data, count * sizeof(float));
        return;
    }
    const size_t sampleBytes = st.bits / 8;
    const size_t frameBytes = static_cast<size_t>(st.channels) * sampleBytes;
    if (frameBytes == 0) return;
    const size_t frames = bytes / frameBytes;
    if (frames == 0) return;
    mono.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
        const BYTE* base = data + i * frameBytes;
        float sum = 0.0f;
        for (uint32_t ch = 0; ch < st.channels; ++ch) {
            const BYTE* p = base + static_cast<size_t>(ch) * sampleBytes;
            sum += st.isFloat ? readFloatSample(p, st.bits) : readPcmSample(p, st.bits);
        }
        mono[i] = std::clamp(sum / static_cast<float>(st.channels), -1.0f, 1.0f);
    }
    std::vector<float> tmp;
    st.resampler.process(mono.data(), mono.size(), tmp);
    out.insert(out.end(), tmp.begin(), tmp.end());
}

IMFMediaType* makeAudioType(REFGUID subtype, uint32_t channels, uint32_t rate, uint32_t bits) {
    IMFMediaType* type = nullptr;
    if (FAILED(MFCreateMediaType(&type)) || !type) return nullptr;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, subtype);
    if (channels) type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    if (rate) type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    if (bits) type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
    return type;
}

bool decodeWithMediaFoundation(const std::wstring& path, std::vector<float>& out, std::wstring& error,
                               const std::atomic<bool>* cancel) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needCoUninit = SUCCEEDED(coHr);
    bool mfStarted = false;
    HRESULT hr = MFStartup(MF_VERSION);
    if (SUCCEEDED(hr)) {
        mfStarted = true;
    } else {
        error = L"Media Foundation is not available on this system";
        if (needCoUninit) CoUninitialize();
        return false;
    }

    IMFSourceReader* reader = nullptr;
    IMFAttributes* attrs = nullptr;
    bool ok = false;
    bool canceled = false;

    do {
        hr = MFCreateAttributes(&attrs, 1);
        if (FAILED(hr) || !attrs) {
            error = L"Could not create Media Foundation attributes";
            break;
        }
        hr = MFCreateSourceReaderFromURL(path.c_str(), attrs, &reader);
        if (FAILED(hr) || !reader) {
            error = L"File format is not supported by Media Foundation";
            break;
        }
        hr = reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        hr = reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
        if (FAILED(hr)) {
            error = L"No audio track found in the file";
            break;
        }

        // Ask the decoder for the most convenient output. First choice: float 16 kHz mono;
        // second: PCM16 16 kHz mono; last resort: native PCM that we convert ourselves.
        IMFMediaType* target = makeAudioType(MFAudioFormat_Float, 1, 16000, 32);
        hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, target);
        release(target);
        if (FAILED(hr)) {
            target = makeAudioType(MFAudioFormat_PCM, 1, 16000, 16);
            hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, target);
            release(target);
        }
        if (FAILED(hr)) {
            target = makeAudioType(MFAudioFormat_PCM, 0, 0, 0);
            hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, target);
            release(target);
        }
        if (FAILED(hr)) {
            error = L"Could not choose an audio decoding format";
            break;
        }

        FormatState state;
        std::vector<float> mono;
        bool endOfStream = false;
        bool failed = false;
        while (!endOfStream) {
            if (cancelled(cancel)) {
                canceled = true;
                break;
            }
            DWORD streamIndex = 0, flags = 0;
            LONGLONG timestamp = 0;
            IMFSample* sample = nullptr;
            hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &streamIndex, &flags,
                                    &timestamp, &sample);
            if (FAILED(hr)) {
                error = L"Error reading the audio file";
                failed = true;
                if (sample) sample->Release();
                break;
            }
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                IMFMediaType* actual = nullptr;
                if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actual)) &&
                    actual) {
                    if (!state.configure(actual)) {
                        error = L"Unsupported audio stream format";
                        failed = true;
                    }
                    actual->Release();
                }
            }
            if (!state.valid && !failed) {
                IMFMediaType* actual = nullptr;
                if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actual)) &&
                    actual) {
                    if (!state.configure(actual)) {
                        error = L"Unsupported audio stream format";
                        failed = true;
                    }
                    actual->Release();
                } else {
                    error = L"Could not determine the audio stream format";
                    failed = true;
                }
            }
            if (flags & MF_SOURCE_READERF_ERROR) {
                error = L"Error decoding the audio file";
                failed = true;
            }
            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) endOfStream = true;

            if (sample && !failed) {
                IMFMediaBuffer* buffer = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
                    BYTE* data = nullptr;
                    DWORD maxLen = 0, curLen = 0;
                    if (SUCCEEDED(buffer->Lock(&data, &maxLen, &curLen))) {
                        appendSampleBuffer(data, curLen, state, out, mono);
                        buffer->Unlock();
                    }
                    buffer->Release();
                }
            }
            if (sample) sample->Release();
            if (failed) break;
        }

        if (!failed && !canceled) {
            // Flush the resampler tail.
            if (state.valid && !state.fast16kMonoFloat) {
                std::vector<float> tail;
                state.resampler.flush(tail);
                out.insert(out.end(), tail.begin(), tail.end());
            }
            ok = true;
        }
    } while (false);

    release(reader);
    release(attrs);
    if (mfStarted) MFShutdown();
    if (needCoUninit) CoUninitialize();

    if (canceled) {
        out.clear();
        return false;
    }
    if (!ok) {
        out.clear();
        return false;
    }
    if (out.empty()) {
        error = L"Audio file contains no sound";
        return false;
    }
    return true;
}

}  // namespace

DecodeStatus decodeAudioFile16kMono(const std::wstring& path, std::vector<float>& out, std::wstring& error,
                                    const std::atomic<bool>* cancel) {
    out.clear();
    error.clear();
    if (cancelled(cancel)) return DecodeStatus::Canceled;
    if (!fileExists(path)) {
        error = L"File not found";
        return DecodeStatus::Error;
    }
    std::wstring ext = lowerWide(std::filesystem::path(path).extension().wstring());
    std::wstring wavError;
    if (ext == L".wav") {
        std::vector<float> wavOut;
        if (loadWav16kMono(path, wavOut, wavError) && !wavOut.empty()) {
            if (cancelled(cancel)) return DecodeStatus::Canceled;
            out = std::move(wavOut);
            return DecodeStatus::Ok;
        }
    }

    std::wstring mfError;
    std::vector<float> decoded;
    if (decodeWithMediaFoundation(path, decoded, mfError, cancel)) {
        if (cancelled(cancel)) return DecodeStatus::Canceled;
        out = std::move(decoded);
        return DecodeStatus::Ok;
    }
    if (cancelled(cancel)) return DecodeStatus::Canceled;

    // A WAV file with an unusual header may still be readable by our own parser if the
    // extension was not .wav (e.g. renamed file).
    if (ext != L".wav") {
        std::vector<float> wavOut;
        std::wstring secondWavError;
        if (loadWav16kMono(path, wavOut, secondWavError) && !wavOut.empty()) {
            out = std::move(wavOut);
            return DecodeStatus::Ok;
        }
    }
    error = !wavError.empty() ? wavError : mfError;
    if (error.empty()) error = L"Could not decode the audio file";
    return DecodeStatus::Error;
}

}  // namespace tiny

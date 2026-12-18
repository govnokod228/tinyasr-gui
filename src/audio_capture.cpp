#include "audio_capture.h"

#include "resampler.h"

#include <initguid.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace tiny {

namespace {

const PROPERTYKEY kPkeyFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

// KSDATAFORMAT_SUBTYPE_PCM / KSDATAFORMAT_SUBTYPE_IEEE_FLOAT.
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubtypeIeeeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

struct ComInit {
    bool uninit = false;
    ComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        uninit = SUCCEEDED(hr);
    }
    ~ComInit() {
        if (uninit) CoUninitialize();
    }
};

template <class T>
void releaseCom(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

std::wstring formatHr(const wchar_t* what, HRESULT hr) {
    wchar_t code[24];
    swprintf(code, 24, L"0x%08lX", static_cast<unsigned long>(hr));
    return std::wstring(what) + L" (" + code + L")";
}

std::wstring friendlyDeviceName(IMMDevice* device) {
    if (!device) return {};
    IPropertyStore* store = nullptr;
    std::wstring result;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(store->GetValue(kPkeyFriendlyName, &var))) {
            if (var.vt == VT_LPWSTR && var.pwszVal) result = var.pwszVal;
            PropVariantClear(&var);
        }
        store->Release();
    }
    return result;
}

std::wstring defaultDeviceId(AudioSource source) {
    ComInit com;
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    std::wstring id;
    if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                   IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator))) &&
        enumerator) {
        EDataFlow flow = source == AudioSource::Microphone ? eCapture : eRender;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device)) && device) {
            LPWSTR str = nullptr;
            if (SUCCEEDED(device->GetId(&str)) && str) {
                id = str;
                CoTaskMemFree(str);
            }
        }
    }
    releaseCom(device);
    releaseCom(enumerator);
    return id;
}

}  // namespace

const wchar_t* sourceTitle(AudioSource source) {
    return source == AudioSource::Microphone ? L"Microphone" : L"System audio";
}

const wchar_t* sourceModeTitle(SourceMode mode) {
    switch (mode) {
        case SourceMode::Microphone: return L"Microphone";
        case SourceMode::System: return L"System audio";
        case SourceMode::Dialogue:
        default: return L"Dialogue";
    }
}

// ---------------------------------------------------------------------------
// RecordedAudio

void RecordedAudio::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    samples_.clear();
}

void RecordedAudio::append(const float* samples, size_t count) {
    if (!samples || count == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t old = samples_.size();
    samples_.resize(old + count);
    for (size_t i = 0; i < count; ++i) {
        float v = std::clamp(samples[i], -1.0f, 1.0f);
        long iv = std::lround(v * 32767.0f);
        samples_[old + i] = static_cast<int16_t>(std::clamp<long>(iv, -32768, 32767));
    }
}

size_t RecordedAudio::sampleCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return samples_.size();
}

double RecordedAudio::seconds() const {
    return static_cast<double>(sampleCount()) / 16000.0;
}

std::vector<int16_t> RecordedAudio::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return samples_;
}

std::vector<AudioDeviceInfo> enumerateAudioDevices(AudioSource source) {
    std::vector<AudioDeviceInfo> result;
    ComInit com;
    const std::wstring defaultId = defaultDeviceId(source);

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDeviceCollection* collection = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) return result;
    EDataFlow flow = source == AudioSource::Microphone ? eCapture : eRender;
    hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
    if (SUCCEEDED(hr) && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device)) || !device) continue;
            LPWSTR idStr = nullptr;
            AudioDeviceInfo info;
            if (SUCCEEDED(device->GetId(&idStr)) && idStr) {
                info.id = idStr;
                CoTaskMemFree(idStr);
            }
            info.name = friendlyDeviceName(device);
            if (info.name.empty()) info.name = L"Audio device";
            info.isDefault = (!info.id.empty() && _wcsicmp(info.id.c_str(), defaultId.c_str()) == 0);
            if (!info.id.empty()) result.push_back(std::move(info));
            device->Release();
        }
        collection->Release();
    }
    enumerator->Release();

    std::stable_sort(result.begin(), result.end(), [](const AudioDeviceInfo& a, const AudioDeviceInfo& b) {
        if (a.isDefault != b.isDefault) return a.isDefault;
        return false;
    });
    return result;
}

std::wstring defaultAudioDeviceName(AudioSource source) {
    auto devices = enumerateAudioDevices(source);
    for (const auto& d : devices) {
        if (d.isDefault) return d.name;
    }
    return devices.empty() ? std::wstring() : devices.front().name;
}

// ---------------------------------------------------------------------------
// AudioQueue

void AudioQueue::push(const float* samples, size_t count) {
    if (!samples || count == 0) return;
    push(std::vector<float>(samples, samples + count));
}

void AudioQueue::push(std::vector<float>&& chunk) {
    if (chunk.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (done_) return;
        chunks_.push_back(std::move(chunk));
    }
    cv_.notify_one();
}

void AudioQueue::finish() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        done_ = true;
    }
    cv_.notify_all();
}

bool AudioQueue::pop(std::vector<float>& out, size_t maxSamples) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return done_ || !chunks_.empty(); });
    if (chunks_.empty()) return false;
    if (chunks_.front().size() <= maxSamples) {
        out = std::move(chunks_.front());
        chunks_.pop_front();
    } else {
        // Split overly large chunks to keep event latency low.
        auto& front = chunks_.front();
        out.assign(front.begin(), front.begin() + static_cast<std::ptrdiff_t>(maxSamples));
        front.erase(front.begin(), front.begin() + static_cast<std::ptrdiff_t>(maxSamples));
    }
    return true;
}

bool AudioQueue::finished() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return done_ && chunks_.empty();
}

void AudioQueue::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    chunks_.clear();
    done_ = false;
}

// ---------------------------------------------------------------------------
// AudioCapture

AudioCapture::AudioCapture(AudioSource source, std::wstring deviceId, std::shared_ptr<AudioMonitor> monitor,
                           AudioQueue* queue, RecordedAudio* track)
    : source_(source), deviceId_(std::move(deviceId)), monitor_(std::move(monitor)), queue_(queue), track_(track) {}

AudioCapture::~AudioCapture() {
    stop();
}

void AudioCapture::setError(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(errorMutex_);
    error_ = text;
}

std::wstring AudioCapture::lastError() const {
    std::lock_guard<std::mutex> lock(errorMutex_);
    return error_;
}

bool AudioCapture::start(std::wstring& error) {
    if (thread_.joinable()) {
        error = L"Capture is already running";
        return false;
    }
    error_.clear();
    initOk_.store(false);
    failed_.store(false);
    running_.store(false);

    readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!readyEvent_ || !stopEvent_) {
        if (readyEvent_) CloseHandle(readyEvent_);
        if (stopEvent_) CloseHandle(stopEvent_);
        readyEvent_ = stopEvent_ = nullptr;
        error = L"Could not create system events";
        return false;
    }

    thread_ = std::thread(&AudioCapture::threadMain, this);
    DWORD wait = WaitForSingleObject(readyEvent_, 6000);
    if (wait != WAIT_OBJECT_0 || !initOk_.load()) {
        std::wstring detail = lastError();
        if (wait != WAIT_OBJECT_0) {
            detail = L"Could not start audio capture (timeout)";
            setError(detail);
        }
        SetEvent(stopEvent_);
        if (thread_.joinable()) thread_.join();
        if (readyEvent_) CloseHandle(readyEvent_);
        if (stopEvent_) CloseHandle(stopEvent_);
        readyEvent_ = stopEvent_ = nullptr;
        error = detail.empty() ? L"Could not open audio device" : detail;
        return false;
    }
    return true;
}

void AudioCapture::stop() {
    if (stopEvent_) SetEvent(stopEvent_);
    if (thread_.joinable()) thread_.join();
    if (readyEvent_) {
        CloseHandle(readyEvent_);
        readyEvent_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    running_.store(false);
}

void AudioCapture::threadMain() {
    ComInit com;
    HRESULT hr = S_OK;

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    WAVEFORMATEX* mixFormat = nullptr;
    HANDLE audioEvent = nullptr;

    auto cleanup = [&]() {
        if (audioEvent) {
            CloseHandle(audioEvent);
            audioEvent = nullptr;
        }
        if (mixFormat) {
            CoTaskMemFree(mixFormat);
            mixFormat = nullptr;
        }
        releaseCom(capture);
        releaseCom(client);
        releaseCom(device);
        releaseCom(enumerator);
    };

    auto fail = [&](const std::wstring& what, HRESULT code) {
        if (!failed_.load()) setError(formatHr(what.c_str(), code));
        failed_.store(true);
    };

    EDataFlow flow = source_ == AudioSource::Microphone ? eCapture : eRender;

    do {
        hr = CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                              IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator));
        if (FAILED(hr) || !enumerator) {
            fail(source_ == AudioSource::Microphone ? L"Audio subsystem is unavailable" : L"Audio subsystem is unavailable", hr);
            break;
        }

        bool opened = false;
        if (!deviceId_.empty()) {
            hr = enumerator->GetDevice(deviceId_.c_str(), &device);
            opened = SUCCEEDED(hr) && device;
            if (!opened) releaseCom(device);
        }
        if (!opened) {
            hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device);
            if (FAILED(hr) || !device) {
                if (source_ == AudioSource::Microphone) {
                    setError(L"No microphone found. Connect a microphone or choose another device.");
                } else {
                    setError(L"No playback device found. Enable audio or choose another device.");
                }
                failed_.store(true);
                break;
            }
        }
        // Re-resolve the real endpoint if a default device was opened.
        hr = device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
        if (FAILED(hr) || !client) {
            fail(L"Could not open audio device", hr);
            break;
        }
        hr = client->GetMixFormat(&mixFormat);
        if (FAILED(hr) || !mixFormat) {
            fail(L"Could not determine the device format", hr);
            break;
        }

        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        if (source_ == AudioSource::System) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        // Shared-mode event-driven capture. Loopback works with event callbacks on Windows 10;
        // the capture loop also drains on timeout, so it still works if an event is missed.
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, mixFormat, nullptr);
        if (FAILED(hr)) {
            // Some drivers require a non-zero shared buffer duration.
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, mixFormat, nullptr);
        }
        if (FAILED(hr)) {
            fail(source_ == AudioSource::Microphone ? L"Could not open the microphone" : L"Could not capture system audio", hr);
            break;
        }

        audioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!audioEvent) {
            setError(L"Could not create capture event");
            failed_.store(true);
            break;
        }
        hr = client->SetEventHandle(audioEvent);
        if (FAILED(hr)) {
            fail(L"Could not configure capture event", hr);
            break;
        }
        hr = client->GetService(IID_IAudioCaptureClient, reinterpret_cast<void**>(&capture));
        if (FAILED(hr) || !capture) {
            fail(L"Could not get the capture stream", hr);
            break;
        }
        hr = client->Start();
        if (FAILED(hr)) {
            fail(L"Could not start audio capture", hr);
            break;
        }
    } while (false);

    if (failed_.load() || !client || !capture || !mixFormat) {
        cleanup();
        SetEvent(readyEvent_);
        return;
    }

    // Determine sample format.
    bool isFloat = false;
    bool isPcm = false;
    if (mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        isFloat = true;
    } else if (mixFormat->wFormatTag == WAVE_FORMAT_PCM) {
        isPcm = true;
    } else if (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFormat->cbSize >= 22) {
        auto* ex = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mixFormat);
        isFloat = IsEqualGUID(ex->SubFormat, kSubtypeIeeeFloat) != 0;
        isPcm = IsEqualGUID(ex->SubFormat, kSubtypePcm) != 0;
    }
    const WORD bits = mixFormat->wBitsPerSample;
    const WORD channels = std::max<WORD>(1, mixFormat->nChannels);
    const WORD blockAlign = mixFormat->nBlockAlign;
    const DWORD sampleRate = mixFormat->nSamplesPerSec;
    const bool formatSupported = channels <= 8 && blockAlign > 0 &&
                                 ((isFloat && (bits == 32 || bits == 64)) ||
                                  (isPcm && (bits == 8 || bits == 16 || bits == 24 || bits == 32)));
    if (!formatSupported) {
        wchar_t msg[160];
        swprintf(msg, 160, L"Unsupported device format: %u channels, %u bits, tag %u", channels, bits,
                 mixFormat->wFormatTag);
        setError(msg);
        failed_.store(true);
        cleanup();
        SetEvent(readyEvent_);
        return;
    }

    SincResampler resampler(static_cast<int>(sampleRate), 16000);
    std::vector<float> mono;
    std::vector<float> out;
    const unsigned bytesPerSample = bits / 8;
    const unsigned channelStride = bytesPerSample;

    auto readChannel = [&](const BYTE* p) -> float {
        if (isFloat) {
            if (bits == 32) {
                float v;
                memcpy(&v, p, sizeof(v));
                return v;
            }
            double dv;
            memcpy(&dv, p, sizeof(dv));
            return static_cast<float>(dv);
        }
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
    };

    auto updateLevel = [&](float rms) {
        if (!monitor_) return;
        float target = std::clamp(rms * 6.0f, 0.0f, 1.0f);
        float prev = monitor_->level.load(std::memory_order_relaxed);
        float cur = target > prev ? prev + (target - prev) * 0.65f : prev * 0.72f + target * 0.28f;
        monitor_->level.store(std::clamp(cur, 0.0f, 1.0f), std::memory_order_relaxed);
        monitor_->peak.store(std::clamp(rms * 8.0f, 0.0f, 1.0f), std::memory_order_relaxed);
    };

    auto emitMono = [&](bool silence) {
        if (mono.empty() || !queue_) return;
        resampler.process(mono.data(), mono.size(), out);
        if (!out.empty()) {
            if (track_) track_->append(out.data(), out.size());
            queue_->push(out.data(), out.size());
        }
        if (silence) updateLevel(0.0f);
    };

    auto feedSilenceFrames = [&](size_t frames) {
        if (frames == 0) return;
        mono.assign(frames, 0.0f);
        emitMono(true);
    };

    auto processPacket = [&](const BYTE* data, UINT32 frames, DWORD packetFlags) {
        if (frames == 0) return;
        if (!data || (packetFlags & AUDCLNT_BUFFERFLAGS_SILENT)) {
            feedSilenceFrames(frames);
            return;
        }
        mono.resize(frames);
        double sumSq = 0.0;
        for (UINT32 i = 0; i < frames; ++i) {
            const BYTE* base = data + static_cast<size_t>(i) * blockAlign;
            float sum = 0.0f;
            for (WORD ch = 0; ch < channels; ++ch) {
                sum += readChannel(base + ch * channelStride);
            }
            float v = sum / static_cast<float>(channels);
            v = std::clamp(v, -1.0f, 1.0f);
            mono[i] = v;
            sumSq += static_cast<double>(v) * v;
        }
        float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(frames)));
        resampler.process(mono.data(), mono.size(), out);
        if (!out.empty()) {
            if (track_) track_->append(out.data(), out.size());
            if (queue_) queue_->push(out.data(), out.size());
        }
        updateLevel(rms);
    };

    running_.store(true);
    initOk_.store(true);
    SetEvent(readyEvent_);

    HANDLE handles[2] = {stopEvent_, audioEvent};
    bool stopped = false;
    while (!stopped) {
        DWORD wr = WaitForMultipleObjects(2, handles, FALSE, 20);
        if (wr == WAIT_OBJECT_0) break;  // stop requested

        bool gotPacket = false;
        for (;;) {
            UINT32 next = 0;
            hr = capture->GetNextPacketSize(&next);
            if (FAILED(hr)) {
                fail(L"Audio read error", hr);
                stopped = true;
                break;
            }
            if (next == 0) break;
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                fail(L"Audio read error", hr);
                stopped = true;
                break;
            }
            gotPacket = true;
            processPacket(data, frames, flags);
            hr = capture->ReleaseBuffer(frames);
            if (FAILED(hr)) {
                fail(L"Audio read error", hr);
                stopped = true;
                break;
            }
        }

        // Loopback capture produces no packets while the endpoint is idle. Feed wall-clock
        // silence so tinyasr still sees pauses and finishes sentences in real time.
        if (!stopped && !gotPacket && wr == WAIT_TIMEOUT && source_ == AudioSource::System) {
            feedSilenceFrames(std::max<size_t>(1, sampleRate / 50));  // 20 ms
        }
    }

    if (!failed_.load()) {
        client->Stop();
    }
    if (failed_.load()) {
        if (queue_) queue_->finish();
    }
    running_.store(false);
    cleanup();
}

}  // namespace tiny

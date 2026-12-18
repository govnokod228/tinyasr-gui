#pragma once

#include "common.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tiny {

enum class AudioSource { Microphone = 0, System = 1 };
enum class SourceMode { Microphone = 0, System = 1, Dialogue = 2 };

const wchar_t* sourceTitle(AudioSource source);
const wchar_t* sourceModeTitle(SourceMode mode);

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

const wchar_t* sourceTitle(AudioSource source);

// Lists active capture (microphone) or render (system audio) endpoints.
std::vector<AudioDeviceInfo> enumerateAudioDevices(AudioSource source);
// Friendly name of the default endpoint, or empty when none exists.
std::wstring defaultAudioDeviceName(AudioSource source);

// Live input level shared between the capture thread and the UI.
struct AudioMonitor {
    std::atomic<float> level{0.0f};  // smoothed, 0..1
    std::atomic<float> peak{0.0f};   // recent peak, 0..1
};

// Thread-safe 16 kHz mono PCM16 buffer holding the captured microphone / system audio
// track for the "save audio" feature.
class RecordedAudio {
public:
    void clear();
    void append(const float* samples, size_t count);
    size_t sampleCount() const;
    double seconds() const;
    std::vector<int16_t> snapshot() const;

private:
    mutable std::mutex mutex_;
    std::vector<int16_t> samples_;
};

// Thread-safe queue of 16 kHz mono float chunks.
class AudioQueue {
public:
    void push(const float* samples, size_t count);
    void push(std::vector<float>&& chunk);
    void finish();
    bool pop(std::vector<float>& out, size_t maxSamples);
    bool finished() const;
    void reset();

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::vector<float>> chunks_;
    bool done_ = false;
};

// WASAPI capture: microphone (capture endpoint) or desktop audio (loopback of a render
// endpoint), converted to 16 kHz mono float and pushed into an AudioQueue.
class AudioCapture {
public:
    AudioCapture(AudioSource source, std::wstring deviceId, std::shared_ptr<AudioMonitor> monitor, AudioQueue* queue,
                 RecordedAudio* track = nullptr);
    ~AudioCapture();

    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    // Starts the capture thread and waits for WASAPI initialization.
    bool start(std::wstring& error);
    // Signals the thread and joins it. Safe to call more than once.
    void stop();

    bool running() const { return running_.load(); }
    bool failed() const { return failed_.load(); }
    std::wstring lastError() const;

private:
    AudioSource source_;
    std::wstring deviceId_;
    std::shared_ptr<AudioMonitor> monitor_;
    AudioQueue* queue_ = nullptr;
    RecordedAudio* track_ = nullptr;

    std::thread thread_;
    HANDLE readyEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> initOk_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> failed_{false};
    mutable std::mutex errorMutex_;
    std::wstring error_;

    void threadMain();
    void setError(const std::wstring& text);
};

}  // namespace tiny

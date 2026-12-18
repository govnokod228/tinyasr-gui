#pragma once

#include "asr_events.h"
#include "audio_capture.h"

#include "tinyasr.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tiny {

struct ModelsDeleter {
    void operator()(tinyasr_models* models) const noexcept {
        if (models) tinyasr_free(models);
    }
};
using ModelsPtr = std::shared_ptr<tinyasr_models>;

struct ModelLoadResult {
    ModelsPtr models;
    std::wstring error;
};

// Recommended worker thread count for tinyasr's built-in pool.
uint32_t recommendedThreads();
// Reads the model, Silero VAD and the optional paragraph model and builds a tinyasr models object.
ModelLoadResult loadTinyAsrModel(const std::wstring& modelsDir, const std::wstring& modelFile, uint32_t threads);

// Non-realtime full-context transcription of an already decoded 16 kHz mono recording.
struct OfflineTranscribeResult {
    std::wstring text;
    std::wstring detectedLang;
    size_t words = 0;
    std::wstring error;
    bool canceled = false;
};

OfflineTranscribeResult transcribePcmOffline(const ModelsPtr& models, const std::vector<float>& pcm,
                                             const std::string& langsArgUtf8, uint32_t beam,
                                             const std::atomic<bool>* cancel,
                                             const std::function<void(float)>* onProgress = nullptr);

// One live-recognition session: WASAPI capture -> queue -> worker thread -> tinyasr session.
// Callbacks are invoked on the worker thread.
class LiveRecorder {
public:
    using EventsFn = std::function<void(std::vector<AsrEvent>&&)>;
    using DoneFn = std::function<void(std::wstring error)>;

    LiveRecorder();
    ~LiveRecorder();

    LiveRecorder(const LiveRecorder&) = delete;
    LiveRecorder& operator=(const LiveRecorder&) = delete;

    bool start(const ModelsPtr& models, const std::string& fixedLangUtf8, uint32_t beam, AudioSource source,
               const std::wstring& deviceId, EventsFn onEvents, DoneFn onDone, std::wstring& error);
    // Stops capture (joins its thread), then lets the worker drain audio and finish the session.
    void stopAsync();
    // Stops everything and waits for the worker. When silent is true no callbacks are invoked.
    void stopAndWait(bool silent);
    bool active() const { return active_.load(); }
    std::shared_ptr<AudioMonitor> monitor() const { return monitor_; }
    // The captured 16 kHz audio of this recording (available after start()).
    std::shared_ptr<RecordedAudio> track() const { return track_; }

private:
    std::shared_ptr<AudioQueue> queue_;
    std::shared_ptr<AudioMonitor> monitor_;
    std::shared_ptr<RecordedAudio> track_;
    std::unique_ptr<AudioCapture> capture_;
    std::thread worker_;
    EventsFn onEvents_;
    DoneFn onDone_;
    std::atomic<bool> active_{false};
    std::atomic<bool> alive_{true};
    bool workerStarted_ = false;

    void workerMain(ModelsPtr models, std::string fixedLangUtf8, uint32_t beam);
    void emitJson(const char* json);
};

}  // namespace tiny

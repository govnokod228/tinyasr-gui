#include "engine.h"

#include "common.h"
#include "transcript.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace tiny {

namespace {

bool readFileBytes(const std::wstring& path, std::vector<uint8_t>& out) {
    std::ifstream file(std::filesystem::path(path), std::ios::binary | std::ios::ate);
    if (!file) return false;
    std::streamoff size = file.tellg();
    if (size <= 0) return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    return static_cast<bool>(file.read(reinterpret_cast<char*>(out.data()), size));
}

double monotonicSeconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
}

}  // namespace

uint32_t recommendedThreads() {
    unsigned hc = std::thread::hardware_concurrency();
    if (hc == 0) hc = 2;
    return std::clamp(hc, 1u, 4u);
}

ModelLoadResult loadTinyAsrModel(const std::wstring& modelsDir, const std::wstring& modelFile, uint32_t threads) {
    ModelLoadResult result;
    const std::wstring modelPath = modelsDir + L"\\" + modelFile;
    const std::wstring vadPath = modelsDir + L"\\silero_vad.onnx";
    const std::wstring paraPath = modelsDir + L"\\tinypar.tpar";

    if (!fileExists(modelPath)) {
        result.error = L"Model file not found: " + modelFile;
        return result;
    }
    if (!fileExists(vadPath)) {
        result.error = L"silero_vad.onnx was not found in the models folder";
        return result;
    }

    std::vector<uint8_t> asrBytes, vadBytes, paraBytes;
    if (!readFileBytes(modelPath, asrBytes)) {
        result.error = L"Could not read model file: " + modelFile;
        return result;
    }
    if (!readFileBytes(vadPath, vadBytes)) {
        result.error = L"Could not read silero_vad.onnx";
        return result;
    }
    bool havePara = fileExists(paraPath) && readFileBytes(paraPath, paraBytes) && !paraBytes.empty();

    char err[512] = {0};
    tinyasr_models* raw = tinyasr_load(asrBytes.data(), asrBytes.size(), vadBytes.data(), vadBytes.size(), err, sizeof(err));
    if (!raw) {
        std::wstring reason = utf8ToWide(err);
        result.error = L"Could not load model " + modelFile + (reason.empty() ? L"" : L": " + reason);
        return result;
    }
    ModelsPtr models(raw, ModelsDeleter{});

    if (havePara) {
        char perr[256] = {0};
        if (!tinyasr_set_para(raw, paraBytes.data(), paraBytes.size(), perr, sizeof(perr))) {
            // Paragraph formatting is optional; keep working without it.
        }
    }
    tinyasr_set_threads(raw, threads ? threads : 1);
    result.models = std::move(models);
    return result;
}

OfflineTranscribeResult transcribePcmOffline(const ModelsPtr& models, const std::vector<float>& pcm,
                                             const std::string& langsArgUtf8, uint32_t beam,
                                             const std::atomic<bool>* cancel,
                                             const std::function<void(float)>* onProgress) {
    OfflineTranscribeResult result;
    if (!models) {
        result.error = L"Recognition model is not loaded";
        return result;
    }
    if (pcm.empty()) {
        result.error = L"The audio file contains no sound";
        return result;
    }
    if (cancel && cancel->load()) {
        result.canceled = true;
        return result;
    }
    tinyasr_file* file = tinyasr_file_new(models.get(), pcm.data(), pcm.size(),
                                          langsArgUtf8.empty() ? nullptr : langsArgUtf8.c_str(), beam);
    if (!file) {
        result.error = L"Could not create a transcription task";
        return result;
    }
    std::wstring text;
    double lastEnd = -1000.0;
    size_t paragraphChars = 0;
    bool firstPiece = true;
    for (;;) {
        if (cancel && cancel->load()) {
            result.canceled = true;
            break;
        }
        const char* piece = tinyasr_file_next(file);
        if (onProgress) {
            float pr = tinyasr_file_progress(file);
            if (pr >= 0.0f) (*onProgress)(std::clamp(pr, 0.0f, 0.999f));
        }
        if (!piece) break;
        auto words = parseWordArray(piece);
        if (words.empty()) continue;
        std::wstring part = formatAsrWords(words);
        if (part.empty()) continue;
        double start = 0.0, end = 0.0;
        bool firstWord = true;
        for (const auto& w : words) {
            if (w.text == L"\n" || w.text == L"\n\n" || w.text == L"\r\n") continue;
            if (firstWord) {
                start = w.start;
                firstWord = false;
            }
            end = std::max(end, w.end);
        }
        if (firstPiece) {
            text = part;
            firstPiece = false;
            paragraphChars = part.size();
        } else if (start - lastEnd > 1.8 || paragraphChars > 320) {
            text += L"\n\n";
            text += part;
            paragraphChars = part.size();
        } else {
            text += L' ';
            text += part;
            paragraphChars += 1 + part.size();
        }
        lastEnd = end;
    }
    if (!result.canceled) {
        const char* lang = tinyasr_file_lang(file);
        if (lang) result.detectedLang = utf8ToWide(lang);
        result.text = text;
        result.words = countTextWords(text);
        if (onProgress) (*onProgress)(1.0f);
    }
    tinyasr_file_free(file);
    return result;
}

LiveRecorder::LiveRecorder() = default;

LiveRecorder::~LiveRecorder() {
    stopAndWait(true);
}

bool LiveRecorder::start(const ModelsPtr& models, const std::string& fixedLangUtf8, uint32_t beam, AudioSource source,
                         const std::wstring& deviceId, EventsFn onEvents, DoneFn onDone, std::wstring& error) {
    if (!models) {
        error = L"Recognition model is not loaded";
        return false;
    }
    if (worker_.joinable() || active_.load()) {
        error = L"Recording is already running";
        return false;
    }
    queue_ = std::make_shared<AudioQueue>();
    monitor_ = std::make_shared<AudioMonitor>();
    track_ = std::make_shared<RecordedAudio>();
    onEvents_ = std::move(onEvents);
    onDone_ = std::move(onDone);
    alive_.store(true);

    capture_ = std::make_unique<AudioCapture>(source, deviceId, monitor_, queue_.get(), track_.get());
    if (!capture_->start(error)) {
        capture_.reset();
        queue_.reset();
        monitor_.reset();
        track_.reset();
        error = L"Could not start capture: " + error;
        return false;
    }

    active_.store(true);
    workerStarted_ = true;
    worker_ = std::thread(&LiveRecorder::workerMain, this, models, fixedLangUtf8, beam);
    return true;
}

void LiveRecorder::stopAsync() {
    if (capture_) capture_->stop();
    if (queue_) queue_->finish();
}

void LiveRecorder::stopAndWait(bool silent) {
    if (silent) alive_.store(false);
    stopAsync();
    if (worker_.joinable()) worker_.join();
    if (capture_) {
        capture_->stop();
        capture_.reset();
    }
    active_.store(false);
}

void LiveRecorder::emitJson(const char* json) {
    if (!alive_.load() || !json) return;
    auto events = parseAsrEvents(json);
    if (!events.empty() && onEvents_) onEvents_(std::move(events));
}

void LiveRecorder::workerMain(ModelsPtr models, std::string fixedLangUtf8, uint32_t beam) {
    const char* langsArg = fixedLangUtf8.empty() ? nullptr : fixedLangUtf8.c_str();
    const char* startLang = fixedLangUtf8.empty() ? nullptr : fixedLangUtf8.c_str();
    tinyasr_session* session = tinyasr_session_new(models.get(), langsArg, startLang, &monotonicSeconds, beam, 0);
    if (!session) {
        active_.store(false);
        if (alive_.load() && onDone_) onDone_(L"Could not create recognition session");
        return;
    }

    std::vector<float> chunk;
    while (queue_->pop(chunk, 2048)) {
        const char* json = tinyasr_session_push(session, chunk.data(), chunk.size());
        emitJson(json);
    }
    const char* finalJson = tinyasr_session_finish(session);
    emitJson(finalJson);
    tinyasr_session_free(session);

    std::wstring err;
    if (capture_ && capture_->failed()) {
        err = capture_->lastError();
        if (err.empty()) err = L"Audio capture was interrupted";
    }
    active_.store(false);
    if (alive_.load() && onDone_) onDone_(err);
}

}  // namespace tiny

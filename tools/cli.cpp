// tinyasr-cli: console companion for TinyASR Transcriber.
// File transcription, audio import (Media Foundation), simulated live feeding,
// live capture (microphone / system / dialogue), WAV saving and self-tests.

#include "audio_decode.h"
#include "catalog.h"
#include "common.h"
#include "engine.h"
#include "resampler.h"
#include "transcript.h"
#include "wav.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace tiny;

namespace {

void writeOut(const std::wstring& text, bool err = false) {
    HANDLE h = GetStdHandle(err ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        DWORD written = 0;
        WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    } else if (h && h != INVALID_HANDLE_VALUE) {
        std::string utf8 = wideToUtf8(text);
        DWORD written = 0;
        WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
}

void out(const std::wstring& text) {
    writeOut(text, false);
}

void err(const std::wstring& text) {
    writeOut(text, true);
}

void usage() {
    out(L"TinyASR CLI — console companion of the TinyASR Transcriber app\n"
        L"\n"
        L"Usage:\n"
        L"  tinyasr-cli [options] <file.wav>\n"
        L"  tinyasr-cli --import [options] <audiofile>\n"
        L"  tinyasr-cli --system <seconds> [--lang ru] [--verbose] [--save-audio out.wav]\n"
        L"  tinyasr-cli --mic <seconds> [--lang ru] [--verbose] [--save-audio out.wav]\n"
        L"  tinyasr-cli --dialogue <seconds> [--lang ru] [--verbose] [--save-audio out.wav]\n"
        L"  tinyasr-cli --list-langs | --check-catalog | --self-test\n"
        L"\n"
        L"Options:\n"
        L"  --lang <code|auto>  Recognition language (default: ru for files, all with --model)\n"
        L"  --model <file>      Model file .tzf from the models folder (e.g. en-ru-uk.tzf)\n"
        L"  --models <folder>   Models folder (default: models next to the program)\n"
        L"  --beam <N>          Beam width (default 4; 1 = fastest)\n"
        L"  --threads <N>       tinyasr worker threads (default 1..4 by CPU cores)\n"
        L"  --import            Decode an audio file (WAV, MP3, M4A, FLAC, WMA…) and transcribe it\n"
        L"                      with the full-context pass (non-realtime)\n"
        L"  --live              Feed a WAV through the streaming session in real time\n"
        L"  --fast-live         Feed a WAV through the streaming session with no delays (stress test)\n"
        L"  --save-audio <wav>  Save the captured track (for --mic / --system / --dialogue)\n"
        L"                      Dialogue WAV is stereo: left = microphone, right = system audio\n"
        L"  --verbose           Print intermediate recognition events\n"
        L"  --quiet             Print only the final text\n"
        L"  --self-test         Run built-in checks (dialogue, resampler, WAV writer)\n"
        L"\n"
        L"Exit codes: 0 — success, 1 — error, 2 — invalid arguments.\n");
}

bool checkCatalog(const std::wstring& modelsDir) {
    const auto& cat = languageCatalog();
    std::map<std::wstring, std::vector<int>> byModel;
    for (size_t i = 0; i < cat.size(); ++i) {
        if (cat[i].isAuto) continue;
        byModel[cat[i].modelFile].push_back(static_cast<int>(i));
    }
    std::vector<uint8_t> vad;
    {
        std::ifstream f(std::filesystem::path(modelsDir + L"\\silero_vad.onnx"), std::ios::binary | std::ios::ate);
        if (!f) {
            err(L"Missing file: " + modelsDir + L"\\silero_vad.onnx\n");
            return false;
        }
        auto sz = f.tellg();
        f.seekg(0);
        vad.resize(static_cast<size_t>(sz));
        f.read(reinterpret_cast<char*>(vad.data()), sz);
    }
    bool ok = true;
    for (const auto& [modelFile, indices] : byModel) {
        std::wstring path = modelsDir + L"\\" + modelFile;
        std::ifstream f(std::filesystem::path(path), std::ios::binary | std::ios::ate);
        if (!f) {
            err(L"Missing model file: " + modelFile + L"\n");
            ok = false;
            continue;
        }
        auto sz = f.tellg();
        f.seekg(0);
        std::vector<uint8_t> asr(static_cast<size_t>(sz));
        f.read(reinterpret_cast<char*>(asr.data()), sz);
        char ebuf[512] = {0};
        tinyasr_models* m = tinyasr_load(asr.data(), asr.size(), vad.data(), vad.size(), ebuf, sizeof(ebuf));
        if (!m) {
            err(L"Failed to load " + modelFile + L": " + utf8ToWide(ebuf) + L"\n");
            ok = false;
            continue;
        }
        std::set<std::wstring> actual;
        uint32_t n = tinyasr_lang_count(m);
        for (uint32_t i = 0; i < n; ++i) actual.insert(lowerWide(utf8ToWide(tinyasr_lang(m, i))));
        for (int idx : indices) {
            std::wstring code = lowerWide(utf8ToWide(cat[static_cast<size_t>(idx)].code));
            if (!actual.count(code)) {
                err(L"Model " + modelFile + L" does not contain code " + utf8ToWide(cat[static_cast<size_t>(idx)].code) + L"\n");
                ok = false;
            }
        }
        out(modelFile + L": " + std::to_wstring(n) + L" languages, catalog verified\n");
        tinyasr_free(m);
    }
    out(ok ? L"Catalog matches all models.\n" : L"Catalog and models do not match!\n");
    return ok;
}

struct Options {
    std::wstring wav;
    std::wstring modelsDir;
    std::wstring modelFile;
    std::wstring lang = L"ru";
    std::wstring saveAudio;
    bool langSet = false;
    bool modelSet = false;
    uint32_t beam = 4;
    uint32_t threads = 0;
    bool live = false;
    bool fastLive = false;
    bool verbose = false;
    bool quiet = false;
    bool listLangs = false;
    bool check = false;
    bool selfTest = false;
    bool importMode = false;
    double captureSeconds = 0.0;
    int captureMode = 0;  // 0 = system, 1 = microphone, 2 = dialogue
};

bool resolveLanguage(const Options& o, LanguageEntry& entry, std::wstring& error) {
    const auto& cat = languageCatalog();
    if (o.langSet) {
        std::wstring l = lowerWide(o.lang);
        if (l == L"auto") {
            entry = cat[0];
            return true;
        }
        int idx = findCatalogIndexByCode(o.lang);
        if (idx < 0) {
            error = L"Unknown language code: " + o.lang + L" (see --list-langs)";
            return false;
        }
        entry = cat[static_cast<size_t>(idx)];
        return true;
    }
    if (o.modelSet) {
        entry = LanguageEntry{};
        entry.isAuto = true;
        entry.code.clear();
        entry.modelFile = o.modelFile;
        entry.nativeName = L"Auto";
        return true;
    }
    int idx = findCatalogIndexByCode(L"ru");
    if (idx < 0) idx = 0;
    entry = cat[static_cast<size_t>(idx)];
    return true;
}

std::vector<std::wstring> allModelCodes(const ModelsPtr& models) {
    std::vector<std::wstring> codes;
    uint32_t n = tinyasr_lang_count(models.get());
    for (uint32_t i = 0; i < n; ++i) codes.push_back(utf8ToWide(tinyasr_lang(models.get(), i)));
    return codes;
}

// ---------------------------------------------------------------------------
// File transcription (WAV, streaming or full-context)

int runFile(const Options& o) {
    LanguageEntry entry;
    std::wstring error;
    if (!resolveLanguage(o, entry, error)) {
        err(error + L"\n");
        return 2;
    }
    const std::wstring modelFile = o.modelSet ? o.modelFile : entry.modelFile;
    const uint32_t threads = o.threads ? o.threads : recommendedThreads();

    std::vector<float> audio;
    if (!loadWav16kMono(o.wav, audio, error)) {
        err(error + L"\n");
        return 1;
    }
    auto tLoadAudio = std::chrono::steady_clock::now();
    ModelLoadResult loaded = loadTinyAsrModel(o.modelsDir, modelFile, threads);
    if (!loaded.models) {
        err(loaded.error + L"\n");
        return 1;
    }
    auto tLoadModel = std::chrono::steady_clock::now();
    const double duration = static_cast<double>(audio.size()) / 16000.0;
    const std::string codeUtf8 = entry.code;
    std::string langsArg = codeUtf8;
    if (entry.isAuto) {
        auto codes = allModelCodes(loaded.models);
        langsArg.clear();
        for (size_t i = 0; i < codes.size(); ++i) {
            if (i) langsArg += ",";
            langsArg += wideToUtf8(codes[i]);
        }
    }

    if (!o.quiet) {
        out(L"File: " + o.wav + L"\n");
        wchar_t info[512];
        std::wstring langLabel = entry.code.empty() ? L"auto" : utf8ToWide(entry.code);
        swprintf(info, 512, L"Duration: %.2f s · model: %ls · language: %ls · beam: %u · threads: %u\n", duration,
                 modelFile.c_str(), langLabel.c_str(), o.beam, threads);
        out(info);
        double loadMs = std::chrono::duration<double, std::milli>(tLoadModel - tLoadAudio).count();
        swprintf(info, 512, L"Model loaded in %.0f ms\n", loadMs);
        out(info);
    }

    if (o.live || o.fastLive) {
        tinyasr_session* session = tinyasr_session_new(loaded.models.get(), langsArg.empty() ? nullptr : langsArg.c_str(),
                                                       codeUtf8.empty() ? nullptr : codeUtf8.c_str(), nullptr, o.beam, 0);
        if (!session) {
            err(L"Could not create session\n");
            return 1;
        }
        Transcript transcript;
        size_t chunks = (audio.size() + 319) / 320;
        for (size_t c = 0; c < chunks; ++c) {
            size_t start = c * 320;
            size_t len = std::min<size_t>(320, audio.size() - start);
            const char* json = tinyasr_session_push(session, audio.data() + start, len);
            auto events = parseAsrEvents(json);
            for (const auto& ev : events) {
                if (ev.type == AsrEventType::Commit) transcript.appendCommit(ev.words);
                else if (ev.type == AsrEventType::Partial) transcript.setPartial(ev.open, ev.tail);
                else if (ev.type == AsrEventType::Replace) transcript.replaceCurrentSession(ev.words);
            }
            if (o.live) {
                const auto target = tLoadModel + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                       std::chrono::duration<double>(static_cast<double>(start + len) / 16000.0));
                std::this_thread::sleep_until(target);
            }
        }
        const char* fin = tinyasr_session_finish(session);
        for (const auto& ev : parseAsrEvents(fin)) {
            if (ev.type == AsrEventType::Commit) transcript.appendCommit(ev.words);
            else if (ev.type == AsrEventType::Replace) transcript.replaceCurrentSession(ev.words);
            else if (ev.type == AsrEventType::Partial) transcript.setPartial(ev.open, ev.tail);
        }
        auto tEnd = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(tEnd - tLoadModel).count();
        tinyasr_session_free(session);
        DisplayTranscript disp = transcript.buildDisplay();
        std::wstring text = trimWide(disp.text);
        if (!o.quiet) {
            wchar_t info[256];
            swprintf(info, 256, L"Streaming mode%ls: %.2f s (RTF %.3f)\n",
                     o.live ? L" (real time)" : L" (no delays)", sec, duration > 0 ? sec / duration : 0.0);
            out(info);
        }
        out(text + L"\n");
        return text.empty() ? 2 : 0;
    }

    OfflineTranscribeResult res = transcribePcmOffline(loaded.models, audio, langsArg, o.beam, nullptr, nullptr);
    auto tEnd = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(tEnd - tLoadModel).count();
    if (!res.error.empty()) {
        err(res.error + L"\n");
        return 1;
    }
    std::wstring text = trimWide(res.text);
    if (!o.quiet) {
        wchar_t info[512];
        swprintf(info, 512, L"Transcribed in %.2f s (RTF %.3f) · language: %ls · words: %zu\n", sec,
                 duration > 0 ? sec / duration : 0.0, res.detectedLang.c_str(), res.words);
        out(info);
        out(L"Text:\n");
    }
    out(text + L"\n");
    return text.empty() ? 2 : 0;
}

// ---------------------------------------------------------------------------
// Audio import (any format supported by Media Foundation) + non-realtime ASR

int runImport(const Options& o) {
    LanguageEntry entry;
    std::wstring error;
    if (!resolveLanguage(o, entry, error)) {
        err(error + L"\n");
        return 2;
    }
    const std::wstring modelFile = o.modelSet ? o.modelFile : entry.modelFile;
    const uint32_t threads = o.threads ? o.threads : recommendedThreads();

    auto t0 = std::chrono::steady_clock::now();
    std::vector<float> audio;
    DecodeStatus st = decodeAudioFile16kMono(o.wav, audio, error, nullptr);
    if (st != DecodeStatus::Ok) {
        err((error.empty() ? L"Could not decode the audio file" : error) + L"\n");
        return 1;
    }
    auto tDecoded = std::chrono::steady_clock::now();
    ModelLoadResult loaded = loadTinyAsrModel(o.modelsDir, modelFile, threads);
    if (!loaded.models) {
        err(loaded.error + L"\n");
        return 1;
    }
    auto tLoaded = std::chrono::steady_clock::now();
    const double duration = static_cast<double>(audio.size()) / 16000.0;
    const std::string langsArg = entry.code;
    OfflineTranscribeResult res = transcribePcmOffline(loaded.models, audio, langsArg, o.beam, nullptr, nullptr);
    auto tEnd = std::chrono::steady_clock::now();
    if (!res.error.empty()) {
        err(res.error + L"\n");
        return 1;
    }
    double decodeMs = std::chrono::duration<double, std::milli>(tDecoded - t0).count();
    double loadMs = std::chrono::duration<double, std::milli>(tLoaded - tDecoded).count();
    double sec = std::chrono::duration<double>(tEnd - tLoaded).count();
    std::wstring text = trimWide(res.text);
    if (!o.quiet) {
        out(L"Import: " + o.wav + L"\n");
        wchar_t info[512];
        swprintf(info, 512, L"Duration: %.2f s · decoded in %.0f ms · model: %ls (%.0f ms) · language: %ls\n", duration,
                 decodeMs, modelFile.c_str(), loadMs, entry.code.empty() ? L"auto" : utf8ToWide(entry.code).c_str());
        out(info);
        swprintf(info, 512, L"Transcribed in %.2f s (RTF %.3f) · language: %ls · words: %zu\n", sec,
                 duration > 0 ? sec / duration : 0.0, res.detectedLang.c_str(), res.words);
        out(info);
        out(L"Text:\n");
    }
    out(text + L"\n");
    return text.empty() ? 2 : 0;
}

// ---------------------------------------------------------------------------
// Live capture: microphone / system

int runCapture(const Options& o) {
    LanguageEntry entry;
    std::wstring error;
    if (!resolveLanguage(o, entry, error)) {
        err(error + L"\n");
        return 2;
    }
    const std::wstring modelFile = o.modelSet ? o.modelFile : entry.modelFile;
    const uint32_t threads = o.threads ? o.threads : recommendedThreads();
    ModelLoadResult loaded = loadTinyAsrModel(o.modelsDir, modelFile, threads);
    if (!loaded.models) {
        err(loaded.error + L"\n");
        return 1;
    }
    const AudioSource source = o.captureMode == 1 ? AudioSource::Microphone : AudioSource::System;
    auto waitDevices = enumerateAudioDevices(source);
    if (!o.quiet) {
        std::wstring names;
        for (const auto& d : waitDevices) {
            if (!names.empty()) names += L"; ";
            names += d.name + (d.isDefault ? L" [default]" : L"");
        }
        out(std::wstring(L"Devices (") + (o.captureMode == 1 ? L"microphone" : L"system audio") + L"): " +
            (names.empty() ? L"none found" : names) + L"\n");
    }
    LiveRecorder recorder;
    Transcript transcript;
    std::atomic<bool> done{false};
    std::wstring doneError;
    auto t0 = std::chrono::steady_clock::now();
    bool started = recorder.start(
        loaded.models, entry.code, o.beam, source, L"",
        [&](std::vector<AsrEvent>&& events) {
            for (const auto& ev : events) {
                if (ev.type == AsrEventType::Commit) {
                    transcript.appendCommit(ev.words);
                    if (o.verbose) out(L"[commit]\n");
                } else if (ev.type == AsrEventType::Partial) {
                    transcript.setPartial(ev.open, ev.tail);
                    if (o.verbose && !ev.open.empty()) {
                        DisplayTranscript d = transcript.buildDisplay();
                        out(L"[partial] " + d.text.substr(d.committedLen) + L"\n");
                    }
                } else if (ev.type == AsrEventType::Replace) {
                    transcript.replaceCurrentSession(ev.words);
                }
            }
        },
        [&](std::wstring errText) {
            doneError = std::move(errText);
            done.store(true);
        },
        error);
    if (!started) {
        err(error + L"\n");
        return 1;
    }
    if (!o.quiet) out(L"Listening... press Ctrl+C to stop\n");
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(o.captureSeconds * 1000.0));
    while (std::chrono::steady_clock::now() < deadline && !done.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    recorder.stopAsync();
    while (!done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto track = recorder.track();
    recorder.stopAndWait(true);
    auto tEnd = std::chrono::steady_clock::now();
    if (!doneError.empty()) {
        err(L"Error: " + doneError + L"\n");
        return 1;
    }
    if (!o.saveAudio.empty()) {
        std::vector<int16_t> pcm = track ? track->snapshot() : std::vector<int16_t>{};
        std::wstring werr;
        if (!writeWavPcm16(o.saveAudio, pcm, nullptr, werr)) {
            err(L"Could not save audio: " + werr + L"\n");
            return 1;
        }
        if (!o.quiet) out(L"Audio saved: " + o.saveAudio + L" (" + std::to_wstring(pcm.size()) + L" samples)\n");
    }
    double sec = std::chrono::duration<double>(tEnd - t0).count();
    DisplayTranscript disp = transcript.buildDisplay();
    std::wstring text = trimWide(disp.text);
    if (!o.quiet) {
        wchar_t info[256];
        swprintf(info, 256, L"Captured %.1f s, words: %zu\n", sec, transcript.wordCount());
        out(info);
    }
    out(text + L"\n");
    return text.empty() ? 2 : 0;
}

// ---------------------------------------------------------------------------
// Live capture: dialogue (microphone = "You", system audio = "Other party")

int runDialogueCapture(const Options& o) {
    LanguageEntry entry;
    std::wstring error;
    if (!resolveLanguage(o, entry, error)) {
        err(error + L"\n");
        return 2;
    }
    const std::wstring modelFile = o.modelSet ? o.modelFile : entry.modelFile;
    const uint32_t threads = o.threads ? o.threads : recommendedThreads();
    ModelLoadResult loaded = loadTinyAsrModel(o.modelsDir, modelFile, threads);
    if (!loaded.models) {
        err(loaded.error + L"\n");
        return 1;
    }
    LiveRecorder micRec, sysRec;
    DialogueSession dialogue;
    std::atomic<int> pending{2};
    std::vector<std::wstring> errors(2);
    std::mutex errMutex;
    auto onEvent = [&](int ch) {
        return [&dialogue, ch](std::vector<AsrEvent>&& events) { dialogue.onEvents(ch, events); };
    };
    auto onDone = [&](int ch) {
        return [&](std::wstring e) {
            {
                std::lock_guard<std::mutex> lock(errMutex);
                if (!e.empty()) errors[static_cast<size_t>(ch)] = std::move(e);
            }
            pending.fetch_sub(1);
        };
    };
    auto t0 = std::chrono::steady_clock::now();
    if (!micRec.start(loaded.models, entry.code, o.beam, AudioSource::Microphone, L"", onEvent(0), onDone(0), error)) {
        err(L"Microphone: " + error + L"\n");
        return 1;
    }
    bool sysOk = sysRec.start(loaded.models, entry.code, o.beam, AudioSource::System, L"", onEvent(1), onDone(1), error);
    if (!sysOk) {
        micRec.stopAndWait(true);
        err(L"System audio: " + error + L"\n");
        return 1;
    }
    if (!o.quiet) out(L"Listening to dialogue (microphone = \"You\", system audio = \"Other party\")...\n");
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(o.captureSeconds * 1000.0));
    while (std::chrono::steady_clock::now() < deadline && pending.load() > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    micRec.stopAsync();
    sysRec.stopAsync();
    auto waitEnd = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (pending.load() > 0 && std::chrono::steady_clock::now() < waitEnd) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    auto micTrack = micRec.track();
    auto sysTrack = sysRec.track();
    micRec.stopAndWait(true);
    sysRec.stopAndWait(true);
    auto tEnd = std::chrono::steady_clock::now();
    if (!errors[0].empty() || !errors[1].empty()) {
        if (!errors[0].empty()) err(L"Microphone: " + errors[0] + L"\n");
        if (!errors[1].empty()) err(L"System audio: " + errors[1] + L"\n");
        return 1;
    }
    if (!o.saveAudio.empty()) {
        std::vector<int16_t> micPcm = micTrack ? micTrack->snapshot() : std::vector<int16_t>{};
        std::vector<int16_t> sysPcm = sysTrack ? sysTrack->snapshot() : std::vector<int16_t>{};
        if (micPcm.empty() && sysPcm.empty()) {
            err(L"No recorded audio\n");
            return 1;
        }
        if (micPcm.empty()) micPcm.assign(sysPcm.size(), 0);
        if (sysPcm.empty()) sysPcm.assign(micPcm.size(), 0);
        std::wstring werr;
        if (!writeWavPcm16(o.saveAudio, micPcm, &sysPcm, werr)) {
            err(L"Could not save audio: " + werr + L"\n");
            return 1;
        }
        if (!o.quiet) {
            out(L"Audio saved (stereo): " + o.saveAudio + L" (" +
                std::to_wstring(std::max(micPcm.size(), sysPcm.size())) + L" frames)\n");
        }
    }
    double sec = std::chrono::duration<double>(tEnd - t0).count();
    DialogueDisplay disp = dialogue.build(false);
    std::wstring text = trimWide(disp.text);
    if (!o.quiet) {
        wchar_t info[256];
        swprintf(info, 256, L"Dialogue %.1f s, words: %zu\n", sec, countTextWords(text));
        out(info);
    }
    out(text + L"\n");
    return text.empty() ? 2 : 0;
}

// ---------------------------------------------------------------------------
// Built-in self-tests

int runSelfTest() {
    int passed = 0, failed = 0;
    auto check = [&](const wchar_t* name, bool cond) {
        if (cond) {
            ++passed;
            out(std::wstring(L"  [OK]   ") + name + L"\n");
        } else {
            ++failed;
            out(std::wstring(L"  [FAIL] ") + name + L"\n");
        }
    };

    // 1. Word formatting helpers.
    {
        size_t openLen = 0;
        std::wstring partial = formatPartialPair({{L"Hello", 0, 0.2, false}}, {{L"wor", 0.2, 0.3, false}}, openLen);
        check(L"formatPartialPair joins open + tail", partial == L"Hello wor" && openLen == 5);
        check(L"countTextWords skips speaker labels",
              countTextWords(L"You: hello world\nOther party: how are you?") == 5);
    }

    // 2. Dialogue ordering, merging, labels and partial ranges.
    {
        DialogueSession d;
        auto evCommit = [](std::vector<AsrWord> words) {
            AsrEvent ev;
            ev.type = AsrEventType::Commit;
            ev.words = std::move(words);
            return ev;
        };
        d.onEvents(0, {evCommit({{L"Hello,", 0.2, 0.5, false}, {L"how", 0.6, 0.8, false}, {L"are", 0.8, 0.95, false},
                                 {L"you?", 0.95, 1.1, false}})});
        d.onEvents(1, {evCommit({{L"Hi!", 1.4, 1.8, false}, {L"All", 1.9, 2.1, false}, {L"good.", 2.1, 2.6, false}})});
        d.onEvents(0, {evCommit({{L"Great.", 2.8, 3.2, false}})});
        d.onEvents(0, {evCommit({{L"See", 3.3, 3.5, false}, {L"you.", 3.5, 3.9, false}})});
        AsrEvent partial;
        partial.type = AsrEventType::Partial;
        partial.open = {{L"Right", 4.0, 4.3, false}};
        partial.tail = {{L"now", 4.4, 4.6, false}};
        d.onEvents(1, {partial});
        DialogueDisplay built = d.build(true);
        const std::wstring expected =
            L"You: Hello, how are you?\n\nOther party: Hi! All good.\n\nYou: Great. See you.\n\nOther party: Right now";
        check(L"DialogueSession orders turns by time and merges same speaker", built.text == expected);
        check(L"DialogueSession committedLen excludes partials",
              built.committedLen < built.text.size() &&
                  built.text.substr(built.committedLen).find(L"Right now") != std::wstring::npos);
        bool hasMic = false, hasSys = false, hasOpen = false, hasTail = false;
        for (const auto& r : built.styles) {
            if (r.style == TextStyleLabelMic) hasMic = true;
            if (r.style == TextStyleLabelSys) hasSys = true;
            if (r.style == TextStylePartialOpen) hasOpen = true;
            if (r.style == TextStylePartialTail) hasTail = true;
        }
        check(L"DialogueSession emits label/partial style ranges", hasMic && hasSys && hasOpen && hasTail);
        DialogueDisplay committed = d.build(false);
        check(L"DialogueSession.build(false) omits partial text",
              committed.text.find(L"Right") == std::wstring::npos && committed.committedLen == committed.text.size());
        AsrEvent rep;
        rep.type = AsrEventType::Replace;
        rep.words = {{L"All", 0.0, 1.0, false}, {L"over", 1.0, 2.0, false}};
        d.onEvents(0, {rep});
        DialogueDisplay afterReplace = d.build(false);
        check(L"DialogueSession ignores tinypar Replace",
              afterReplace.text.find(L"Hello, how are you?") != std::wstring::npos &&
                  afterReplace.text.find(L"All over") == std::wstring::npos);
    }

    // 3. Resampler level/length sanity.
    {
        SincResampler rs(48000, 16000);
        std::vector<float> in(48000);
        for (size_t i = 0; i < in.size(); ++i)
            in[i] = std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
        std::vector<float> res;
        rs.process(in.data(), in.size(), res);
        std::vector<float> tail;
        rs.flush(tail);
        res.insert(res.end(), tail.begin(), tail.end());
        double sumSq = 0.0;
        for (float v : res) sumSq += v * v;
        const double rms = res.empty() ? 0.0 : std::sqrt(sumSq / static_cast<double>(res.size()));
        check(L"SincResampler 48k→16k keeps length and level",
              res.size() >= 15950 && res.size() <= 16060 && rms > 0.60 && rms < 0.80);
    }

    // 4. WAV writer.
    {
        wchar_t tmpDir[MAX_PATH];
        wchar_t tmpFile[MAX_PATH];
        GetTempPathW(MAX_PATH, tmpDir);
        if (GetTempFileNameW(tmpDir, L"tas", 0, tmpFile) != 0) {
            std::vector<int16_t> left(100, 1111);
            std::vector<int16_t> right(150, -2222);
            std::wstring werr;
            bool wrote = writeWavPcm16(tmpFile, left, &right, werr);
            bool headerOk = false;
            std::vector<float> monoCheck;
            std::wstring rerr;
            bool readable = loadWav16kMono(tmpFile, monoCheck, rerr);
            std::ifstream f(std::filesystem::path(tmpFile), std::ios::binary);
            std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(f)), {});
            if (bytes.size() == 44 + 150 * 4) {
                auto r16 = [&](size_t off) { return bytes[off] | (bytes[off + 1] << 8); };
                auto r32 = [&](size_t off) {
                    return bytes[off] | (bytes[off + 1] << 8) | (bytes[off + 2] << 16) | (bytes[off + 3] << 24);
                };
                headerOk = memcmp(bytes.data(), "RIFF", 4) == 0 && memcmp(bytes.data() + 8, "WAVE", 4) == 0 &&
                           r16(22) == 2 && r32(24) == 16000 && r16(34) == 16 && r32(40) == 150u * 4u;
            }
            check(L"writeWavPcm16 writes stereo 16 kHz PCM16 WAV", wrote && headerOk && readable && !monoCheck.empty());
            DeleteFileW(tmpFile);
        }
    }

    out(L"Passed: " + std::to_wstring(passed) + L", failed: " + std::to_wstring(failed) + L"\n");
    return failed == 0 ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    Options o;
    o.modelsDir = modelsDirectory();
    std::vector<std::wstring> positional;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto next = [&](const wchar_t* what) -> std::wstring {
            if (i + 1 >= argc) {
                err(std::wstring(L"Missing value for ") + what + L"\n");
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == L"--help" || a == L"-h" || a == L"/?") {
            usage();
            return 0;
        } else if (a == L"--lang") {
            o.lang = next(L"--lang");
            o.langSet = true;
        } else if (a == L"--model") {
            o.modelFile = next(L"--model");
            o.modelSet = true;
        } else if (a == L"--models") {
            o.modelsDir = next(L"--models");
        } else if (a == L"--beam") {
            o.beam = static_cast<uint32_t>(std::wcstoul(next(L"--beam").c_str(), nullptr, 10));
            if (o.beam < 1) o.beam = 1;
        } else if (a == L"--threads") {
            o.threads = static_cast<uint32_t>(std::wcstoul(next(L"--threads").c_str(), nullptr, 10));
        } else if (a == L"--live") {
            o.live = true;
        } else if (a == L"--fast-live") {
            o.fastLive = true;
        } else if (a == L"--import") {
            o.importMode = true;
        } else if (a == L"--save-audio") {
            o.saveAudio = next(L"--save-audio");
        } else if (a == L"--verbose") {
            o.verbose = true;
        } else if (a == L"--quiet") {
            o.quiet = true;
        } else if (a == L"--list-langs") {
            o.listLangs = true;
        } else if (a == L"--check-catalog") {
            o.check = true;
        } else if (a == L"--self-test") {
            o.selfTest = true;
        } else if (a == L"--system") {
            o.captureSeconds = std::wcstod(next(L"--system").c_str(), nullptr);
            o.captureMode = 0;
        } else if (a == L"--mic") {
            o.captureSeconds = std::wcstod(next(L"--mic").c_str(), nullptr);
            o.captureMode = 1;
        } else if (a == L"--dialogue") {
            o.captureSeconds = std::wcstod(next(L"--dialogue").c_str(), nullptr);
            o.captureMode = 2;
        } else if (!a.empty() && a[0] == L'-') {
            err(L"Unknown option: " + a + L"\n");
            return 2;
        } else {
            positional.push_back(a);
        }
    }

    if (o.listLangs) {
        for (const auto& e : languageCatalog()) {
            if (e.isAuto) continue;
            out(utf8ToWide(e.code) + L"\t" + e.nativeName + L"\t" + e.englishName + L"\t" + e.modelFile + L"\n");
        }
        return 0;
    }
    if (o.check) return checkCatalog(o.modelsDir) ? 0 : 1;
    if (o.selfTest) return runSelfTest();
    if (o.captureSeconds > 0.0) return o.captureMode == 2 ? runDialogueCapture(o) : runCapture(o);
    if (!positional.empty()) o.wav = positional[0];
    if (o.wav.empty()) {
        usage();
        return 2;
    }
    return o.importMode ? runImport(o) : runFile(o);
}

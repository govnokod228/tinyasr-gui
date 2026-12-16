#pragma once

#include "asr_events.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tiny {

struct TranscriptWord {
    std::wstring text;
    bool join = false;
    double start = 0.0;
    double end = 0.0;
};

// Visual styles used by the rich transcript layout.
enum TextStyle : int {
    TextStyleDefault = 0,
    TextStyleLabelMic = 1,     // "You:" in dialogue
    TextStyleLabelSys = 2,     // "Other party:" in dialogue
    TextStylePartialOpen = 3,  // re-decoded partial words
    TextStylePartialTail = 4,  // streaming tail words
};

struct TextStyleRange {
    size_t begin = 0;
    size_t end = 0;
    int style = TextStyleDefault;
};

struct DisplayTranscript {
    std::wstring text;
    size_t committedLen = 0;   // [0, committedLen) is final text
    size_t openBegin = 0;      // open (re-decoded) partial range
    size_t openEnd = 0;
    size_t tailEnd = 0;        // tail (streaming) partial range is [openEnd, tailEnd)
    size_t committedWords = 0;
    size_t partialWords = 0;
};

// Formats a list of recognized words using tinyasr's join rules.
std::wstring formatAsrWords(const std::vector<AsrWord>& words);
// Formats open + tail partial words; openLen receives the character length of the open part.
std::wstring formatPartialPair(const std::vector<AsrWord>& open, const std::vector<AsrWord>& tail, size_t& openLen);

// Speaker helpers for the dialogue mode.
std::wstring speakerLabel(int channel);  // 0 = "You", 1 = "Other party"
std::vector<TextStyleRange> detectSpeakerLabels(const std::wstring& text);
size_t countTextWords(const std::wstring& text);

// Accumulates words from several live recording sessions. Every session is stored as its
// own block, so a tinyasr "replace" event only rewrites the current session and never
// erases text produced earlier.
class Transcript {
public:
    Transcript();

    void beginSession();
    void appendCommit(const std::vector<AsrWord>& words);
    void replaceCurrentSession(const std::vector<AsrWord>& words);
    void setPartial(const std::vector<AsrWord>& open, const std::vector<AsrWord>& tail);
    void clear();

    bool empty() const;
    size_t wordCount() const;
    DisplayTranscript buildDisplay() const;
    std::wstring displayText() const;

private:
    struct Block {
        std::vector<TranscriptWord> words;
    };
    std::vector<Block> blocks_;
    std::vector<TranscriptWord> partialOpen_;
    std::vector<TranscriptWord> partialTail_;
};

// Live two-speaker dialogue (microphone + desktop audio). Each tinyasr "commit" becomes a
// turn tagged with its speaker; turns are interleaved by their audio start times.
struct DialogueTurn {
    int speaker = 0;
    double start = 0.0;
    double end = 0.0;
    uint64_t order = 0;
    std::wstring text;
};

struct DialogueDisplay {
    std::wstring text;
    size_t committedLen = 0;
    std::vector<TextStyleRange> styles;
};

class DialogueSession {
public:
    void clear();
    void onEvents(int channel, const std::vector<AsrEvent>& events);
    // Builds the formatted dialogue. Committed turns come first in audio-time order,
    // followed by the open partials of each speaker when includePartial is true.
    DialogueDisplay build(bool includePartial) const;
    bool hasContent() const;

private:
    std::array<std::vector<DialogueTurn>, 2> turns_;
    std::array<std::vector<AsrWord>, 2> partialOpen_;
    std::array<std::vector<AsrWord>, 2> partialTail_;
    uint64_t nextOrder_ = 0;
};

}  // namespace tiny

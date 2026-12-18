#pragma once

#include <string>
#include <vector>

namespace tiny {

struct AsrWord {
    std::wstring text;
    double start = 0.0;
    double end = 0.0;
    bool join = false;
};

enum class AsrEventType { Commit, Replace, Partial, Language, Eou };

struct AsrEvent {
    AsrEventType type = AsrEventType::Partial;
    std::vector<AsrWord> words;  // commit / replace
    std::vector<AsrWord> open;   // partial
    std::vector<AsrWord> tail;   // partial
    std::wstring lang;           // language
    double at = 0.0;             // eou
    double p = 0.0;              // eou
};

// Parses the JSON array returned by tinyasr_session_push / finish.
// Returns an empty vector for malformed or empty input.
std::vector<AsrEvent> parseAsrEvents(const char* json);

// Parses a JSON array of words as returned by tinyasr_file_next / tinyasr_file_next pieces.
std::vector<AsrWord> parseWordArray(const char* json);

}  // namespace tiny

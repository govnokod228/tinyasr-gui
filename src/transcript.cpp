#include "transcript.h"

#include <algorithm>
#include <cwctype>

namespace tiny {

namespace {

bool isBreakToken(const std::wstring& text) {
    return text == L"\n" || text == L"\n\n" || text == L"\r\n";
}

TranscriptWord convert(const AsrWord& w) {
    TranscriptWord out;
    out.text = w.text;
    out.join = w.join;
    out.start = w.start;
    out.end = w.end;
    return out;
}

// Appends one word using tinyasr's join rules. Newline tokens (produced by tinypar)
// start a new line / paragraph; no space is inserted right after them.
void appendWord(std::wstring& out, const TranscriptWord& w) {
    if (w.text.empty()) return;
    if (isBreakToken(w.text)) {
        if (out.empty()) return;
        if (!out.empty() && out.back() != L'\n') out += w.text;
        return;
    }
    if (!out.empty() && !w.join && out.back() != L'\n' && out.back() != L' ') {
        out.push_back(L' ');
    }
    out += w.text;
}

void appendWords(std::wstring& out, const std::vector<TranscriptWord>& words) {
    for (const auto& w : words) appendWord(out, w);
}

size_t countWords(const std::vector<TranscriptWord>& words) {
    size_t n = 0;
    for (const auto& w : words) {
        if (!w.text.empty() && !isBreakToken(w.text)) ++n;
    }
    return n;
}

bool isSpaceChar(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == 0x00A0;
}

}  // namespace

std::wstring formatAsrWords(const std::vector<AsrWord>& words) {
    std::wstring out;
    std::vector<TranscriptWord> tmp;
    tmp.reserve(words.size());
    for (const auto& w : words) tmp.push_back(convert(w));
    appendWords(out, tmp);
    return out;
}

std::wstring formatPartialPair(const std::vector<AsrWord>& open, const std::vector<AsrWord>& tail, size_t& openLen) {
    std::wstring out;
    std::vector<TranscriptWord> tmp;
    tmp.reserve(open.size());
    for (const auto& w : open) tmp.push_back(convert(w));
    appendWords(out, tmp);
    openLen = out.size();
    tmp.clear();
    tmp.reserve(tail.size());
    for (const auto& w : tail) tmp.push_back(convert(w));
    appendWords(out, tmp);
    return out;
}

std::wstring speakerLabel(int channel) {
    return channel == 1 ? L"Other party" : L"You";
}

std::vector<TextStyleRange> detectSpeakerLabels(const std::wstring& text) {
    std::vector<TextStyleRange> ranges;
    const std::wstring micPrefix = speakerLabel(0) + L":";
    const std::wstring sysPrefix = speakerLabel(1) + L":";
    size_t pos = 0;
    while (pos < text.size()) {
        size_t lineEnd = text.find(L'\n', pos);
        if (lineEnd == std::wstring::npos) lineEnd = text.size();
        if (lineEnd - pos >= micPrefix.size() && text.compare(pos, micPrefix.size(), micPrefix) == 0) {
            ranges.push_back({pos, pos + micPrefix.size(), TextStyleLabelMic});
        } else if (lineEnd - pos >= sysPrefix.size() && text.compare(pos, sysPrefix.size(), sysPrefix) == 0) {
            ranges.push_back({pos, pos + sysPrefix.size(), TextStyleLabelSys});
        }
        pos = lineEnd + 1;
    }
    return ranges;
}

size_t countTextWords(const std::wstring& text) {
    const std::wstring micPrefix = speakerLabel(0) + L":";
    const std::wstring sysPrefix = speakerLabel(1) + L":";
    size_t count = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t lineEnd = text.find(L'\n', pos);
        if (lineEnd == std::wstring::npos) lineEnd = text.size();
        size_t s = pos;
        while (s < lineEnd && isSpaceChar(text[s])) ++s;
        if (lineEnd - s >= micPrefix.size() && text.compare(s, micPrefix.size(), micPrefix) == 0) {
            s += micPrefix.size();
        } else if (lineEnd - s >= sysPrefix.size() && text.compare(s, sysPrefix.size(), sysPrefix) == 0) {
            s += sysPrefix.size();
        }
        size_t i = s;
        while (i < lineEnd) {
            while (i < lineEnd && isSpaceChar(text[i])) ++i;
            if (i >= lineEnd) break;
            while (i < lineEnd && !isSpaceChar(text[i])) ++i;
            ++count;
        }
        if (lineEnd == text.size()) break;
        pos = lineEnd + 1;
    }
    return count;
}

// ---------------------------------------------------------------------------
// Transcript (single live session)

Transcript::Transcript() {
    blocks_.push_back(Block{});
}

void Transcript::beginSession() {
    if (blocks_.empty()) blocks_.push_back(Block{});
    if (!blocks_.back().words.empty()) {
        blocks_.push_back(Block{});
    }
    partialOpen_.clear();
    partialTail_.clear();
}

void Transcript::appendCommit(const std::vector<AsrWord>& words) {
    if (words.empty()) return;
    if (blocks_.empty()) blocks_.push_back(Block{});
    auto& dst = blocks_.back().words;
    dst.reserve(dst.size() + words.size());
    for (const auto& w : words) dst.push_back(convert(w));
}

void Transcript::replaceCurrentSession(const std::vector<AsrWord>& words) {
    if (blocks_.empty()) blocks_.push_back(Block{});
    auto& dst = blocks_.back().words;
    dst.clear();
    dst.reserve(words.size());
    for (const auto& w : words) dst.push_back(convert(w));
}

void Transcript::setPartial(const std::vector<AsrWord>& open, const std::vector<AsrWord>& tail) {
    partialOpen_.clear();
    partialTail_.clear();
    partialOpen_.reserve(open.size());
    partialTail_.reserve(tail.size());
    for (const auto& w : open) partialOpen_.push_back(convert(w));
    for (const auto& w : tail) partialTail_.push_back(convert(w));
}

void Transcript::clear() {
    blocks_.clear();
    blocks_.push_back(Block{});
    partialOpen_.clear();
    partialTail_.clear();
}

bool Transcript::empty() const {
    for (const auto& b : blocks_) {
        if (!b.words.empty()) return false;
    }
    return partialOpen_.empty() && partialTail_.empty();
}

size_t Transcript::wordCount() const {
    size_t n = 0;
    for (const auto& b : blocks_) n += countWords(b.words);
    n += countWords(partialOpen_);
    n += countWords(partialTail_);
    return n;
}

DisplayTranscript Transcript::buildDisplay() const {
    DisplayTranscript d;
    bool anyBlock = false;

    for (size_t i = 0; i < blocks_.size(); ++i) {
        if (blocks_[i].words.empty()) continue;
        if (anyBlock) d.text += L"\n\n";
        appendWords(d.text, blocks_[i].words);
        d.committedWords += countWords(blocks_[i].words);
        anyBlock = true;
    }
    d.committedLen = d.text.size();

    const bool hasPartial = !partialOpen_.empty() || !partialTail_.empty();
    if (hasPartial) {
        // If the active block is still empty while earlier blocks have text, the partial
        // belongs to a new recording session: separate it like a new paragraph.
        const bool activeBlockEmpty = blocks_.empty() || blocks_.back().words.empty();
        if (anyBlock && activeBlockEmpty && !d.text.empty() && d.text.back() != L'\n') {
            d.text += L"\n\n";
        }
        d.openBegin = d.text.size();
        appendWords(d.text, partialOpen_);
        d.openEnd = d.text.size();
        appendWords(d.text, partialTail_);
        d.tailEnd = d.text.size();
        d.partialWords = countWords(partialOpen_) + countWords(partialTail_);
    } else {
        d.openBegin = d.openEnd = d.tailEnd = d.text.size();
    }
    return d;
}

std::wstring Transcript::displayText() const {
    return buildDisplay().text;
}

// ---------------------------------------------------------------------------
// DialogueSession

void DialogueSession::clear() {
    for (auto& t : turns_) t.clear();
    for (auto& p : partialOpen_) p.clear();
    for (auto& p : partialTail_) p.clear();
    nextOrder_ = 0;
}

void DialogueSession::onEvents(int channel, const std::vector<AsrEvent>& events) {
    const int ch = (channel == 1) ? 1 : 0;
    for (const auto& ev : events) {
        switch (ev.type) {
            case AsrEventType::Commit: {
                if (ev.words.empty()) continue;
                std::wstring text = formatAsrWords(ev.words);
                if (text.empty()) continue;
                double start = 0.0, end = 0.0;
                bool first = true;
                for (const auto& w : ev.words) {
                    if (isBreakToken(w.text)) continue;
                    if (first) {
                        start = w.start;
                        first = false;
                    }
                    end = std::max(end, w.end);
                }
                turns_[ch].push_back(DialogueTurn{ch, start, end, nextOrder_++, std::move(text)});
                break;
            }
            case AsrEventType::Replace:
                // Paragraph formatting from tinypar would merge separate turns of one speaker;
                // in dialogue mode each commit stays its own turn so interleaving is preserved.
                break;
            case AsrEventType::Partial:
                partialOpen_[ch] = ev.open;
                partialTail_[ch] = ev.tail;
                break;
            default:
                break;
        }
    }
}

bool DialogueSession::hasContent() const {
    for (const auto& t : turns_) {
        if (!t.empty()) return true;
    }
    for (int ch = 0; ch < 2; ++ch) {
        if (!partialOpen_[ch].empty() || !partialTail_[ch].empty()) return true;
    }
    return false;
}

DialogueDisplay DialogueSession::build(bool includePartial) const {
    DialogueDisplay d;
    std::vector<DialogueTurn> all;
    all.reserve(turns_[0].size() + turns_[1].size());
    for (const auto& t : turns_[0]) all.push_back(t);
    for (const auto& t : turns_[1]) all.push_back(t);
    std::stable_sort(all.begin(), all.end(), [](const DialogueTurn& a, const DialogueTurn& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.order < b.order;
    });

    // Merge adjacent turns of the same speaker into one paragraph.
    std::vector<DialogueTurn> merged;
    for (const auto& t : all) {
        if (!merged.empty() && merged.back().speaker == t.speaker && (t.start - merged.back().end) <= 2.0) {
            if (!merged.back().text.empty() && !t.text.empty()) merged.back().text += L' ';
            merged.back().text += t.text;
            merged.back().end = std::max(merged.back().end, t.end);
        } else {
            merged.push_back(t);
        }
    }

    bool firstParagraph = true;
    auto appendLabel = [&](int speaker, size_t& labelBegin) {
        labelBegin = d.text.size();
        std::wstring label = speakerLabel(speaker);
        d.text += label;
        d.text += L":";
        d.styles.push_back({labelBegin, d.text.size(),
                            speaker == 0 ? TextStyleLabelMic : TextStyleLabelSys});
        d.text += L' ';
    };

    for (const auto& t : merged) {
        if (t.text.empty()) continue;
        if (!firstParagraph) d.text += L"\n\n";
        firstParagraph = false;
        size_t labelBegin = 0;
        appendLabel(t.speaker, labelBegin);
        d.text += t.text;
    }
    d.committedLen = d.text.size();

    if (includePartial) {
        struct PartialInfo {
            int speaker = 0;
            double start = 1e30;
            std::wstring text;
            size_t openLen = 0;
        };
        std::vector<PartialInfo> partials;
        for (int ch = 0; ch < 2; ++ch) {
            if (partialOpen_[ch].empty() && partialTail_[ch].empty()) continue;
            PartialInfo info;
            info.speaker = ch;
            info.text = formatPartialPair(partialOpen_[ch], partialTail_[ch], info.openLen);
            if (info.text.empty()) continue;
            for (const auto& w : partialOpen_[ch]) {
                if (!isBreakToken(w.text)) {
                    info.start = w.start;
                    break;
                }
            }
            if (info.start > 1e29) {
                for (const auto& w : partialTail_[ch]) {
                    if (!isBreakToken(w.text)) {
                        info.start = w.start;
                        break;
                    }
                }
            }
            partials.push_back(std::move(info));
        }
        std::stable_sort(partials.begin(), partials.end(), [](const PartialInfo& a, const PartialInfo& b) {
            if (a.start != b.start) return a.start < b.start;
            return a.speaker < b.speaker;
        });
        for (const auto& p : partials) {
            if (!firstParagraph) d.text += L"\n\n";
            firstParagraph = false;
            size_t labelBegin = 0;
            appendLabel(p.speaker, labelBegin);
            const size_t msgBegin = d.text.size();
            d.text += p.text;
            const size_t openEnd = msgBegin + p.openLen;
            if (openEnd > msgBegin) d.styles.push_back({msgBegin, openEnd, TextStylePartialOpen});
            if (d.text.size() > openEnd) d.styles.push_back({openEnd, d.text.size(), TextStylePartialTail});
        }
    }
    return d;
}

}  // namespace tiny

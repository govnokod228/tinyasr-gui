#include "asr_events.h"

#include <cmath>
#include <cstdlib>
#include <string_view>

namespace tiny {

namespace {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::wstring string;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::wstring, JsonValue>> object;

    const JsonValue* get(const wchar_t* key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : object) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
    std::wstring getString(const wchar_t* key) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::String) ? v->string : std::wstring();
    }
    double getNumber(const wchar_t* key, double fallback = 0.0) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::Number) ? v->number : fallback;
    }
    bool getBool(const wchar_t* key, bool fallback = false) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::Bool) ? v->boolean : fallback;
    }
};

class JsonParser {
public:
    JsonParser(const char* data, size_t size) : p_(data), end_(data + size) {}

    bool parse(JsonValue& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return p_ == end_;
    }

private:
    const char* p_;
    const char* end_;

    void skipWs() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n')) ++p_;
    }
    bool eat(char c) {
        if (p_ < end_ && *p_ == c) {
            ++p_;
            return true;
        }
        return false;
    }
    static int hexVal(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool parseHex4(unsigned& out) {
        if (end_ - p_ < 4) return false;
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            int h = hexVal(p_[i]);
            if (h < 0) return false;
            v = (v << 4) | static_cast<unsigned>(h);
        }
        p_ += 4;
        out = v;
        return true;
    }
    static void appendCodePoint(std::wstring& out, unsigned cp) {
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    bool parseString(std::wstring& out) {
        if (!eat('"')) return false;
        out.clear();
        while (p_ < end_) {
            unsigned char c = static_cast<unsigned char>(*p_++);
            if (c == '"') return true;
            if (c == '\\') {
                if (p_ >= end_) return false;
                char e = *p_++;
                switch (e) {
                    case '"': out.push_back(L'"'); break;
                    case '\\': out.push_back(L'\\'); break;
                    case '/': out.push_back(L'/'); break;
                    case 'b': out.push_back(L'\b'); break;
                    case 'f': out.push_back(L'\f'); break;
                    case 'n': out.push_back(L'\n'); break;
                    case 'r': out.push_back(L'\r'); break;
                    case 't': out.push_back(L'\t'); break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!parseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                            const char* save = p_;
                            p_ += 2;
                            unsigned lo = 0;
                            if (parseHex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                p_ = save;
                            }
                        }
                        appendCodePoint(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else if (c < 0x80) {
                out.push_back(static_cast<wchar_t>(c));
            } else {
                // Decode UTF-8 sequence.
                unsigned cp = 0;
                int extra = 0;
                if ((c & 0xE0) == 0xC0) {
                    cp = c & 0x1F;
                    extra = 1;
                } else if ((c & 0xF0) == 0xE0) {
                    cp = c & 0x0F;
                    extra = 2;
                } else if ((c & 0xF8) == 0xF0) {
                    cp = c & 0x07;
                    extra = 3;
                } else {
                    appendCodePoint(out, 0xFFFD);
                    continue;
                }
                bool ok = end_ - p_ >= extra;
                for (int i = 0; ok && i < extra; ++i) {
                    unsigned char cc = static_cast<unsigned char>(p_[i]);
                    if ((cc & 0xC0) != 0x80) {
                        ok = false;
                        break;
                    }
                    cp = (cp << 6) | (cc & 0x3F);
                }
                if (!ok) {
                    appendCodePoint(out, 0xFFFD);
                    continue;
                }
                p_ += extra;
                appendCodePoint(out, cp);
            }
        }
        return false;
    }
    bool parseNumber(JsonValue& out) {
        const char* start = p_;
        if (p_ < end_ && (*p_ == '-' || *p_ == '+')) ++p_;
        while (p_ < end_ && ((*p_ >= '0' && *p_ <= '9') || *p_ == '.' || *p_ == 'e' || *p_ == 'E' || *p_ == '+' || *p_ == '-')) ++p_;
        if (p_ == start) return false;
        std::string tmp(start, p_);
        char* ep = nullptr;
        out.type = JsonValue::Type::Number;
        out.number = std::strtod(tmp.c_str(), &ep);
        return ep == tmp.c_str() + tmp.size();
    }
    bool parseLiteral(const char* lit) {
        size_t n = std::char_traits<char>::length(lit);
        if (static_cast<size_t>(end_ - p_) < n) return false;
        for (size_t i = 0; i < n; ++i) {
            if (p_[i] != lit[i]) return false;
        }
        p_ += n;
        return true;
    }
    bool parseValue(JsonValue& out, int depth) {
        if (depth > 48 || p_ >= end_) return false;
        skipWs();
        if (p_ >= end_) return false;
        char c = *p_;
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parseString(out.string);
        }
        if (c == '{') {
            ++p_;
            out.type = JsonValue::Type::Object;
            out.object.clear();
            skipWs();
            if (eat('}')) return true;
            while (p_ < end_) {
                skipWs();
                std::wstring key;
                if (!parseString(key)) return false;
                skipWs();
                if (!eat(':')) return false;
                JsonValue value;
                if (!parseValue(value, depth + 1)) return false;
                out.object.emplace_back(std::move(key), std::move(value));
                skipWs();
                if (eat(',')) continue;
                return eat('}');
            }
            return false;
        }
        if (c == '[') {
            ++p_;
            out.type = JsonValue::Type::Array;
            out.array.clear();
            skipWs();
            if (eat(']')) return true;
            while (p_ < end_) {
                JsonValue value;
                if (!parseValue(value, depth + 1)) return false;
                out.array.push_back(std::move(value));
                skipWs();
                if (eat(',')) continue;
                return eat(']');
            }
            return false;
        }
        if (c == 't') {
            if (!parseLiteral("true")) return false;
            out.type = JsonValue::Type::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f') {
            if (!parseLiteral("false")) return false;
            out.type = JsonValue::Type::Bool;
            out.boolean = false;
            return true;
        }
        if (c == 'n') {
            if (!parseLiteral("null")) return false;
            out.type = JsonValue::Type::Null;
            return true;
        }
        return parseNumber(out);
    }
};

std::vector<AsrWord> parseWords(const JsonValue* value) {
    std::vector<AsrWord> words;
    if (!value || value->type != JsonValue::Type::Array) return words;
    words.reserve(value->array.size());
    for (const auto& item : value->array) {
        if (item.type != JsonValue::Type::Object) continue;
        AsrWord w;
        w.text = item.getString(L"text");
        w.start = item.getNumber(L"start", 0.0);
        w.end = item.getNumber(L"end", 0.0);
        w.join = item.getBool(L"join", false);
        words.push_back(std::move(w));
    }
    return words;
}

}  // namespace

std::vector<AsrWord> parseWordArray(const char* json) {
    std::vector<AsrWord> words;
    if (!json) return words;
    std::string_view sv(json);
    if (sv.empty() || sv == "[]") return words;
    JsonValue root;
    JsonParser parser(json, sv.size());
    if (!parser.parse(root) || root.type != JsonValue::Type::Array) return words;
    return parseWords(&root);
}

std::vector<AsrEvent> parseAsrEvents(const char* json) {
    std::vector<AsrEvent> events;
    if (!json) return events;
    std::string_view sv(json);
    if (sv.empty() || sv == "[]") return events;
    JsonValue root;
    JsonParser parser(json, sv.size());
    if (!parser.parse(root) || root.type != JsonValue::Type::Array) return events;
    events.reserve(root.array.size());
    for (const auto& item : root.array) {
        if (item.type != JsonValue::Type::Object) continue;
        std::wstring type = item.getString(L"type");
        AsrEvent ev;
        if (type == L"commit") {
            ev.type = AsrEventType::Commit;
            ev.words = parseWords(item.get(L"words"));
        } else if (type == L"replace") {
            ev.type = AsrEventType::Replace;
            ev.words = parseWords(item.get(L"words"));
        } else if (type == L"partial") {
            ev.type = AsrEventType::Partial;
            ev.open = parseWords(item.get(L"open"));
            ev.tail = parseWords(item.get(L"tail"));
        } else if (type == L"language") {
            ev.type = AsrEventType::Language;
            ev.lang = item.getString(L"lang");
        } else if (type == L"eou") {
            ev.type = AsrEventType::Eou;
            ev.at = item.getNumber(L"at", 0.0);
            ev.p = item.getNumber(L"p", 0.0);
        } else {
            continue;
        }
        events.push_back(std::move(ev));
    }
    return events;
}

}  // namespace tiny

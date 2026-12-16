#pragma once

#include <string>
#include <vector>

namespace tiny {

struct LanguageEntry {
    std::wstring nativeName;   // shown as the main label
    std::wstring englishName;  // English name (subtitle / search / tooltips)
    std::string code;          // exact code understood by tinyasr; empty = automatic
    std::wstring modelFile;    // file inside models/
    bool isAuto = false;
    bool isVariant = false;
};

const std::vector<LanguageEntry>& languageCatalog();

// Finds the canonical catalog entry for a tinyasr language code (case-insensitive).
// Returns -1 when the code is unknown.
int findCatalogIndexByCode(const std::wstring& code);

// Short model title used in the status line, e.g. "en-ru-uk".
std::wstring modelShortName(const std::wstring& modelFile);

// True if the entry matches a user search query (already lower-cased by the caller).
bool languageMatchesQuery(const LanguageEntry& entry, const std::wstring& lowerQuery);

}  // namespace tiny

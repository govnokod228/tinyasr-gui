#include "catalog.h"

#include "common.h"

namespace tiny {

const std::vector<LanguageEntry>& languageCatalog() {
    // Every language code below is verified against the model files (tinyasr_lang()).
    static const std::vector<LanguageEntry> catalog = {
        // Automatic language selection inside the English/Russian/Ukrainian model (CLI only).
        {L"Auto-detect", L"Detect language automatically", "", L"en-ru-uk.tzf", true, false},

        {L"Русский", L"Russian", "ru", L"en-ru-uk.tzf", false, false},
        {L"English", L"English", "en", L"en-ru-uk.tzf", false, false},
        {L"Українська", L"Ukrainian", "uk", L"en-ru-uk.tzf", false, false},

        // English, Spanish, Italian, Portuguese
        {L"Español", L"Spanish", "es", L"en-es-it-pt.tzf", false, false},
        {L"Italiano", L"Italian", "it", L"en-es-it-pt.tzf", false, false},
        {L"Português", L"Portuguese", "pt", L"en-es-it-pt.tzf", false, false},

        // French, German
        {L"Français", L"French", "fr", L"fr-de.tzf", false, false},
        {L"Deutsch", L"German", "de", L"fr-de.tzf", false, false},

        // Chinese
        {L"简体中文", L"Chinese (Simplified)", "zh-Hans", L"zh.tzf", false, false},
        {L"繁體中文", L"Chinese (Traditional)", "zh-Hant", L"zh.tzf", false, true},

        // Japanese
        {L"日本語", L"Japanese", "ja", L"ja.tzf", false, false},
        {L"ひらがな", L"Japanese (Hiragana)", "ja-Hira", L"ja.tzf", false, true},
        {L"カタカナ", L"Japanese (Katakana)", "ja-Kana", L"ja.tzf", false, true},

        // Korean
        {L"한국어", L"Korean", "ko", L"ko.tzf", false, false},

        // Arabic: standard + regional dialects
        {L"العربية", L"Arabic (Standard)", "ar", L"ar.tzf", false, false},
        {L"العربية المصرية", L"Arabic (Egypt)", "ar-EG", L"ar.tzf", false, true},
        {L"العربية الشامية", L"Arabic (Levant)", "ar-Levantine", L"ar.tzf", false, true},
        {L"العربية الخليجية", L"Arabic (Gulf)", "ar-Gulf", L"ar.tzf", false, true},
        {L"العربية العراقية", L"Arabic (Iraq)", "ar-IQ", L"ar.tzf", false, true},
        {L"العربية المغربية", L"Arabic (Morocco)", "ar-MA", L"ar.tzf", false, true},
        {L"العربية الجزائرية", L"Arabic (Algeria)", "ar-DZ", L"ar.tzf", false, true},
        {L"العربية التونسية", L"Arabic (Tunisia)", "ar-TN", L"ar.tzf", false, true},
        {L"العربية الليبية", L"Arabic (Libya)", "ar-LY", L"ar.tzf", false, true},
        {L"العربية السودانية", L"Arabic (Sudan)", "ar-SD", L"ar.tzf", false, true},
        {L"العربية اليمنية", L"Arabic (Yemen)", "ar-YE", L"ar.tzf", false, true},
        {L"العربية الموريتانية", L"Arabic (Mauritania)", "ar-MR", L"ar.tzf", false, true},

        // Turkish, Azerbaijani
        {L"Türkçe", L"Turkish", "tr", L"tr-az.tzf", false, false},
        {L"Azərbaycanca", L"Azerbaijani", "az", L"tr-az.tzf", false, false},

        // Hindi, Marathi, Urdu
        {L"हिन्दी", L"Hindi", "hi", L"hi-mr-ur.tzf", false, false},
        {L"हिन्दी (देवनागरी)", L"Hindi (Devanagari only)", "hi-Deva", L"hi-mr-ur.tzf", false, true},
        {L"मराठी", L"Marathi", "mr", L"hi-mr-ur.tzf", false, false},
        {L"मराठी (देवनागरी)", L"Marathi (Devanagari only)", "mr-Deva", L"hi-mr-ur.tzf", false, true},
        {L"اردو", L"Urdu", "ur", L"hi-mr-ur.tzf", false, false},

        // Indonesian, Malay
        {L"Bahasa Indonesia", L"Indonesian", "id", L"id-ms.tzf", false, false},
        {L"Bahasa Melayu", L"Malay", "ms", L"id-ms.tzf", false, false},

        // Polish, Czech, Slovak
        {L"Polski", L"Polish", "pl", L"pl-cs-sk.tzf", false, false},
        {L"Čeština", L"Czech", "cs", L"pl-cs-sk.tzf", false, false},
        {L"Slovenčina", L"Slovak", "sk", L"pl-cs-sk.tzf", false, false},

        // South Slavic
        {L"Български", L"Bulgarian", "bg", L"bg-sr-hr-bs-sl-mk.tzf", false, false},
        {L"Српски", L"Serbian (Cyrillic)", "sr", L"bg-sr-hr-bs-sl-mk.tzf", false, false},
        {L"Srpski", L"Serbian (Latin)", "sr_latn", L"bg-sr-hr-bs-sl-mk.tzf", false, true},
        {L"Hrvatski", L"Croatian", "hr", L"bg-sr-hr-bs-sl-mk.tzf", false, false},
        {L"Bosanski", L"Bosnian", "bs", L"bg-sr-hr-bs-sl-mk.tzf", false, false},
        {L"Slovenščina", L"Slovenian", "sl", L"bg-sr-hr-bs-sl-mk.tzf", false, false},
        {L"Македонски", L"Macedonian", "mk", L"bg-sr-hr-bs-sl-mk.tzf", false, false},

        // Vietnamese
        {L"Tiếng Việt", L"Vietnamese", "vi", L"vi.tzf", false, false},

        // Germanic
        {L"Nederlands", L"Dutch", "nl", L"nl-sv-no-da-is-af.tzf", false, false},
        {L"Svenska", L"Swedish", "sv", L"nl-sv-no-da-is-af.tzf", false, false},
        {L"Norsk bokmål", L"Norwegian (Bokmål)", "no-Bokmål", L"nl-sv-no-da-is-af.tzf", false, false},
        {L"Norsk nynorsk", L"Norwegian (Nynorsk)", "no-Nynorsk", L"nl-sv-no-da-is-af.tzf", false, true},
        {L"Dansk", L"Danish", "da", L"nl-sv-no-da-is-af.tzf", false, false},
        {L"Íslenska", L"Icelandic", "is", L"nl-sv-no-da-is-af.tzf", false, false},
        {L"Afrikaans", L"Afrikaans", "af", L"nl-sv-no-da-is-af.tzf", false, false},

        // Hebrew
        {L"עברית", L"Hebrew", "he", L"he.tzf", false, false},

        // Kazakh, Kyrgyz
        {L"Қазақша", L"Kazakh", "kk", L"kk-ky.tzf", false, false},
        {L"Кыргызча", L"Kyrgyz", "ky", L"kk-ky.tzf", false, false},

        // Thai, Lao
        {L"ไทย", L"Thai", "th", L"th-lo.tzf", false, false},
        {L"ລາວ", L"Lao", "lo", L"th-lo.tzf", false, false},

        // Burmese
        {L"မြန်မာ", L"Burmese", "my", L"my.tzf", false, false},

        // East Indic + Sinhala
        {L"ગુજરાતી", L"Gujarati", "gu", L"gu-bn-pa-si-or-as.tzf", false, false},
        {L"ਪੰਜਾਬੀ", L"Punjabi", "pa", L"gu-bn-pa-si-or-as.tzf", false, false},
        {L"සිංහල", L"Sinhala", "si", L"gu-bn-pa-si-or-as.tzf", false, false},
        {L"ଓଡ଼ିଆ", L"Odia", "or", L"gu-bn-pa-si-or-as.tzf", false, false},
        {L"অসমীয়া", L"Assamese", "as", L"gu-bn-pa-si-or-as.tzf", false, false},

        // Dravidian
        {L"தமிழ்", L"Tamil", "ta", L"ta-te-kn-ml.tzf", false, false},
        {L"తెలుగు", L"Telugu", "te", L"ta-te-kn-ml.tzf", false, false},
        {L"ಕನ್ನಡ", L"Kannada", "kn", L"ta-te-kn-ml.tzf", false, false},
        {L"മലയാളം", L"Malayalam", "ml", L"ta-te-kn-ml.tzf", false, false},

        // Uralic
        {L"Magyar", L"Hungarian", "hu", L"hu-fi-et.tzf", false, false},
        {L"Suomi", L"Finnish", "fi", L"hu-fi-et.tzf", false, false},
        {L"Eesti", L"Estonian", "et", L"hu-fi-et.tzf", false, false},

        // Romanian, Albanian
        {L"Română", L"Romanian", "ro", L"ro-sq.tzf", false, false},
        {L"Shqip", L"Albanian", "sq", L"ro-sq.tzf", false, false},

        // Greek
        {L"Ελληνικά", L"Greek", "el", L"el.tzf", false, false},

        // Georgian, Armenian
        {L"ქართული", L"Georgian", "ka", L"ka-hy.tzf", false, false},
        {L"Հայերեն", L"Armenian", "hy", L"ka-hy.tzf", false, false},

        // Cantonese
        {L"廣東話", L"Cantonese", "yue", L"yue.tzf", false, false},

        // Baltic
        {L"Lietuvių", L"Lithuanian", "lt", L"lt-lv.tzf", false, false},
        {L"Latviešu", L"Latvian", "lv", L"lt-lv.tzf", false, false},

        // Kurdish
        {L"Kurdî (Kurmancî)", L"Kurdish (Kurmanji)", "ku-Kurmanji", L"ku.tzf", false, false},
        {L"کوردیی ناوەندی", L"Kurdish (Sorani)", "ku-Sorani", L"ku.tzf", false, true},

        // Tatar, Bashkir
        {L"Татарча", L"Tatar", "tt", L"tt-ba.tzf", false, false},
        {L"Башҡортса", L"Bashkir", "ba", L"tt-ba.tzf", false, false},

        // Mongolian, Tajik, Turkmen, Amharic, Belarusian
        {L"Монгол хэл", L"Mongolian", "mn", L"mn.tzf", false, false},
        {L"Тоҷикӣ", L"Tajik", "tg", L"tg.tzf", false, false},
        {L"Türkmençe", L"Turkmen", "tk", L"tk.tzf", false, false},
        {L"አማርኛ", L"Amharic", "am", L"am.tzf", false, false},
        {L"Беларуская", L"Belarusian", "be", L"be.tzf", false, false},

        // Dedicated Bengali model
        {L"বাংলা", L"Bengali", "bn", L"bn.tzf", false, false},

        // Uzbek variants
        {L"Oʻzbekcha (lotin)", L"Uzbek (Latin)", "uz-Latn", L"uz.tzf", false, false},
        {L"Oʻzbekcha (aralash)", L"Uzbek (Latin + Russian)", "uz-Latin-Russian", L"uz.tzf", false, true},
        {L"Ўзбекча (кирилл)", L"Uzbek (Cyrillic)", "uz-Cyrl", L"uz.tzf", false, true},

        // Persian and Khmer
        {L"فارسی", L"Persian", "fa", L"fa.tzf", false, false},
        {L"ខ្មែរ", L"Khmer", "km", L"en-km.tzf", false, false},
    };
    return catalog;
}

int findCatalogIndexByCode(const std::wstring& code) {
    if (code.empty()) return 0;
    const auto& cat = languageCatalog();
    std::wstring lower = lowerWide(code);
    for (size_t i = 0; i < cat.size(); ++i) {
        if (cat[i].isAuto) continue;
        if (lowerWide(utf8ToWide(cat[i].code)) == lower) return static_cast<int>(i);
    }
    return -1;
}

std::wstring modelShortName(const std::wstring& modelFile) {
    std::wstring name = modelFile;
    const std::wstring ext = L".tzf";
    if (name.size() > ext.size() && name.compare(name.size() - ext.size(), ext.size(), ext) == 0) {
        name.resize(name.size() - ext.size());
    }
    return name;
}

bool languageMatchesQuery(const LanguageEntry& entry, const std::wstring& q) {
    if (q.empty()) return true;
    if (lowerWide(entry.nativeName).find(q) != std::wstring::npos) return true;
    if (lowerWide(entry.englishName).find(q) != std::wstring::npos) return true;
    if (lowerWide(utf8ToWide(entry.code)).find(q) != std::wstring::npos) return true;
    if (lowerWide(entry.modelFile).find(q) != std::wstring::npos) return true;
    if (entry.isAuto) {
        static const wchar_t* extra[] = {L"auto", L"detect", L"automatic", L"language"};
        for (auto* e : extra) {
            if (std::wstring(e).find(q) != std::wstring::npos) return true;
        }
    }
    return false;
}

}  // namespace tiny

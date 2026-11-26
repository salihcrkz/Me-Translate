#include "languages.hpp"

#include <array>
#include <cctype>

namespace mt {

namespace {

constexpr std::array<LanguageInfo, 37> kLanguages = {{
    {"en",    "en",    "English"},
    {"ru",    "ru",    "Russian"},
    {"zh-cn", "zh-CN", "Simplified Chinese"},
    {"zh-tw", "zh-TW", "Traditional Chinese"},
    {"ja",    "ja",    "Japanese"},
    {"ko",    "ko",    "Korean"},
    {"de",    "de",    "German"},
    {"fr",    "fr",    "French"},
    {"es-es", "es-ES", "European Spanish"},
    {"es-us", "es-US", "LATAM Spanish"},
    {"pt-pt", "pt-PT", "European Portuguese"},
    {"pt-br", "pt-BR", "Brazilian Portuguese"},
    {"it",    "it",    "Italian"},
    {"nl",    "nl",    "Dutch"},
    {"pl",    "pl",    "Polish"},
    {"uk",    "uk",    "Ukrainian"},
    {"tr",    "tr",    "Turkish"},
    {"ar",    "ar",    "Arabic"},
    {"hi",    "hi",    "Hindi"},
    {"vi",    "vi",    "Vietnamese"},
    {"th",    "th",    "Thai"},
    {"id",    "id",    "Indonesian"},
    {"cs",    "cs",    "Czech"},
    {"da",    "da",    "Danish"},
    {"el",    "el",    "Greek"},
    {"fi",    "fi",    "Finnish"},
    {"hu",    "hu",    "Hungarian"},
    {"lt",    "lt",    "Lithuanian"},
    {"lv",    "lv",    "Latvian"},
    {"no",    "no",    "Norwegian"},
    {"ro",    "ro",    "Romanian"},
    {"sk",    "sk",    "Slovak"},
    {"sv",    "sv",    "Swedish"},
    {"et",    "et",    "Estonian"},
    {"sl",    "sl",    "Slovenian"},
    {"bg",    "bg",    "Bulgarian"},
    {"hr",    "hr",    "Croatian"},
}};

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

} // namespace

std::span<const LanguageInfo> supported_languages() {
    return kLanguages;
}

std::optional<LanguageInfo> find_language(std::string_view code) {
    const std::string lower = to_lower_ascii(code);
    for (const auto& lang : kLanguages) {
        if (lower == lang.code) {
            return lang;
        }
    }
    return std::nullopt;
}

std::string build_pair_prompt(std::string_view src_code, std::string_view dst_code) {
    return to_lower_ascii(src_code) + "-" + to_lower_ascii(dst_code);
}

std::vector<TranslationHop> plan_translation_hops(
    std::string_view src_code,
    std::string_view dst_code,
    bool pivot_via_english) {
    const auto src = find_language(src_code);
    const auto dst = find_language(dst_code);
    if (!src || !dst) return {};
    const std::string s = src->code;
    const std::string d = dst->code;
    if (s == d) return {};
    if (pivot_via_english && s != "en" && d != "en") {
        return {
            {s, "en", build_pair_prompt(s, "en")},
            {"en", d, build_pair_prompt("en", d)},
        };
    }
    return {{s, d, build_pair_prompt(s, d)}};
}

} // namespace mt

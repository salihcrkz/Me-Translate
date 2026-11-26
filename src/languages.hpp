#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mt {

struct LanguageInfo {
    const char* code;
    const char* bcp47;
    const char* name;
};

struct TranslationHop {
    std::string src_code;
    std::string dst_code;
    std::string system_prompt;
};

std::span<const LanguageInfo> supported_languages();
std::optional<LanguageInfo> find_language(std::string_view code);
std::string build_pair_prompt(std::string_view src_code, std::string_view dst_code);
std::vector<TranslationHop> plan_translation_hops(
    std::string_view src_code,
    std::string_view dst_code,
    bool pivot_via_english);

} // namespace mt

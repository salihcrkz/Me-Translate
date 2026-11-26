#pragma once

#include <filesystem>
#include <string>

namespace mt {

struct AppConfig {
    std::string api_key;
    std::string endpoint_url{"https://integrate.api.nvidia.com/v1/chat/completions"};
    std::string model{"nvidia/riva-translate-4b-instruct-v2"};
    std::string source_lang{"en"};
    std::string target_lang{"ru"};
    int max_tokens{2048};
    bool stream{true};
    bool pivot_via_english{true};
    bool auto_copy_result{false};
    bool auto_translate_on_type{true};
    int auto_translate_delay_ms{350};
    std::string update_repo{"salihcrkz/Me-Translate-"};
    bool auto_check_updates{true};
    unsigned int hotkey_translate_vk{'T'};
    unsigned int hotkey_popup_vk{'Q'};
    unsigned int hotkey_swap_vk{'S'};
};

std::filesystem::path default_config_path();
AppConfig load_config(const std::filesystem::path& path);
bool save_config(const std::filesystem::path& path, const AppConfig& cfg);
std::string resolve_api_key(const AppConfig& cfg);

} // namespace mt

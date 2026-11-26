#include "config.hpp"
#include "json_mini.hpp"
#include "languages.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace mt {

namespace {

std::string get_env_var(const char* name) {
#if defined(_MSC_VER)
    char* val = nullptr;
    size_t len = 0;
    if (_dupenv_s(&val, &len, name) == 0 && val != nullptr) {
        std::string out(val);
        std::free(val);
        return out;
    }
    return {};
#else
    const char* val = std::getenv(name);
    return val ? std::string(val) : std::string{};
#endif
}

} // namespace

std::filesystem::path default_config_path() {
#if defined(_WIN32)
    std::string base = get_env_var("APPDATA");
    if (!base.empty()) return std::filesystem::path(base) / "Me Translate" / "config.json";
#elif defined(__APPLE__)
    std::string home = get_env_var("HOME");
    if (!home.empty()) return std::filesystem::path(home) / "Library" / "Application Support" / "Me Translate" / "config.json";
#else
    std::string xdg = get_env_var("XDG_CONFIG_HOME");
    if (!xdg.empty()) return std::filesystem::path(xdg) / "me-translate" / "config.json";
    std::string home = get_env_var("HOME");
    if (!home.empty()) return std::filesystem::path(home) / ".config" / "me-translate" / "config.json";
#endif
    return std::filesystem::path("config.json");
}

AppConfig load_config(const std::filesystem::path& path) {
    AppConfig cfg;
    std::ifstream in(path, std::ios::binary);
    if (!in) return cfg;

    std::ostringstream ss;
    ss << in.rdbuf();
    auto parsed = json::parse(ss.str());
    if (!parsed || !parsed->is_object()) return cfg;

    if (auto v = parsed->get("api_key"); v && v->is_string() && !v->as_string()->empty()) {
        cfg.api_key = *v->as_string();
    }
    if (auto v = parsed->get("endpoint_url"); v && v->is_string() && !v->as_string()->empty()) {
        cfg.endpoint_url = *v->as_string();
    }
    if (auto v = parsed->get("model"); v && v->is_string() && !v->as_string()->empty()) {
        cfg.model = *v->as_string();
    }
    if (auto v = parsed->get("source_lang"); v && v->is_string()) {
        if (auto lang = find_language(*v->as_string())) cfg.source_lang = lang->code;
    }
    if (auto v = parsed->get("target_lang"); v && v->is_string()) {
        if (auto lang = find_language(*v->as_string())) cfg.target_lang = lang->code;
    }
    if (auto v = parsed->get("max_tokens"); v && v->as_number()) {
        cfg.max_tokens = std::clamp(static_cast<int>(*v->as_number()), 1, 4096);
    }
    if (auto v = parsed->get("stream"); v && v->as_bool()) {
        cfg.stream = *v->as_bool();
    }
    if (auto v = parsed->get("pivot_via_english"); v && v->as_bool()) {
        cfg.pivot_via_english = *v->as_bool();
    }
    if (auto v = parsed->get("auto_copy_result"); v && v->as_bool()) {
        cfg.auto_copy_result = *v->as_bool();
    }
    if (auto v = parsed->get("auto_translate_on_type"); v && v->as_bool()) {
        cfg.auto_translate_on_type = *v->as_bool();
    }
    if (auto v = parsed->get("auto_translate_delay_ms"); v && v->as_number()) {
        cfg.auto_translate_delay_ms = std::clamp(static_cast<int>(*v->as_number()), 100, 2000);
    }
    if (auto v = parsed->get("update_repo"); v && v->is_string()) {
        cfg.update_repo = *v->as_string();
    }
    if (auto v = parsed->get("auto_check_updates"); v && v->as_bool()) {
        cfg.auto_check_updates = *v->as_bool();
    }
    if (auto v = parsed->get("hotkey_translate_vk"); v && v->as_number()) {
        int vk = static_cast<int>(*v->as_number());
        if (vk >= 0x30 && vk <= 0x7B) cfg.hotkey_translate_vk = static_cast<unsigned int>(vk);
    }
    if (auto v = parsed->get("hotkey_popup_vk"); v && v->as_number()) {
        int vk = static_cast<int>(*v->as_number());
        if (vk >= 0x30 && vk <= 0x7B) cfg.hotkey_popup_vk = static_cast<unsigned int>(vk);
    }
    if (auto v = parsed->get("hotkey_swap_vk"); v && v->as_number()) {
        int vk = static_cast<int>(*v->as_number());
        if (vk >= 0x30 && vk <= 0x7B) cfg.hotkey_swap_vk = static_cast<unsigned int>(vk);
    }
    return cfg;
}

bool save_config(const std::filesystem::path& path, const AppConfig& cfg) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    json::Object obj;
    obj["api_key"] = cfg.api_key;
    obj["endpoint_url"] = cfg.endpoint_url;
    obj["model"] = cfg.model;
    obj["source_lang"] = cfg.source_lang;
    obj["target_lang"] = cfg.target_lang;
    obj["max_tokens"] = cfg.max_tokens;
    obj["stream"] = cfg.stream;
    obj["pivot_via_english"] = cfg.pivot_via_english;
    obj["auto_copy_result"] = cfg.auto_copy_result;
    obj["auto_translate_on_type"] = cfg.auto_translate_on_type;
    obj["auto_translate_delay_ms"] = cfg.auto_translate_delay_ms;
    obj["update_repo"] = cfg.update_repo;
    obj["auto_check_updates"] = cfg.auto_check_updates;
    obj["hotkey_translate_vk"] = static_cast<int>(cfg.hotkey_translate_vk);
    obj["hotkey_popup_vk"] = static_cast<int>(cfg.hotkey_popup_vk);
    obj["hotkey_swap_vk"] = static_cast<int>(cfg.hotkey_swap_vk);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << json::stringify(obj, true) << "\n";
    return out.good();
}

std::string resolve_api_key(const AppConfig& cfg) {
    if (!cfg.api_key.empty()) return cfg.api_key;
    return get_env_var("NVIDIA_API_KEY");
}

} // namespace mt

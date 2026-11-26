#include "config.hpp"
#include "json_mini.hpp"
#include "languages.hpp"
#include "sse_parser.hpp"
#include "updater.hpp"

#include <cstdio>
#include <filesystem>
#include <string>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void test_languages_and_pivot() {
    CHECK(mt::supported_languages().size() == 37);
    CHECK(mt::find_language("en").has_value());
    CHECK(mt::find_language("zh-CN").has_value());
    CHECK(mt::find_language("es-US").has_value());
    CHECK(!mt::find_language("xx").has_value());

    CHECK(mt::build_pair_prompt("en", "zh-CN") == "en-zh-cn");
    CHECK(mt::build_pair_prompt("es-US", "en") == "es-us-en");

    auto direct = mt::plan_translation_hops("en", "ru", true);
    CHECK(direct.size() == 1);
    CHECK(direct[0].system_prompt == "en-ru");

    auto pivot = mt::plan_translation_hops("ru", "ja", true);
    CHECK(pivot.size() == 2);
    CHECK(pivot[0].system_prompt == "ru-en");
    CHECK(pivot[1].system_prompt == "en-ja");

    auto no_pivot = mt::plan_translation_hops("ru", "ja", false);
    CHECK(no_pivot.size() == 1);
    CHECK(no_pivot[0].system_prompt == "ru-ja");

    CHECK(mt::plan_translation_hops("en", "en", true).empty());
}

void test_json_roundtrip_and_unicode() {
    const std::string src = "Привет, 世界! \"quoted\" \\ line1\nline2\t🚀";
    mt::json::Object obj;
    obj["text"] = src;
    obj["n"] = 42;
    obj["flag"] = true;

    std::string dumped = mt::json::stringify(obj, false);
    auto parsed = mt::json::parse(dumped);
    CHECK(parsed.has_value());
    CHECK(parsed->get("text") != nullptr);
    CHECK(*parsed->get("text")->as_string() == src);
    CHECK(parsed->get("n")->as_number().value() == 42.0);
    CHECK(parsed->get("flag")->as_bool().value() == true);

    auto esc = mt::json::parse(R"({"s":"\u041f\u0440\u0438\u0432\u0435\u0442 \uD83D\uDE80"})");
    CHECK(esc.has_value());
    CHECK(*esc->get("s")->as_string() == "Привет 🚀");
}

void test_chat_request_schema_compliance() {
    std::string req = mt::build_chat_request_json(
        "nvidia/riva-translate-4b-instruct-v2",
        "en-zh-cn",
        "Hello world",
        99999,
        true);

    auto parsed = mt::json::parse(req);
    CHECK(parsed.has_value());
    CHECK(*parsed->get("model")->as_string() == "nvidia/riva-translate-4b-instruct-v2");
    CHECK(parsed->get("temperature")->as_number().value() == 0.0);
    CHECK(parsed->get("top_p") == nullptr);
    CHECK(parsed->get("max_tokens")->as_number().value() == 4096.0);
    CHECK(parsed->get("stream")->as_bool().value() == true);

    const auto* msgs = parsed->get("messages")->as_array();
    CHECK(msgs != nullptr && msgs->size() == 2);
    CHECK(*(*msgs)[0].get("role")->as_string() == "system");
    CHECK(*(*msgs)[0].get("content")->as_string() == "en-zh-cn");
    CHECK(*(*msgs)[1].get("role")->as_string() == "user");
    CHECK(*(*msgs)[1].get("content")->as_string() == "Hello world");
}

void test_sse_stream_and_error_parsing() {
    mt::SseStreamParser parser;
    std::string out;
    auto cb = [&](std::string_view d) { out.append(d); };

    parser.feed("data: {\"choices\":[{\"delta\":{\"content\":\"При", cb);
    parser.feed("вет\"}}]}\r\n\r\ndata: {\"choices\":[{\"delta\":{\"content\":\" мир!\"}}]}\n", cb);
    parser.feed("data: [DONE]\n", cb);
    parser.flush(cb);

    CHECK(parser.done());
    CHECK(out == "Привет мир!");

    auto non_stream = mt::extract_completion_content(
        R"({"choices":[{"message":{"role":"assistant","content":"Bonjour"}}]})");
    CHECK(non_stream.has_value() && *non_stream == "Bonjour");

    std::string err = mt::extract_error_message(
        R"({"title":"Internal Server Error","detail":"worker overloaded"})", 500);
    CHECK(err == "HTTP 500: worker overloaded");
}

void test_config_roundtrip() {
    auto tmp = std::filesystem::temp_directory_path() / "me_translate_test_cfg.json";
    mt::AppConfig cfg;
    cfg.source_lang = "es-us";
    cfg.target_lang = "en";
    cfg.max_tokens = 1024;
    cfg.pivot_via_english = false;
    cfg.auto_copy_result = true;
    cfg.auto_translate_on_type = false;
    cfg.auto_translate_delay_ms = 500;

    CHECK(mt::save_config(tmp, cfg));
    mt::AppConfig loaded = mt::load_config(tmp);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    CHECK(loaded.source_lang == "es-us");
    CHECK(loaded.target_lang == "en");
    CHECK(loaded.max_tokens == 1024);
    CHECK(loaded.pivot_via_english == false);
    CHECK(loaded.auto_copy_result == true);
    CHECK(loaded.auto_translate_on_type == false);
    CHECK(loaded.auto_translate_delay_ms == 500);
}

void test_updater_semver_and_release_parsing() {
    CHECK(mt::compare_semver("1.0.0", "1.1.0") < 0);
    CHECK(mt::compare_semver("1.9.0", "1.10.0") < 0);
    CHECK(mt::compare_semver("v2.0.0", "1.9.9") > 0);
    CHECK(mt::compare_semver("v1.1.0", "1.1.0") == 0);

    const std::string sample = R"({
        "tag_name": "v1.2.0",
        "html_url": "https://github.com/acme/me-translate/releases/tag/v1.2.0",
        "assets": [
            {"name": "Me-Translate-windows-x64.exe", "browser_download_url": "https://example.com/win.exe"},
            {"name": "Me-Translate-macos-arm64.dmg", "browser_download_url": "https://example.com/mac.dmg"},
            {"name": "Me-Translate-linux-x64.tar.gz", "browser_download_url": "https://example.com/linux.tar.gz"}
        ]
    })";

    auto win = mt::parse_github_release(sample, mt::TargetPlatform::Windows);
    CHECK(win.has_value() && win->version == "1.2.0" && win->asset_name == "Me-Translate-windows-x64.exe");

    auto mac = mt::parse_github_release(sample, mt::TargetPlatform::MacOS);
    CHECK(mac.has_value() && mac->asset_name == "Me-Translate-macos-arm64.dmg");

    auto lin = mt::parse_github_release(sample, mt::TargetPlatform::Linux);
    CHECK(lin.has_value() && lin->asset_name == "Me-Translate-linux-x64.tar.gz");
}

} // namespace

int main() {
    test_languages_and_pivot();
    test_json_roundtrip_and_unicode();
    test_chat_request_schema_compliance();
    test_sse_stream_and_error_parsing();
    test_config_roundtrip();
    test_updater_semver_and_release_parsing();

    if (g_failures == 0) {
        std::printf("ALL UNIT TESTS PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "%d TEST(S) FAILED\n", g_failures);
    return 1;
}

#pragma once

#include "config.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mt {

struct TranslateCallbacks {
    std::function<void(std::string_view delta_utf8)> on_delta;
    std::function<void(std::string_view status_utf8)> on_status;
};

struct TranslateResult {
    bool ok{false};
    bool cancelled{false};
    bool used_pivot{false};
    bool from_cache{false};
    int http_status{0};
    long long first_token_ms{0};
    long long elapsed_ms{0};
    std::string translated_utf8;
    std::string error_message;
};

class TranslateClient {
public:
    TranslateClient() = default;
    ~TranslateClient();

    TranslateClient(const TranslateClient&) = delete;
    TranslateClient& operator=(const TranslateClient&) = delete;

    void cancel();

    TranslateResult translate(
        const AppConfig& cfg,
        std::string_view text_utf8,
        const TranslateCallbacks& callbacks);

private:
    bool ensure_connection(
        const std::wstring& host,
        unsigned short port,
        bool use_tls,
        std::string& error_out);

    void close_connection();

    TranslateResult execute_single_hop(
        const AppConfig& cfg,
        std::string_view api_key,
        std::string_view system_pair,
        std::string_view input_utf8,
        bool stream_output,
        const std::function<void(std::string_view)>& on_delta);

    std::atomic<bool> cancel_requested_{false};
    std::mutex handle_mutex_;
    void* session_{nullptr};
    void* connect_{nullptr};
    void* active_request_{nullptr};
    std::wstring cached_host_;
    unsigned short cached_port_{0};
    bool cached_tls_{true};

    std::mutex cache_mutex_;
    std::unordered_map<std::string, std::string> cache_;
};

} // namespace mt

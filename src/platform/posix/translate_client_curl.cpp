#include "translate_client.hpp"
#include "languages.hpp"
#include "sse_parser.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>

namespace mt {

namespace {

constexpr size_t kMaxCacheEntries = 256;

int compute_dynamic_max_tokens(size_t input_bytes, int configured_max) {
    const int estimated = std::max(128, static_cast<int>(input_bytes * 2 + 64));
    return std::clamp(std::min(configured_max, estimated), 1, 4096);
}

struct CurlWriteCtx {
    std::atomic<bool>* cancel_flag{nullptr};
    bool stream_output{true};
    long http_status{0};
    CURL* curl{nullptr};
    SseStreamParser sse;
    std::string accumulated;
    std::string raw_response;
    const std::function<void(std::string_view)>* on_delta{nullptr};
};

size_t on_curl_write(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<CurlWriteCtx*>(userdata);
    if (ctx->cancel_flag && ctx->cancel_flag->load(std::memory_order_acquire)) {
        return 0;
    }
    const size_t n = size * nmemb;
    if (ctx->http_status == 0 && ctx->curl) {
        curl_easy_getinfo(ctx->curl, CURLINFO_RESPONSE_CODE, &ctx->http_status);
    }
    std::string_view piece(ptr, n);
    if (ctx->http_status == 200 && ctx->stream_output) {
        ctx->sse.feed(piece, [&](std::string_view delta) {
            ctx->accumulated.append(delta);
            if (ctx->on_delta && *ctx->on_delta) (*ctx->on_delta)(delta);
        });
    } else {
        ctx->raw_response.append(piece);
    }
    return n;
}

int on_curl_progress(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* cancel_flag = static_cast<std::atomic<bool>*>(clientp);
    return (cancel_flag && cancel_flag->load(std::memory_order_acquire)) ? 1 : 0;
}

} // namespace

TranslateClient::~TranslateClient() {
    cancel();
    close_connection();
}

void TranslateClient::cancel() {
    cancel_requested_.store(true, std::memory_order_release);
}

void TranslateClient::close_connection() {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    if (session_) {
        curl_easy_cleanup(static_cast<CURL*>(session_));
        session_ = nullptr;
    }
}

bool TranslateClient::ensure_connection(const std::wstring&, unsigned short, bool, std::string& error_out) {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    if (session_) return true;
    CURL* curl = curl_easy_init();
    if (!curl) {
        error_out = "curl_easy_init failed";
        return false;
    }
    session_ = curl;
    return true;
}

TranslateResult TranslateClient::translate(
    const AppConfig& cfg,
    std::string_view text_utf8,
    const TranslateCallbacks& callbacks) {
    cancel_requested_.store(false, std::memory_order_release);
    const auto start = std::chrono::steady_clock::now();

    TranslateResult final_res;
    if (text_utf8.empty()) {
        final_res.error_message = "Input text is empty";
        return final_res;
    }

    const std::string api_key = resolve_api_key(cfg);
    if (api_key.empty()) {
        final_res.error_message = "Missing NVIDIA API key";
        return final_res;
    }

    const auto hops = plan_translation_hops(cfg.source_lang, cfg.target_lang, cfg.pivot_via_english);
    if (hops.empty()) {
        if (cfg.source_lang == cfg.target_lang) {
            final_res.ok = true;
            final_res.translated_utf8 = std::string(text_utf8);
            if (callbacks.on_delta) callbacks.on_delta(final_res.translated_utf8);
            return final_res;
        }
        final_res.error_message = "Unsupported language pair";
        return final_res;
    }

    const std::string cache_key =
        cfg.source_lang + "|" + cfg.target_lang + "|" + (cfg.pivot_via_english ? "1|" : "0|") + std::string(text_utf8);
    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        auto it = cache_.find(cache_key);
        if (it != cache_.end()) {
            final_res.ok = true;
            final_res.from_cache = true;
            final_res.translated_utf8 = it->second;
            if (callbacks.on_delta) callbacks.on_delta(final_res.translated_utf8);
            return final_res;
        }
    }

    std::string current_text(text_utf8);
    final_res.used_pivot = hops.size() > 1;
    long long first_tok_ms = 0;

    for (size_t i = 0; i < hops.size(); ++i) {
        if (cancel_requested_.load(std::memory_order_acquire)) {
            final_res.cancelled = true;
            final_res.error_message = "Cancelled";
            return final_res;
        }
        const auto& hop = hops[i];
        const bool is_last = (i + 1 == hops.size());

        if (callbacks.on_status) {
            if (hops.size() > 1) {
                callbacks.on_status("Pivot " + std::to_string(i + 1) + "/2 · " + hop.system_prompt);
            } else {
                callbacks.on_status("Translating · " + hop.system_prompt);
            }
        }

        auto delta_wrapper = [&](std::string_view d) {
            if (first_tok_ms == 0) {
                first_tok_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
            }
            if (callbacks.on_delta) callbacks.on_delta(d);
        };

        auto hop_res = execute_single_hop(
            cfg, api_key, hop.system_prompt, current_text,
            is_last && cfg.stream,
            is_last ? std::function<void(std::string_view)>(delta_wrapper) : nullptr);

        if (!hop_res.ok) {
            hop_res.used_pivot = final_res.used_pivot;
            hop_res.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
            return hop_res;
        }
        current_text = std::move(hop_res.translated_utf8);
        final_res.http_status = hop_res.http_status;
    }

    final_res.ok = true;
    final_res.translated_utf8 = std::move(current_text);
    final_res.first_token_ms = first_tok_ms;
    final_res.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        if (cache_.size() >= kMaxCacheEntries) cache_.clear();
        cache_[cache_key] = final_res.translated_utf8;
    }

    return final_res;
}

TranslateResult TranslateClient::execute_single_hop(
    const AppConfig& cfg,
    std::string_view api_key,
    std::string_view system_pair,
    std::string_view input_utf8,
    bool stream_output,
    const std::function<void(std::string_view)>& on_delta) {
    TranslateResult res;
    if (!ensure_connection({}, 0, true, res.error_message)) return res;

    std::lock_guard<std::mutex> lock(handle_mutex_);
    CURL* curl = static_cast<CURL*>(session_);
    curl_easy_reset(curl);

    const int eff_max_tokens = compute_dynamic_max_tokens(input_utf8.size(), cfg.max_tokens);
    const std::string body = build_chat_request_json(
        cfg.model, system_pair, input_utf8, eff_max_tokens, stream_output);

    struct curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
    hdrs = curl_slist_append(hdrs, stream_output ? "Accept: text/event-stream" : "Accept: application/json");
    std::string auth = "Authorization: Bearer " + std::string(api_key);
    hdrs = curl_slist_append(hdrs, auth.c_str());

    CurlWriteCtx wctx;
    wctx.cancel_flag = &cancel_requested_;
    wctx.stream_output = stream_output;
    wctx.curl = curl;
    wctx.on_delta = &on_delta;

    curl_easy_setopt(curl, CURLOPT_URL, cfg.endpoint_url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "MeTranslate/1.1");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_curl_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_curl_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancel_requested_);

    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    res.http_status = static_cast<int>(status);
    curl_slist_free_all(hdrs);

    if (cancel_requested_.load(std::memory_order_acquire)) {
        res.cancelled = true;
        res.error_message = "Cancelled";
        return res;
    }
    if (code != CURLE_OK) {
        res.error_message = curl_easy_strerror(code);
        return res;
    }
    if (status != 200) {
        if (status == 401 || status == 403) {
            res.error_message = "Authentication failed (" + std::to_string(status) + ")";
        } else if (status == 429) {
            res.error_message = "Rate limit exceeded (HTTP 429)";
        } else {
            res.error_message = extract_error_message(wctx.raw_response, static_cast<int>(status));
        }
        return res;
    }

    if (stream_output) {
        wctx.sse.flush([&](std::string_view delta) {
            wctx.accumulated.append(delta);
            if (on_delta) on_delta(delta);
        });
        res.ok = true;
        res.translated_utf8 = std::move(wctx.accumulated);
        return res;
    }

    auto content = extract_completion_content(wctx.raw_response);
    if (!content) {
        res.error_message = "Unexpected response format";
        return res;
    }
    res.ok = true;
    res.translated_utf8 = std::move(*content);
    if (on_delta && !res.translated_utf8.empty()) on_delta(res.translated_utf8);
    return res;
}

} // namespace mt

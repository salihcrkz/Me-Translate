#include "translate_client.hpp"
#include "languages.hpp"
#include "sse_parser.hpp"
#include "win32_util.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <vector>

namespace mt {

namespace {

constexpr size_t kMaxCacheEntries = 256;

std::string format_win32_error(DWORD code, std::string_view context) {
    wchar_t* msg_buf = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD len = FormatMessageW(flags, nullptr, code, 0, reinterpret_cast<LPWSTR>(&msg_buf), 0, nullptr);
    std::string detail;
    if (len > 0 && msg_buf) {
        detail = wide_to_utf8(std::wstring_view(msg_buf, len));
        LocalFree(msg_buf);
        while (!detail.empty() && (detail.back() == '\r' || detail.back() == '\n')) detail.pop_back();
    }
    if (detail.empty()) {
        return std::string(context) + " (WinHTTP error " + std::to_string(code) + ")";
    }
    return std::string(context) + ": " + detail + " (" + std::to_string(code) + ")";
}

int compute_dynamic_max_tokens(size_t input_bytes, int configured_max) {
    const int estimated = std::max(128, static_cast<int>(input_bytes * 2 + 64));
    return std::clamp(std::min(configured_max, estimated), 1, 4096);
}

} // namespace

TranslateClient::~TranslateClient() {
    cancel();
    close_connection();
}

void TranslateClient::cancel() {
    cancel_requested_.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(handle_mutex_);
    if (active_request_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(active_request_));
        active_request_ = nullptr;
    }
}

void TranslateClient::close_connection() {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    if (active_request_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(active_request_));
        active_request_ = nullptr;
    }
    if (connect_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(connect_));
        connect_ = nullptr;
    }
    if (session_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(session_));
        session_ = nullptr;
    }
    cached_host_.clear();
    cached_port_ = 0;
}

bool TranslateClient::ensure_connection(
    const std::wstring& host,
    unsigned short port,
    bool use_tls,
    std::string& error_out) {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    if (session_ && connect_ && cached_host_ == host && cached_port_ == port && cached_tls_ == use_tls) {
        return true;
    }

    if (connect_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(connect_));
        connect_ = nullptr;
    }

    if (!session_) {
        HINTERNET sess = WinHttpOpen(
            L"MeTranslate/1.1",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!sess) {
            error_out = format_win32_error(GetLastError(), "WinHttpOpen failed");
            return false;
        }
        WinHttpSetTimeouts(sess, 6000, 8000, 15000, 60000);
        DWORD http2 = WINHTTP_PROTOCOL_FLAG_HTTP2;
        WinHttpSetOption(sess, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &http2, sizeof(http2));
        session_ = sess;
    }

    HINTERNET conn = WinHttpConnect(static_cast<HINTERNET>(session_), host.c_str(), port, 0);
    if (!conn) {
        error_out = format_win32_error(GetLastError(), "WinHttpConnect failed");
        return false;
    }

    connect_ = conn;
    cached_host_ = host;
    cached_port_ = port;
    cached_tls_ = use_tls;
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
        final_res.error_message = "Unsupported language pair: " + cfg.source_lang + " -> " + cfg.target_lang;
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

        const bool use_stream = is_last && cfg.stream;
        auto delta_wrapper = [&](std::string_view d) {
            if (first_tok_ms == 0) {
                first_tok_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
            }
            if (callbacks.on_delta) callbacks.on_delta(d);
        };

        auto hop_res = execute_single_hop(
            cfg,
            api_key,
            hop.system_prompt,
            current_text,
            use_stream,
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

    const std::wstring wurl = utf8_to_wide(cfg.endpoint_url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        res.error_message = "Invalid endpoint URL";
        return res;
    }

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (path.empty()) path = L"/";
    const bool use_tls = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    if (!ensure_connection(host, uc.nPort, use_tls, res.error_message)) return res;

    DWORD req_flags = use_tls ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET raw_req = nullptr;
    {
        std::lock_guard<std::mutex> lock(handle_mutex_);
        if (cancel_requested_.load(std::memory_order_acquire)) {
            res.cancelled = true;
            res.error_message = "Cancelled";
            return res;
        }
        raw_req = WinHttpOpenRequest(
            static_cast<HINTERNET>(connect_),
            L"POST",
            path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            req_flags);
        if (!raw_req) {
            res.error_message = format_win32_error(GetLastError(), "WinHttpOpenRequest failed");
            return res;
        }
        active_request_ = raw_req;
    }

    auto clear_active_handle = [&]() {
        std::lock_guard<std::mutex> lock(handle_mutex_);
        if (active_request_ == raw_req) {
            WinHttpCloseHandle(raw_req);
            active_request_ = nullptr;
        }
    };

    const int eff_max_tokens = compute_dynamic_max_tokens(input_utf8.size(), cfg.max_tokens);
    const std::string body = build_chat_request_json(
        cfg.model, system_pair, input_utf8, eff_max_tokens, stream_output);

    std::wstring headers = L"Content-Type: application/json\r\n";
    headers += stream_output ? L"Accept: text/event-stream\r\n" : L"Accept: application/json\r\n";
    headers += L"Authorization: Bearer " + utf8_to_wide(api_key) + L"\r\n";

    BOOL ok = WinHttpSendRequest(
        raw_req,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()),
        0);
    if (!ok) {
        DWORD err = GetLastError();
        clear_active_handle();
        if (cancel_requested_.load(std::memory_order_acquire)) {
            res.cancelled = true;
            res.error_message = "Cancelled";
        } else {
            res.error_message = format_win32_error(err, "Request send failed");
        }
        return res;
    }

    if (!WinHttpReceiveResponse(raw_req, nullptr)) {
        DWORD err = GetLastError();
        clear_active_handle();
        if (cancel_requested_.load(std::memory_order_acquire)) {
            res.cancelled = true;
            res.error_message = "Cancelled";
        } else {
            res.error_message = format_win32_error(err, "Response receive failed");
        }
        return res;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(
        raw_req,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_size,
        WINHTTP_NO_HEADER_INDEX);
    res.http_status = static_cast<int>(status_code);

    std::string raw_response;
    SseStreamParser sse;
    std::string accumulated;
    std::vector<char> chunk_buf(8192);

    while (true) {
        if (cancel_requested_.load(std::memory_order_acquire)) {
            clear_active_handle();
            res.cancelled = true;
            res.error_message = "Cancelled";
            return res;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(raw_req, &avail)) {
            DWORD err = GetLastError();
            clear_active_handle();
            if (cancel_requested_.load(std::memory_order_acquire)) {
                res.cancelled = true;
                res.error_message = "Cancelled";
            } else {
                res.error_message = format_win32_error(err, "Read query failed");
            }
            return res;
        }
        if (avail == 0) break;

        if (avail > chunk_buf.size()) chunk_buf.resize(avail);
        DWORD bytes_read = 0;
        if (!WinHttpReadData(raw_req, chunk_buf.data(), avail, &bytes_read)) {
            DWORD err = GetLastError();
            clear_active_handle();
            if (cancel_requested_.load(std::memory_order_acquire)) {
                res.cancelled = true;
                res.error_message = "Cancelled";
            } else {
                res.error_message = format_win32_error(err, "Read data failed");
            }
            return res;
        }
        if (bytes_read == 0) break;

        std::string_view piece(chunk_buf.data(), bytes_read);
        if (status_code == 200 && stream_output) {
            sse.feed(piece, [&](std::string_view delta) {
                accumulated.append(delta);
                if (on_delta) on_delta(delta);
            });
        } else {
            raw_response.append(piece);
        }
    }

    clear_active_handle();

    if (status_code != 200) {
        if (status_code == 401 || status_code == 403) {
            res.error_message = "Authentication failed (" + std::to_string(status_code) + ")";
        } else if (status_code == 429) {
            res.error_message = "Rate limit exceeded (HTTP 429)";
        } else {
            res.error_message = extract_error_message(raw_response, static_cast<int>(status_code));
        }
        return res;
    }

    if (stream_output) {
        sse.flush([&](std::string_view delta) {
            accumulated.append(delta);
            if (on_delta) on_delta(delta);
        });
        if (accumulated.empty() && !sse.last_error().empty()) {
            res.error_message = sse.last_error();
            return res;
        }
        res.ok = true;
        res.translated_utf8 = std::move(accumulated);
        return res;
    }

    auto content = extract_completion_content(raw_response);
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

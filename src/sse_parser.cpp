#include "sse_parser.hpp"
#include "json_mini.hpp"

#include <algorithm>

namespace mt {

std::string build_chat_request_json(
    std::string_view model,
    std::string_view system_pair,
    std::string_view user_text,
    int max_tokens,
    bool stream) {
    const int clamped_tokens = std::clamp(max_tokens, 1, 4096);

    json::Object sys_msg;
    sys_msg["role"] = "system";
    sys_msg["content"] = std::string(system_pair);

    json::Object usr_msg;
    usr_msg["role"] = "user";
    usr_msg["content"] = std::string(user_text);

    json::Array messages;
    messages.push_back(std::move(sys_msg));
    messages.push_back(std::move(usr_msg));

    json::Object req;
    req["model"] = std::string(model);
    req["messages"] = std::move(messages);
    req["temperature"] = 0.0;
    req["max_tokens"] = clamped_tokens;
    req["stream"] = stream;

    return json::stringify(req, false);
}

std::optional<std::string> extract_completion_content(std::string_view response_json) {
    auto parsed = json::parse(response_json);
    if (!parsed) return std::nullopt;
    const auto* choices = parsed->get("choices");
    if (!choices || !choices->is_array() || choices->as_array()->empty()) return std::nullopt;
    const auto& first = (*choices->as_array())[0];
    const auto* message = first.get("message");
    if (!message) return std::nullopt;
    const auto* content = message->get("content");
    if (!content || !content->is_string()) return std::nullopt;
    return *content->as_string();
}

std::string extract_error_message(std::string_view body, int http_status) {
    auto parsed = json::parse(body);
    if (parsed && parsed->is_object()) {
        if (const auto* detail = parsed->get("detail")) {
            if (detail->is_string() && !detail->as_string()->empty()) {
                return "HTTP " + std::to_string(http_status) + ": " + *detail->as_string();
            }
        }
        if (const auto* title = parsed->get("title")) {
            if (title->is_string() && !title->as_string()->empty()) {
                return "HTTP " + std::to_string(http_status) + ": " + *title->as_string();
            }
        }
        if (const auto* err = parsed->get("error")) {
            if (err->is_string() && !err->as_string()->empty()) {
                return "HTTP " + std::to_string(http_status) + ": " + *err->as_string();
            }
            if (const auto* msg = err->get("message")) {
                if (msg->is_string() && !msg->as_string()->empty()) {
                    return "HTTP " + std::to_string(http_status) + ": " + *msg->as_string();
                }
            }
        }
    }
    if (!body.empty()) {
        std::string snippet(body.substr(0, std::min<size_t>(240, body.size())));
        return "HTTP " + std::to_string(http_status) + ": " + snippet;
    }
    return "HTTP " + std::to_string(http_status);
}

void SseStreamParser::feed(std::string_view chunk, const DeltaCallback& on_delta) {
    buffer_.append(chunk);
    size_t start = 0;
    while (true) {
        size_t nl = buffer_.find('\n', start);
        if (nl == std::string::npos) break;
        std::string_view line(buffer_.data() + start, nl - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        process_line(line, on_delta);
        start = nl + 1;
    }
    if (start > 0) buffer_.erase(0, start);
}

void SseStreamParser::flush(const DeltaCallback& on_delta) {
    if (!buffer_.empty()) {
        std::string_view line = buffer_;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        process_line(line, on_delta);
        buffer_.clear();
    }
}

void SseStreamParser::process_line(std::string_view line, const DeltaCallback& on_delta) {
    if (done_ || line.empty() || line.front() == ':') return;

    constexpr std::string_view kPrefix = "data:";
    if (line.size() < kPrefix.size() || line.substr(0, kPrefix.size()) != kPrefix) return;

    std::string_view payload = line.substr(kPrefix.size());
    while (!payload.empty() && payload.front() == ' ') payload.remove_prefix(1);
    if (payload.empty()) return;

    if (payload == "[DONE]") {
        done_ = true;
        return;
    }

    auto parsed = json::parse(payload);
    if (!parsed) {
        last_error_ = "Malformed SSE JSON chunk";
        return;
    }

    const auto* choices = parsed->get("choices");
    if (!choices || !choices->is_array() || choices->as_array()->empty()) return;
    const auto& first = (*choices->as_array())[0];
    const auto* delta = first.get("delta");
    if (!delta) return;
    const auto* content = delta->get("content");
    if (content && content->is_string() && !content->as_string()->empty()) {
        if (on_delta) on_delta(*content->as_string());
    }
}

} // namespace mt

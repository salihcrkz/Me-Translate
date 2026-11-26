#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace mt {

std::string build_chat_request_json(
    std::string_view model,
    std::string_view system_pair,
    std::string_view user_text,
    int max_tokens,
    bool stream);

std::optional<std::string> extract_completion_content(std::string_view response_json);
std::string extract_error_message(std::string_view body, int http_status);

class SseStreamParser {
public:
    using DeltaCallback = std::function<void(std::string_view delta_text)>;

    void feed(std::string_view chunk, const DeltaCallback& on_delta);
    void flush(const DeltaCallback& on_delta);

    bool done() const { return done_; }
    const std::string& last_error() const { return last_error_; }

private:
    void process_line(std::string_view line, const DeltaCallback& on_delta);

    std::string buffer_;
    bool done_{false};
    std::string last_error_;
};

} // namespace mt

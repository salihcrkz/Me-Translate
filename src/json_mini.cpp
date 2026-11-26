#include "json_mini.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace mt::json {

std::string escape_string(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    out.push_back('"');
    for (unsigned char c : input) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string stringify(const Value& value, bool pretty, int indent) {
    if (value.is_null()) return "null";
    if (auto b = value.as_bool()) return *b ? "true" : "false";
    if (auto n = value.as_number()) {
        if (!std::isfinite(*n)) return "null";
        double intpart = 0.0;
        if (std::modf(*n, &intpart) == 0.0 && *n >= -9007199254740992.0 && *n <= 9007199254740992.0) {
            return std::to_string(static_cast<int64_t>(intpart));
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6g", *n);
        return buf;
    }
    if (auto s = value.as_string()) return escape_string(*s);
    if (auto arr = value.as_array()) {
        if (arr->empty()) return "[]";
        std::string out = "[";
        for (size_t i = 0; i < arr->size(); ++i) {
            if (i > 0) out += ",";
            if (pretty) {
                out += "\n";
                out.append(static_cast<size_t>(indent + 2), ' ');
            }
            out += stringify((*arr)[i], pretty, indent + 2);
        }
        if (pretty) {
            out += "\n";
            out.append(static_cast<size_t>(indent), ' ');
        }
        out += "]";
        return out;
    }
    if (auto obj = value.as_object()) {
        if (obj->empty()) return "{}";
        std::string out = "{";
        bool first = true;
        for (const auto& [k, v] : *obj) {
            if (!first) out += ",";
            first = false;
            if (pretty) {
                out += "\n";
                out.append(static_cast<size_t>(indent + 2), ' ');
            }
            out += escape_string(k);
            out += pretty ? ": " : ":";
            out += stringify(v, pretty, indent + 2);
        }
        if (pretty) {
            out += "\n";
            out.append(static_cast<size_t>(indent), ' ');
        }
        out += "}";
        return out;
    }
    return "null";
}

namespace {

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    explicit Parser(std::string_view input) : s_(input) {}

    std::optional<Value> parse_root() {
        skip_ws();
        auto val = parse_value(0);
        if (!val) return std::nullopt;
        skip_ws();
        if (pos_ != s_.size()) return std::nullopt;
        return val;
    }

private:
    static constexpr int kMaxDepth = 64;
    std::string_view s_;
    size_t pos_{0};

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    std::optional<Value> parse_value(int depth) {
        if (depth > kMaxDepth) return std::nullopt;
        skip_ws();
        if (pos_ >= s_.size()) return std::nullopt;
        char c = s_[pos_];
        if (c == '{') return parse_object(depth + 1);
        if (c == '[') return parse_array(depth + 1);
        if (c == '"') {
            auto str = parse_string();
            if (!str) return std::nullopt;
            return Value(std::move(*str));
        }
        if (c == 't') return parse_literal("true", Value(true));
        if (c == 'f') return parse_literal("false", Value(false));
        if (c == 'n') return parse_literal("null", Value(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        return std::nullopt;
    }

    std::optional<Value> parse_literal(std::string_view lit, Value val) {
        if (s_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return val;
        }
        return std::nullopt;
    }

    std::optional<uint16_t> parse_hex4() {
        if (pos_ + 4 > s_.size()) return std::nullopt;
        uint16_t out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<uint16_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<uint16_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') out |= static_cast<uint16_t>(10 + (c - 'A'));
            else return std::nullopt;
        }
        return out;
    }

    std::optional<std::string> parse_string() {
        if (pos_ >= s_.size() || s_[pos_] != '"') return std::nullopt;
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) return std::nullopt;
            char esc = s_[pos_++];
            switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    auto u1 = parse_hex4();
                    if (!u1) return std::nullopt;
                    uint32_t cp = *u1;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            auto u2 = parse_hex4();
                            if (!u2 || *u2 < 0xDC00 || *u2 > 0xDFFF) return std::nullopt;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (*u2 - 0xDC00));
                        } else {
                            return std::nullopt;
                        }
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Value> parse_number() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return std::nullopt;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        double val = 0.0;
        auto res = std::from_chars(s_.data() + start, s_.data() + pos_, val);
        if (res.ec != std::errc{}) return std::nullopt;
        return Value(val);
    }

    std::optional<Value> parse_array(int depth) {
        ++pos_;
        Array arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return Value(std::move(arr));
        }
        while (pos_ < s_.size()) {
            auto elem = parse_value(depth);
            if (!elem) return std::nullopt;
            arr.push_back(std::move(*elem));
            skip_ws();
            if (pos_ >= s_.size()) return std::nullopt;
            if (s_[pos_] == ']') {
                ++pos_;
                return Value(std::move(arr));
            }
            if (s_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }

    std::optional<Value> parse_object(int depth) {
        ++pos_;
        Object obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return Value(std::move(obj));
        }
        while (pos_ < s_.size()) {
            skip_ws();
            auto key = parse_string();
            if (!key) return std::nullopt;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return std::nullopt;
            ++pos_;
            auto val = parse_value(depth);
            if (!val) return std::nullopt;
            obj[std::move(*key)] = std::move(*val);
            skip_ws();
            if (pos_ >= s_.size()) return std::nullopt;
            if (s_[pos_] == '}') {
                ++pos_;
                return Value(std::move(obj));
            }
            if (s_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }
};

} // namespace

std::optional<Value> parse(std::string_view text) {
    Parser p(text);
    return p.parse_root();
}

} // namespace mt::json

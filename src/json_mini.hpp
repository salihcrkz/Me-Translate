#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mt::json {

struct Value;
using Object = std::map<std::string, Value>;
using Array = std::vector<Value>;

struct Value {
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
    Storage data{nullptr};

    Value() = default;
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(int n) : data(static_cast<double>(n)) {}
    Value(int64_t n) : data(static_cast<double>(n)) {}
    Value(double d) : data(d) {}
    Value(const char* s) : data(std::string(s)) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_number() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array() const { return std::holds_alternative<Array>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }

    const std::string* as_string() const { return std::get_if<std::string>(&data); }
    const Array* as_array() const { return std::get_if<Array>(&data); }
    const Object* as_object() const { return std::get_if<Object>(&data); }
    std::optional<bool> as_bool() const {
        if (auto p = std::get_if<bool>(&data)) return *p;
        return std::nullopt;
    }
    std::optional<double> as_number() const {
        if (auto p = std::get_if<double>(&data)) return *p;
        return std::nullopt;
    }

    const Value* get(std::string_view key) const {
        const auto* obj = as_object();
        if (!obj) return nullptr;
        auto it = obj->find(std::string(key));
        return it == obj->end() ? nullptr : &it->second;
    }
};

std::string escape_string(std::string_view input);
std::string stringify(const Value& value, bool pretty = false, int indent = 0);
std::optional<Value> parse(std::string_view text);

} // namespace mt::json

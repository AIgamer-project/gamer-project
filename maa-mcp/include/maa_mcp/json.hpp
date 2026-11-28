/**
 * @file json.hpp
 * @brief Minimal dependency-free JSON value, parser and serializer.
 */

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mjson {

class Value;

using Array = std::vector<Value>;
using Member = std::pair<std::string, Value>;
using Object = std::vector<Member>;

class Value
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool v) : type_(Type::Bool), bool_(v) {}
    Value(int v) : type_(Type::Number), num_(v) {}
    Value(int64_t v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(double v) : type_(Type::Number), num_(v) {}
    Value(const char* v) : type_(Type::String), str_(v ? v : "") {}
    Value(std::string_view v) : type_(Type::String), str_(v) {}
    Value(std::string v) : type_(Type::String), str_(std::move(v)) {}

    static Value object()
    {
        Value v;
        v.type_ = Type::Object;
        return v;
    }

    static Value array()
    {
        Value v;
        v.type_ = Type::Array;
        return v;
    }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
    double as_double(double def = 0) const { return type_ == Type::Number ? num_ : def; }
    int as_int(int def = 0) const { return type_ == Type::Number ? static_cast<int>(num_) : def; }
    std::string as_string(std::string def = {}) const { return type_ == Type::String ? str_ : def; }

    const Value* find(std::string_view key) const
    {
        if (type_ != Type::Object) {
            return nullptr;
        }
        for (const auto& m : obj_) {
            if (m.first == key) {
                return &m.second;
            }
        }
        return nullptr;
    }

    Value* find(std::string_view key)
    {
        if (type_ != Type::Object) {
            return nullptr;
        }
        for (auto& m : obj_) {
            if (m.first == key) {
                return &m.second;
            }
        }
        return nullptr;
    }

    bool has(std::string_view key) const { return find(key) != nullptr; }

    void set(std::string key, Value v)
    {
        if (type_ != Type::Object) {
            type_ = Type::Object;
            obj_.clear();
        }
        for (auto& m : obj_) {
            if (m.first == key) {
                m.second = std::move(v);
                return;
            }
        }
        obj_.emplace_back(std::move(key), std::move(v));
    }

    void push_back(Value v)
    {
        if (type_ != Type::Array) {
            type_ = Type::Array;
            arr_.clear();
        }
        arr_.push_back(std::move(v));
    }

    const Array& items() const { return arr_; }
    const Object& members() const { return obj_; }

    std::string dump() const
    {
        std::string out;
        dump_to(out);
        return out;
    }

    static bool parse(std::string_view text, Value& out, std::string& err);

private:
    void dump_to(std::string& out) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    Array arr_;
    Object obj_;
};

namespace detail {

inline void escape_string(std::string_view s, std::string& out)
{
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            }
            else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
}

inline void append_utf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser
{
public:
    Parser(std::string_view text) : text_(text) {}

    bool parse(Value& out)
    {
        skip_ws();
        if (!parse_value(out)) {
            return false;
        }
        skip_ws();
        if (pos_ != text_.size()) {
            return fail("trailing characters");
        }
        return true;
    }

    const std::string& error() const { return err_; }

private:
    bool fail(std::string msg)
    {
        if (err_.empty()) {
            err_ = std::move(msg) + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    void skip_ws()
    {
        while (pos_ < text_.size()) {
            char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                pos_++;
            }
            else {
                break;
            }
        }
    }

    bool literal(std::string_view lit)
    {
        if (text_.compare(pos_, lit.size(), lit) != 0) {
            return fail("invalid literal");
        }
        pos_ += lit.size();
        return true;
    }

    bool parse_value(Value& out)
    {
        if (pos_ >= text_.size()) {
            return fail("unexpected end of input");
        }
        char c = text_[pos_];
        switch (c) {
        case '{': return parse_object(out);
        case '[': return parse_array(out);
        case '"': {
            std::string s;
            if (!parse_string(s)) {
                return false;
            }
            out = Value(std::move(s));
            return true;
        }
        case 't':
            if (!literal("true")) {
                return false;
            }
            out = Value(true);
            return true;
        case 'f':
            if (!literal("false")) {
                return false;
            }
            out = Value(false);
            return true;
        case 'n':
            if (!literal("null")) {
                return false;
            }
            out = Value();
            return true;
        default: return parse_number(out);
        }
    }

    bool parse_number(Value& out)
    {
        size_t start = pos_;
        if (pos_ < text_.size() && (text_[pos_] == '-' || text_[pos_] == '+')) {
            pos_++;
        }
        bool any = false;
        while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            pos_++;
            any = true;
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            pos_++;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                pos_++;
                any = true;
            }
        }
        if (!any) {
            return fail("invalid number");
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            pos_++;
            if (pos_ < text_.size() && (text_[pos_] == '-' || text_[pos_] == '+')) {
                pos_++;
            }
            bool expd = false;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                pos_++;
                expd = true;
            }
            if (!expd) {
                return fail("invalid exponent");
            }
        }
        out = Value(std::strtod(std::string(text_.substr(start, pos_ - start)).c_str(), nullptr));
        return true;
    }

    bool parse_string(std::string& out)
    {
        if (pos_ >= text_.size() || text_[pos_] != '"') {
            return fail("expected string");
        }
        pos_++;
        out.clear();
        while (pos_ < text_.size()) {
            char c = text_[pos_];
            if (c == '"') {
                pos_++;
                return true;
            }
            if (c == '\\') {
                pos_++;
                if (pos_ >= text_.size()) {
                    return fail("unterminated escape");
                }
                char e = text_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parse_hex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 1 < text_.size() && text_[pos_] == '\\'
                        && text_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!parse_hex4(low)) {
                            return false;
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: return fail("invalid escape");
                }
                continue;
            }
            out.push_back(c);
            pos_++;
        }
        return fail("unterminated string");
    }

    bool parse_hex4(uint32_t& cp)
    {
        if (pos_ + 4 > text_.size()) {
            return fail("invalid unicode escape");
        }
        cp = 0;
        for (int i = 0; i < 4; i++) {
            char c = text_[pos_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') {
                cp |= static_cast<uint32_t>(c - '0');
            }
            else if (c >= 'a' && c <= 'f') {
                cp |= static_cast<uint32_t>(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F') {
                cp |= static_cast<uint32_t>(c - 'A' + 10);
            }
            else {
                return fail("invalid unicode escape");
            }
        }
        return true;
    }

    bool parse_array(Value& out)
    {
        pos_++; // '['
        out = Value::array();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            pos_++;
            return true;
        }
        while (true) {
            skip_ws();
            Value v;
            if (!parse_value(v)) {
                return false;
            }
            out.push_back(std::move(v));
            skip_ws();
            if (pos_ >= text_.size()) {
                return fail("unterminated array");
            }
            if (text_[pos_] == ',') {
                pos_++;
                continue;
            }
            if (text_[pos_] == ']') {
                pos_++;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parse_object(Value& out)
    {
        pos_++; // '{'
        out = Value::object();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            pos_++;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                return fail("expected ':'");
            }
            pos_++;
            skip_ws();
            Value v;
            if (!parse_value(v)) {
                return false;
            }
            out.set(std::move(key), std::move(v));
            skip_ws();
            if (pos_ >= text_.size()) {
                return fail("unterminated object");
            }
            if (text_[pos_] == ',') {
                pos_++;
                continue;
            }
            if (text_[pos_] == '}') {
                pos_++;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    std::string_view text_;
    size_t pos_ = 0;
    std::string err_;
};

} // namespace detail

inline void Value::dump_to(std::string& out) const
{
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
        char buf[40];
        if (num_ == static_cast<double>(static_cast<int64_t>(num_)) && num_ < 1e15 && num_ > -1e15) {
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(num_));
        }
        else {
            std::snprintf(buf, sizeof(buf), "%.12g", num_);
        }
        out += buf;
        break;
    }
    case Type::String: detail::escape_string(str_, out); break;
    case Type::Array: {
        out.push_back('[');
        for (size_t i = 0; i < arr_.size(); i++) {
            if (i) {
                out.push_back(',');
            }
            arr_[i].dump_to(out);
        }
        out.push_back(']');
        break;
    }
    case Type::Object: {
        out.push_back('{');
        for (size_t i = 0; i < obj_.size(); i++) {
            if (i) {
                out.push_back(',');
            }
            detail::escape_string(obj_[i].first, out);
            out.push_back(':');
            obj_[i].second.dump_to(out);
        }
        out.push_back('}');
        break;
    }
    }
}

inline bool Value::parse(std::string_view text, Value& out, std::string& err)
{
    detail::Parser parser(text);
    if (parser.parse(out)) {
        return true;
    }
    err = parser.error();
    return false;
}

} // namespace mjson

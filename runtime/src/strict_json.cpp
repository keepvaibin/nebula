// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// strict_json.h: the parser.
#include "galaxy/strict_json.h"

#include <cctype>
#include <cmath>
#include <cstdlib>

namespace galaxy::json {

Value::Value() = default;
Value::Value(const Value&) = default;
Value::Value(Value&&) noexcept = default;
Value& Value::operator=(const Value&) = default;
Value& Value::operator=(Value&&) noexcept = default;
Value::~Value() = default;

const Value* Value::find(std::string_view key) const noexcept {
    if (type != Object) return nullptr;
    for (const Member& member : fields) {
        if (member.first == key) return &member.second;
    }
    return nullptr;
}

namespace {

class Parser {
public:
    Parser(std::string_view text, bool unicode) : s_(text), unicode_(unicode) {}
    bool parse(Value& out) {
        if (!value(out, 0)) return false;
        space();
        return i_ == s_.size();
    }

private:
    void space() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
    }
    bool literal(std::string_view word) {
        if (s_.substr(i_, word.size()) != word) return false;
        i_ += word.size();
        return true;
    }
    bool string(std::string& out) {
        if (i_ >= s_.size() || s_[i_] != '"') return false;
        ++i_;
        while (i_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[i_++]);
            if (c == '"') return true;
            if (c < 0x20u || (!unicode_ && c >= 0x7fu)) return false;  // the schema's texts are printable ASCII
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (i_ >= s_.size()) return false;
            const char e = s_[i_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': case 'f': case 'n': case 'r': case 't':
                    if (!unicode_) return false;  // control characters
                    out.push_back(e == 'b' ? '\b' : e == 'f' ? '\f' : e == 'n' ? '\n' : e == 'r' ? '\r' : '\t');
                    break;
                case 'u': {
                    unsigned code = hex4();
                    if (!unicode_) {
                        if (code < 0x20u || code >= 0x7fu) return false;
                        out.push_back(static_cast<char>(code));
                        break;
                    }
                    if (code >= 0xD800u && code <= 0xDBFFu) {  // a pair of surrogates
                        if (!literal("\\u")) return false;
                        const unsigned low = hex4();
                        if (low < 0xDC00u || low > 0xDFFFu) return false;
                        code = 0x10000u + ((code - 0xD800u) << 10u) + (low - 0xDC00u);
                    } else if (code == 0u || code > 0xFFFFu || (code >= 0xDC00u && code <= 0xDFFFu)) {
                        return false;
                    }
                    append_utf8(out, code);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    // Four hex digits; over 0xFFFF when they are not there.
    unsigned hex4() {
        if (i_ + 4u > s_.size()) return 0x10000u;
        unsigned code = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = s_[i_++];
            if (h >= '0' && h <= '9') code = code * 16u + static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f') code = code * 16u + static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code = code * 16u + static_cast<unsigned>(h - 'A' + 10);
            else return 0x10000u;
        }
        return code;
    }
    static void append_utf8(std::string& out, unsigned code) {
        if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
            return;
        }
        const int more = code < 0x800u ? 1 : code < 0x10000u ? 2 : 3;
        out.push_back(static_cast<char>((0xFF00u >> (more + 1)) | (code >> (6 * more))));
        for (int i = more - 1; i >= 0; --i) out.push_back(static_cast<char>(0x80u | ((code >> (6 * i)) & 0x3Fu)));
    }
    bool number(Value& out) {
        const std::size_t start = i_;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        if (i_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[i_]))) return false;
        if (s_[i_] == '0') {
            ++i_;
        } else {
            while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        }
        bool integer = true;
        if (i_ < s_.size() && s_[i_] == '.') {
            integer = false;
            ++i_;
            if (i_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[i_]))) return false;
            while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        }
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            integer = false;
            ++i_;
            if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            if (i_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[i_]))) return false;
            while (i_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_]))) ++i_;
        }
        if (i_ - start > 32u) return false;
        const std::string digits(s_.substr(start, i_ - start));
        out.type = Value::Number;
        out.number = std::strtod(digits.c_str(), nullptr);
        out.integer = integer;
        return std::isfinite(out.number);
    }
    bool value(Value& out, int depth) {
        if (depth > 12) return false;
        space();
        if (i_ >= s_.size()) return false;
        const char c = s_[i_];
        if (c == '{') {
            ++i_;
            out.type = Value::Object;
            space();
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
                return true;
            }
            for (;;) {
                space();
                std::string key;
                if (!string(key)) return false;
                for (const auto& field : out.fields) {
                    if (field.first == key) return false;
                }
                space();
                if (i_ >= s_.size() || s_[i_++] != ':') return false;
                Value item;
                if (!value(item, depth + 1)) return false;
                out.fields.push_back(Member{std::move(key), std::move(item)});
                space();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                return i_ < s_.size() && s_[i_++] == '}';
            }
        }
        if (c == '[') {
            ++i_;
            out.type = Value::Array;
            space();
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
                return true;
            }
            for (;;) {
                Value item;
                if (!value(item, depth + 1)) return false;
                out.items.push_back(std::move(item));
                space();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                return i_ < s_.size() && s_[i_++] == ']';
            }
        }
        if (c == '"') {
            out.type = Value::String;
            return string(out.text);
        }
        if (c == 't' || c == 'f') {
            out.type = Value::Bool;
            out.boolean = c == 't';
            return literal(c == 't' ? "true" : "false");
        }
        if (c == 'n') return literal("null");
        return number(out);
    }

    std::string_view s_;
    std::size_t i_ = 0;
    bool unicode_;
};

// Well-formed UTF-8: no overlong form, no surrogate, nothing past U+10FFFF.
bool well_formed(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80u) {
            ++i;
            continue;
        }
        const std::size_t more = c >= 0xC2u && c <= 0xDFu ? 1u : c >= 0xE0u && c <= 0xEFu ? 2u
                                 : c >= 0xF0u && c <= 0xF4u ? 3u : 0u;
        if (more == 0u || i + more >= s.size()) return false;
        const auto next = static_cast<unsigned char>(s[i + 1u]);
        const unsigned low = c == 0xE0u ? 0xA0u : c == 0xF0u ? 0x90u : 0x80u;
        const unsigned high = c == 0xEDu ? 0x9Fu : c == 0xF4u ? 0x8Fu : 0xBFu;
        if (next < low || next > high) return false;
        for (std::size_t k = 2; k <= more; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0u) != 0x80u) return false;
        }
        i += more + 1u;
    }
    return true;
}

}  // namespace

bool parse(std::string_view text, Value& out) {
    out = Value{};
    return Parser(text, false).parse(out);
}

bool parse_utf8(std::string_view text, Value& out) {
    out = Value{};
    return well_formed(text) && Parser(text, true).parse(out);
}

}  // namespace galaxy::json

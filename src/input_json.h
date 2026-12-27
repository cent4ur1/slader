#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace sladar::input_json {

struct value {
    enum class kind { other, object, string, number } type{kind::other};
    std::map<std::string, value, std::less<>> members;
    std::string text;

    const value* member(std::string_view name) const {
        const auto iter = members.find(name);
        return iter == members.end() ? nullptr : &iter->second;
    }

    const std::string* string(std::string_view name) const {
        const auto* field = member(name);
        return field && field->type == kind::string ? &field->text : nullptr;
    }

    std::optional<float> number(std::string_view name) const {
        const auto* field = member(name);
        if (!field || field->type != kind::number)
            return {};
        float result{};
        const auto parsed = std::from_chars(field->text.data(), field->text.data() + field->text.size(), result);
        if (parsed.ec != std::errc{} || !std::isfinite(result))
            return {};
        return result;
    }
};

class reader {
public:
    explicit reader(std::string_view input) : input_{input} {
    }

    std::optional<value> object() {
        value root;
        if (!read(root, 0) || root.type != value::kind::object)
            return {};
        whitespace();
        if (!input_.empty())
            return {};
        return root;
    }

private:
    void whitespace() {
        const auto end = input_.find_first_not_of(" \r\n\t");
        input_.remove_prefix(end == input_.npos ? input_.size() : end);
    }

    bool take(char c) {
        if (!input_.starts_with(c))
            return false;
        input_.remove_prefix(1);
        return true;
    }

    bool hex4(std::uint32_t& result) {
        if (input_.size() < 4)
            return false;
        const auto parsed = std::from_chars(input_.data(), input_.data() + 4, result, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != input_.data() + 4)
            return false;
        input_.remove_prefix(4);
        return true;
    }

    static void append_utf8(std::string& result, std::uint32_t code) {
        if (code < 0x80) {
            result.push_back(static_cast<char>(code));
            return;
        }
        const int extra = code < 0x800 ? 1 : (code < 0x10000 ? 2 : 3);
        result.push_back(static_cast<char>((extra == 1 ? 0xc0 : (extra == 2 ? 0xe0 : 0xf0)) | (code >> (6 * extra))));
        for (int i = extra - 1; i >= 0; --i)
            result.push_back(static_cast<char>(0x80 | ((code >> (6 * i)) & 0x3f)));
    }

    bool unicode_escape(std::string& result) {
        std::uint32_t code{};
        if (!hex4(code) || (code >= 0xdc00 && code <= 0xdfff))
            return false;
        if (code >= 0xd800 && code <= 0xdbff) {
            std::uint32_t low{};
            if (!take('\\') || !take('u') || !hex4(low) || low < 0xdc00 || low > 0xdfff)
                return false;
            code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
        }
        append_utf8(result, code);
        return true;
    }

    bool string(std::string& result) {
        if (!take('"'))
            return false;
        while (!input_.empty()) {
            if (take('"'))
                return true;
            if (take('\\')) {
                if (take('u')) {
                    if (!unicode_escape(result))
                        return false;
                    continue;
                }
                constexpr std::string_view escapes = "\"\\/bfnrt";
                constexpr std::string_view replacements = "\"\\/\b\f\n\r\t";
                if (input_.empty())
                    return false;
                const auto i = escapes.find(input_.front());
                if (i == escapes.npos)
                    return false;
                result.push_back(replacements[i]);
                input_.remove_prefix(1);
                continue;
            }
            const auto byte = static_cast<unsigned char>(input_.front());
            if (byte < 0x20 || byte >= 0xf5 || (byte >= 0x80 && byte < 0xc2))
                return false;
            const unsigned length = byte < 0x80 ? 1 : (byte <= 0xdf ? 2 : (byte <= 0xef ? 3 : 4));
            if (input_.size() < length)
                return false;
            for (unsigned i = 1; i < length; ++i) {
                const auto part = static_cast<unsigned char>(input_[i]);
                if ((part & 0xc0) != 0x80)
                    return false;
                if (i == 1 && ((byte == 0xe0 && part < 0xa0) || (byte == 0xed && part >= 0xa0) ||
                               (byte == 0xf0 && part < 0x90) || (byte == 0xf4 && part >= 0x90)))
                    return false;
            }
            result.append(input_.substr(0, length));
            input_.remove_prefix(length);
        }
        return false;
    }

    bool digits() {
        const auto before = input_.size();
        while (!input_.empty() && input_.front() >= '0' && input_.front() <= '9')
            input_.remove_prefix(1);
        return input_.size() != before;
    }

    bool read(value& result, unsigned depth) {
        if (depth > 32)
            return false;
        whitespace();
        if (take('{')) {
            result.type = value::kind::object;
            whitespace();
            if (take('}'))
                return true;
            do {
                whitespace();
                std::string key;
                if (!string(key))
                    return false;
                whitespace();
                if (!take(':'))
                    return false;
                auto [iter, inserted] = result.members.try_emplace(std::move(key));
                if (!inserted || !read(iter->second, depth + 1))
                    return false;
                whitespace();
            } while (take(','));
            return take('}');
        }
        if (take('[')) {
            whitespace();
            if (take(']'))
                return true;
            do {
                value item;
                if (!read(item, depth + 1))
                    return false;
                whitespace();
            } while (take(','));
            return take(']');
        }
        if (input_.starts_with('"')) {
            result.type = value::kind::string;
            return string(result.text);
        }
        for (std::string_view literal : {"true", "false", "null"}) {
            if (input_.starts_with(literal)) {
                input_.remove_prefix(literal.size());
                return true;
            }
        }
        const auto start = input_;
        take('-');
        if (!take('0') && !digits())
            return false;
        if (take('.') && !digits())
            return false;
        if (take('e') || take('E')) {
            if (!take('+'))
                take('-');
            if (!digits())
                return false;
        }
        result.type = value::kind::number;
        result.text = start.substr(0, start.size() - input_.size());
        return true;
    }

    std::string_view input_;
};

}  // namespace sladar::input_json

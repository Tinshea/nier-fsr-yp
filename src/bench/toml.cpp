#include "bench/toml.h"

#include <cstdlib>

namespace bench::toml {
namespace {

using json::Value;

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    bool run(Value& root, std::string* error) {
        root = Value{};
        root.type = Value::Type::Object;
        Value* table = &root;
        while (true) {
            skip_blank_lines();
            if (at_end()) {
                return true;
            }
            if (peek() == '[') {
                const bool array = peek(1) == '[';
                pos_ += array ? 2 : 1;
                skip_spaces();
                std::string key;
                if (!read_key(key)) {
                    return fail(error, "bad table name");
                }
                skip_spaces();
                if (!eat(']') || (array && !eat(']'))) {
                    return fail(error, "expected ]");
                }
                if (!end_of_line()) {
                    return fail(error, "text after the table header");
                }
                Value* existing = member(root, key);
                if (array) {
                    if (!existing) {
                        Value list;
                        list.type = Value::Type::Array;
                        root.object.emplace_back(key, std::move(list));
                        existing = &root.object.back().second;
                    } else if (existing->type != Value::Type::Array) {
                        return fail(error, "\"" + key + "\" is not an array of tables");
                    }
                    Value item;
                    item.type = Value::Type::Object;
                    existing->array.push_back(std::move(item));
                    table = &existing->array.back();
                } else {
                    if (existing) {
                        return fail(error, "table \"" + key + "\" defined twice");
                    }
                    Value item;
                    item.type = Value::Type::Object;
                    root.object.emplace_back(key, std::move(item));
                    table = &root.object.back().second;
                }
                continue;
            }
            std::string key;
            if (!read_key(key)) {
                return fail(error, "expected a key");
            }
            skip_spaces();
            if (peek() == '.') {
                return fail(error, "dotted keys are not supported");
            }
            if (!eat('=')) {
                return fail(error, "expected =");
            }
            skip_spaces();
            Value value;
            if (!read_value(value, error)) {
                return false;
            }
            if (member(*table, key)) {
                return fail(error, "key \"" + key + "\" defined twice");
            }
            table->object.emplace_back(key, std::move(value));
            if (!end_of_line()) {
                return fail(error, "text after the value");
            }
        }
    }

private:
    static Value* member(Value& object, const std::string& key) {
        for (auto& [k, v] : object.object) {
            if (k == key) {
                return &v;
            }
        }
        return nullptr;
    }

    bool at_end() const { return pos_ >= s_.size(); }
    char peek(size_t ahead = 0) const { return pos_ + ahead < s_.size() ? s_[pos_ + ahead] : '\0'; }
    bool eat(char c) {
        if (peek() == c) {
            ++pos_;
            return true;
        }
        return false;
    }
    void skip_spaces() {
        while (peek() == ' ' || peek() == '\t') {
            ++pos_;
        }
    }
    void skip_comment() {
        if (peek() == '#') {
            while (!at_end() && peek() != '\n') {
                ++pos_;
            }
        }
    }
    void newline() {
        if (peek() == '\r') {
            ++pos_;
        }
        if (peek() == '\n') {
            ++pos_;
            ++line_;
        }
    }
    void skip_blank_lines() {
        while (!at_end()) {
            skip_spaces();
            skip_comment();
            if (peek() == '\r' || peek() == '\n') {
                newline();
            } else {
                return;
            }
        }
    }
    // Inside arrays and inline tables: spaces, comments and new lines.
    void skip_all() {
        while (!at_end()) {
            skip_spaces();
            skip_comment();
            if (peek() == '\r' || peek() == '\n') {
                newline();
            } else {
                return;
            }
        }
    }
    bool end_of_line() {
        skip_spaces();
        skip_comment();
        if (at_end()) {
            return true;
        }
        if (peek() == '\r' || peek() == '\n') {
            newline();
            return true;
        }
        return false;
    }

    bool fail(std::string* error, const std::string& why) const {
        if (error) {
            *error = "line " + std::to_string(line_) + ": " + why;
        }
        return false;
    }

    bool read_key(std::string& key) {
        if (peek() == '"' || peek() == '\'') {
            return read_string(key);
        }
        const size_t start = pos_;
        while (!at_end()) {
            const char c = peek();
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
                ++pos_;
            } else {
                break;
            }
        }
        key = s_.substr(start, pos_ - start);
        return !key.empty();
    }

    static void append_utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool read_string(std::string& out) {
        out.clear();
        const char quote = peek();
        ++pos_;
        if (peek() == quote && peek(1) == quote) {
            return false;  // multi-line strings are not supported
        }
        while (!at_end()) {
            const char c = peek();
            if (c == '\n' || c == '\r') {
                return false;
            }
            ++pos_;
            if (c == quote) {
                return true;
            }
            if (c == '\\' && quote == '"') {
                const char e = peek();
                ++pos_;
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case 'u':
                    case 'U': {
                        const size_t n = e == 'u' ? 4 : 8;
                        if (pos_ + n > s_.size()) {
                            return false;
                        }
                        char* end = nullptr;
                        const std::string hex = s_.substr(pos_, n);
                        const unsigned long cp = std::strtoul(hex.c_str(), &end, 16);
                        if (end != hex.c_str() + n || cp > 0x10FFFF) {
                            return false;
                        }
                        append_utf8(out, static_cast<unsigned>(cp));
                        pos_ += n;
                        break;
                    }
                    default: return false;
                }
            } else {
                out += c;
            }
        }
        return false;
    }

    bool read_value(Value& out, std::string* error) {
        const char c = peek();
        if (c == '"' || c == '\'') {
            out.type = Value::Type::String;
            if (!read_string(out.string)) {
                return fail(error, "bad string");
            }
            return true;
        }
        if (c == '[') {
            ++pos_;
            out.type = Value::Type::Array;
            skip_all();
            while (!eat(']')) {
                Value item;
                if (!read_value(item, error)) {
                    return false;
                }
                out.array.push_back(std::move(item));
                skip_all();
                if (eat(',')) {
                    skip_all();
                } else {
                    skip_all();
                    if (!eat(']')) {
                        return fail(error, "expected , or ] in an array");
                    }
                    break;
                }
            }
            return true;
        }
        if (c == '{') {
            ++pos_;
            out.type = Value::Type::Object;
            skip_spaces();
            if (eat('}')) {
                return true;
            }
            while (true) {
                skip_spaces();
                std::string key;
                if (!read_key(key)) {
                    return fail(error, "expected a key in an inline table");
                }
                skip_spaces();
                if (!eat('=')) {
                    return fail(error, "expected = in an inline table");
                }
                skip_spaces();
                Value item;
                if (!read_value(item, error)) {
                    return false;
                }
                if (member(out, key)) {
                    return fail(error, "key \"" + key + "\" defined twice");
                }
                out.object.emplace_back(key, std::move(item));
                skip_spaces();
                if (eat('}')) {
                    return true;
                }
                if (!eat(',')) {
                    return fail(error, "expected , or } in an inline table");
                }
            }
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type = Value::Type::Bool;
            out.boolean = true;
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type = Value::Type::Bool;
            out.boolean = false;
            return true;
        }
        // Number: digits, sign, point, exponent, underscores between digits.
        std::string digits;
        while (!at_end()) {
            const char d = peek();
            if ((d >= '0' && d <= '9') || d == '+' || d == '-' || d == '.' || d == 'e' || d == 'E') {
                digits += d;
                ++pos_;
            } else if (d == '_') {
                ++pos_;
            } else {
                break;
            }
        }
        if (digits.empty()) {
            return fail(error, "expected a value");
        }
        char* end = nullptr;
        out.number = std::strtod(digits.c_str(), &end);
        if (end != digits.c_str() + digits.size()) {
            return fail(error, "bad number \"" + digits + "\"");
        }
        out.type = Value::Type::Number;
        return true;
    }

    const std::string& s_;
    size_t pos_ = 0;
    int line_ = 1;
};

}  // namespace

bool parse(const std::string& text, json::Value& out, std::string* error) {
    Parser parser(text);
    return parser.run(out, error);
}

}  // namespace bench::toml

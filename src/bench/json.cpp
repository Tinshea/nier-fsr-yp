#include "bench/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace bench::json {
namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : t_(text) {}

    bool document(Value& out) {
        if (!value(out, 0)) {
            return false;
        }
        spaces();
        return i_ == t_.size() || fail("unexpected text after the value");
    }

    std::string error;

private:
    bool fail(const char* what) {
        if (error.empty()) {
            error = std::string(what) + " at byte " + std::to_string(i_);
        }
        return false;
    }

    void spaces() {
        while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\t' || t_[i_] == '\r' || t_[i_] == '\n')) {
            ++i_;
        }
    }

    bool literal(const char* word) {
        const std::string w(word);
        if (t_.compare(i_, w.size(), w) != 0) {
            return fail("invalid literal");
        }
        i_ += w.size();
        return true;
    }

    static void append_utf8(std::string& out, unsigned code) {
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }

    bool hex4(unsigned& code) {
        if (i_ + 4 > t_.size()) {
            return fail("short \\u escape");
        }
        code = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = t_[i_++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') code |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') code |= static_cast<unsigned>(c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }

    bool string(std::string& out) {
        ++i_;  // opening quote
        while (i_ < t_.size()) {
            const char c = t_[i_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return fail("control character in string");
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= t_.size()) {
                break;
            }
            const char e = t_[i_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned code = 0;
                    if (!hex4(code)) {
                        return false;
                    }
                    if (code >= 0xD800 && code < 0xDC00 && i_ + 6 <= t_.size() && t_[i_] == '\\' && t_[i_ + 1] == 'u') {
                        i_ += 2;
                        unsigned low = 0;
                        if (!hex4(low)) {
                            return false;
                        }
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    }
                    append_utf8(out, code);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }

    bool number(double& out) {
        const size_t start = i_;
        if (i_ < t_.size() && t_[i_] == '-') ++i_;
        while (i_ < t_.size() && ((t_[i_] >= '0' && t_[i_] <= '9') || t_[i_] == '.' || t_[i_] == 'e' ||
                                  t_[i_] == 'E' || t_[i_] == '+' || t_[i_] == '-')) {
            ++i_;
        }
        const std::string text = t_.substr(start, i_ - start);
        char* end = nullptr;
        out = std::strtod(text.c_str(), &end);
        return (!text.empty() && end == text.c_str() + text.size()) || fail("invalid number");
    }

    bool value(Value& out, int depth) {
        if (depth > 64) {
            return fail("nesting too deep");
        }
        spaces();
        if (i_ >= t_.size()) {
            return fail("unexpected end");
        }
        const char c = t_[i_];
        if (c == '{') {
            out.type = Value::Type::Object;
            ++i_;
            spaces();
            if (i_ < t_.size() && t_[i_] == '}') {
                ++i_;
                return true;
            }
            while (true) {
                spaces();
                if (i_ >= t_.size() || t_[i_] != '"') {
                    return fail("expected a key");
                }
                std::string key;
                if (!string(key)) {
                    return false;
                }
                spaces();
                if (i_ >= t_.size() || t_[i_++] != ':') {
                    return fail("expected ':'");
                }
                Value member;
                if (!value(member, depth + 1)) {
                    return false;
                }
                out.object.emplace_back(std::move(key), std::move(member));
                spaces();
                if (i_ < t_.size() && t_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < t_.size() && t_[i_] == '}') {
                    ++i_;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            out.type = Value::Type::Array;
            ++i_;
            spaces();
            if (i_ < t_.size() && t_[i_] == ']') {
                ++i_;
                return true;
            }
            while (true) {
                Value item;
                if (!value(item, depth + 1)) {
                    return false;
                }
                out.array.push_back(std::move(item));
                spaces();
                if (i_ < t_.size() && t_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < t_.size() && t_[i_] == ']') {
                    ++i_;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            out.type = Value::Type::String;
            return string(out.string);
        }
        if (c == 't') {
            out.type = Value::Type::Bool;
            out.boolean = true;
            return literal("true");
        }
        if (c == 'f') {
            out.type = Value::Type::Bool;
            return literal("false");
        }
        if (c == 'n') {
            out.type = Value::Type::Null;
            return literal("null");
        }
        out.type = Value::Type::Number;
        return number(out.number);
    }

    const std::string& t_;
    size_t i_ = 0;
};

}  // namespace

const Value* Value::find(const std::string& key) const {
    for (const auto& [name, member] : object) {
        if (name == key) {
            return &member;
        }
    }
    return nullptr;
}

bool parse(const std::string& text, Value& out, std::string* error) {
    out = Value{};
    Parser parser(text);
    const bool ok = parser.document(out);
    if (!ok && error) {
        *error = parser.error;
    }
    return ok;
}

std::string escape(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(c));
                    out += buffer;
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

void Writer::prefix(const char* key) {
    if (!stack_.empty()) {
        Level& level = stack_.back();
        if (!level.first) {
            out_ += ',';
        }
        level.first = false;
        if (level.compact) {
            if (out_.back() == ',') {
                out_ += ' ';
            }
        } else {
            out_ += '\n';
            out_.append(stack_.size() * 2, ' ');
        }
    }
    if (key) {
        out_ += escape(key) + ": ";
    }
}

Writer& Writer::begin_object(const char* key) {
    prefix(key);
    out_ += '{';
    stack_.push_back({true, !stack_.empty() && stack_.back().compact});
    return *this;
}

Writer& Writer::end_object() {
    const Level level = stack_.back();
    stack_.pop_back();
    if (!level.first && !level.compact) {
        out_ += '\n';
        out_.append(stack_.size() * 2, ' ');
    }
    out_ += '}';
    if (stack_.empty()) {
        out_ += '\n';
    }
    return *this;
}

Writer& Writer::begin_array(const char* key, bool compact) {
    prefix(key);
    out_ += '[';
    stack_.push_back({true, compact || (!stack_.empty() && stack_.back().compact)});
    return *this;
}

Writer& Writer::end_array() {
    const Level level = stack_.back();
    stack_.pop_back();
    if (!level.first && !level.compact) {
        out_ += '\n';
        out_.append(stack_.size() * 2, ' ');
    }
    out_ += ']';
    return *this;
}

Writer& Writer::string(const char* key, const std::string& value) {
    prefix(key);
    out_ += escape(value);
    return *this;
}

Writer& Writer::number(const char* key, double value, int decimals) {
    prefix(key);
    if (!std::isfinite(value)) {
        out_ += "null";
        return *this;
    }
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    // Trim trailing zeros ("12.500" -> "12.5", "3.000" -> "3").
    std::string text = buffer;
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') text.pop_back();
        if (text.back() == '.') text.pop_back();
    }
    if (text == "-0") {
        text = "0";
    }
    out_ += text;
    return *this;
}

Writer& Writer::integer(const char* key, long long value) {
    prefix(key);
    out_ += std::to_string(value);
    return *this;
}

Writer& Writer::boolean(const char* key, bool value) {
    prefix(key);
    out_ += value ? "true" : "false";
    return *this;
}

Writer& Writer::null(const char* key) {
    prefix(key);
    out_ += "null";
    return *this;
}

Writer& Writer::raw(const char* key, const std::string& json) {
    prefix(key);
    out_ += json;
    return *this;
}

}  // namespace bench::json

// Minimal JSON for the benchmark: a writer for results and a parser for command files and settings.
// UTF-8 in, UTF-8 out. No exceptions.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace bench::json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    // Member of an object, or nullptr.
    const Value* find(const std::string& key) const;
};

// False on any syntax error (then `error` says where). Trailing spaces are allowed, nothing else.
bool parse(const std::string& text, Value& out, std::string* error = nullptr);

std::string escape(const std::string& text);  // with the surrounding quotes

// Streaming writer: commas and nesting are handled; indentation for readability.
class Writer {
public:
    Writer& begin_object(const char* key = nullptr);
    Writer& end_object();
    Writer& begin_array(const char* key = nullptr, bool compact = false);
    Writer& end_array();
    Writer& string(const char* key, const std::string& value);
    Writer& number(const char* key, double value, int decimals = 3);  // NaN and infinities become null
    Writer& integer(const char* key, long long value);
    Writer& boolean(const char* key, bool value);
    Writer& null(const char* key);
    Writer& raw(const char* key, const std::string& json);  // already valid JSON
    const std::string& text() const { return out_; }

private:
    void prefix(const char* key);
    struct Level {
        bool first = true;
        bool compact = false;
    };
    std::vector<Level> stack_;
    std::string out_;
};

}  // namespace bench::json

// The subset of TOML used by benchmark scene and preset files, parsed into json::Value (an object at the top).
//
// Supported: comments, `key = value` with bare or quoted keys, [table], [[array of tables]], basic strings with
// escapes, literal 'strings', integers and floats, true/false, arrays (across lines, trailing comma) and inline
// tables. Not supported (refused with an error): dotted keys, dates, multi-line strings, redefining a key.
#pragma once

#include <string>

#include "bench/json.h"

namespace bench::toml {

// False on any error; `error` then says which line and why.
bool parse(const std::string& text, json::Value& out, std::string* error = nullptr);

}  // namespace bench::toml

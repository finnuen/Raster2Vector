// A deliberately small JSON reader for the flat objects the UI sends, plus the
// writer helpers for everything the app sends back. Not a general parser: it
// reads one object of scalars, which is all the bridge protocol ever carries.
#pragma once

#include <string>
#include <map>

namespace r2v {

struct JsonVal {
    enum Type { Str, Num, Bool, Null } type = Null;
    std::string s;
    double      n = 0;
    bool        b = false;

    std::string as_string() const;
    bool        as_bool() const;
    double      as_num() const;
};

bool json_parse_object(const std::string & src, std::map<std::string, JsonVal> & out);

std::string json_escape(const std::string & s);
std::string json_str(const std::string & s);              // quoted + escaped

} // namespace r2v

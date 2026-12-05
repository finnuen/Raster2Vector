#include "json.h"

#include <cstdlib>
#include <cstdio>

namespace r2v {

std::string JsonVal::as_string() const { return s; }
bool        JsonVal::as_bool()   const { return type == Bool ? b : n != 0; }
double      JsonVal::as_num()    const { return type == Num ? n : (type == Bool ? (b ? 1 : 0) : 0); }

namespace {

struct P {
    const char * p;
    const char * end;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool eat(char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }

    static void put_utf8(std::string & out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool str(std::string & out) {
        ws();
        if (p >= end || *p != '"') return false;
        ++p;
        while (p < end && *p != '"') {
            if (*p == '\\') {
                ++p;
                if (p >= end) return false;
                switch (*p) {
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case '/': out += '/'; break;
                    case '\\': out += '\\'; break;
                    case '"': out += '"'; break;
                    case 'u': {
                        if (p + 4 >= end) return false;
                        unsigned cp = (unsigned)strtoul(std::string(p + 1, 4).c_str(), nullptr, 16);
                        p += 4;
                        put_utf8(out, cp);
                        break;
                    }
                    default: return false;
                }
                ++p;
            } else {
                out += *p++;
            }
        }
        if (p >= end) return false;
        ++p;
        return true;
    }

    bool value(JsonVal & v) {
        ws();
        if (p >= end) return false;
        if (*p == '"') { v.type = JsonVal::Str; return str(v.s); }
        if (*p == 't') {
            if (end - p < 4) return false;
            v.type = JsonVal::Bool; v.b = true; p += 4; return true;
        }
        if (*p == 'f') {
            if (end - p < 5) return false;
            v.type = JsonVal::Bool; v.b = false; p += 5; return true;
        }
        if (*p == 'n') {
            if (end - p < 4) return false;
            v.type = JsonVal::Null; p += 4; return true;
        }
        char * e = nullptr;
        v.type = JsonVal::Num;
        v.n = strtod(p, &e);
        if (e == p) return false;
        p = e;
        return true;
    }
};

} // namespace

bool json_parse_object(const std::string & src, std::map<std::string, JsonVal> & out) {
    P p{src.c_str(), src.c_str() + src.size()};
    if (!p.eat('{')) return false;
    p.ws();
    if (p.eat('}')) return true;
    for (;;) {
        std::string key;
        if (!p.str(key)) return false;
        if (!p.eat(':')) return false;
        JsonVal v;
        if (!p.value(v)) return false;
        out[key] = v;
        p.ws();
        if (p.eat(',')) continue;
        return p.eat('}');
    }
}

std::string json_escape(const std::string & s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
                else out += (char)c;
        }
    }
    return out;
}

std::string json_str(const std::string & s) { return "\"" + json_escape(s) + "\""; }

} // namespace r2v

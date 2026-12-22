// Minimal JSON reader.
#pragma once
#include "base.h"
struct Json {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null; double n = 0; std::string s; std::vector<Json> a; std::map<std::string, Json> o;
    static const Json& none() { static Json j; return j; }
    const Json& operator[](const char* k) const { auto i = o.find(k); return i == o.end() ? none() : i->second; }
    const Json& operator[](size_t i) const { return i < a.size() ? a[i] : none(); }
    const Json& operator[](int i) const { return i < 0 ? none() : (*this)[(size_t)i]; }
    explicit operator bool() const { return t != Null; }
    int i(int d = -1) const { return t == Num ? (int)n : d; }
    float f(float d = 0) const { return t == Num ? (float)n : d; }
    bool b() const { return t == Bool && n; }
    size_t size() const { return a.size(); }
};
struct JsonParser {
    const char* p; const char* e; int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    char pk() { ws(); if (p >= e) fail("JSON: truncated"); return *p; }
    void utf8(std::string& s, u32 c) { if (c < 128) s += c; else if (c < 0x800) { s += 0xC0 | c >> 6; s += 0x80 | (c & 63); } else if (c < 0x10000) { s += 0xE0 | c >> 12; s += 0x80 | (c >> 6 & 63); s += 0x80 | (c & 63); } else { s += 0xF0 | c >> 18; s += 0x80 | (c >> 12 & 63); s += 0x80 | (c >> 6 & 63); s += 0x80 | (c & 63); } }
    u32 hex4() { if (e - p < 4) fail("JSON: truncated"); u32 v = std::stoul(std::string(p, 4), nullptr, 16); p += 4; return v; }
    std::string str() {
        std::string s; p++;
        for (;;) {
            if (p >= e) fail("JSON: truncated"); char c = *p++;
            if (c == '"') return s;
            if (c != '\\') { s += c; continue; }
            if (p >= e) fail("JSON: truncated"); c = *p++;
            switch (c) { case 'n': s += '\n'; break; case 't': s += '\t'; break; case 'r': s += '\r'; break; case 'b': s += '\b'; break; case 'f': s += '\f'; break;
                case 'u': { u32 v = hex4(); if (v >= 0xD800 && v < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; v = 0x10000 + ((v - 0xD800) << 10) + (hex4() - 0xDC00); } utf8(s, v); break; }
                default: s += c; }
        }
    }
    Json val() {
        if (++depth > 200) fail("JSON: too deep");
        Json j; char c = pk();
        if (c == '{') { j.t = Json::Obj; p++; if (pk() == '}') p++; else for (;;) { if (pk() != '"') fail("JSON: key"); auto k = str(); if (pk() != ':') fail("JSON: colon"); p++; j.o[k] = val(); c = pk(); p++; if (c == '}') break; if (c != ',') fail("JSON: object"); } }
        else if (c == '[') { j.t = Json::Arr; p++; if (pk() == ']') p++; else for (;;) { j.a.push_back(val()); c = pk(); p++; if (c == ']') break; if (c != ',') fail("JSON: array"); } }
        else if (c == '"') { j.t = Json::Str; j.s = str(); }
        else if (c == 't' || c == 'f' || c == 'n') { j.t = c == 'n' ? Json::Null : Json::Bool; j.n = c == 't'; p += c == 'f' ? 5 : 4; if (p > e) fail("JSON: truncated"); }
        else { std::string s; while (p < e && strchr("+-.eE0123456789", *p)) s += *p++; if (s.empty()) fail("JSON: value"); j.t = Json::Num; j.n = std::strtod(s.c_str(), nullptr); }
        depth--; return j;
    }
};

// Just enough JSON to read GitHub's answers (the releases API, the news feeds).
#pragma once
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace jsonlite {

struct Json {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;
    const Json& operator[](const char* k) const {
        static const Json none;
        for (auto& kv : o)
            if (kv.first == k) return kv.second;
        return none;
    }
    std::string str() const { return t == STR ? s : std::string(); }
};

struct Parser {
    const char* p;
    const char* end;
    bool fail = false;
    void ws() { while (p < end && isspace((unsigned char)*p)) p++; }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if ((size_t)(end - p) < n || memcmp(p, w, n)) return fail = true, false;
        p += n;
        return true;
    }
    static void utf8(std::string& s, unsigned c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += (char)(0xC0 | c >> 6), s += (char)(0x80 | (c & 63));
        else if (c < 0x10000) s += (char)(0xE0 | c >> 12), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
        else s += (char)(0xF0 | c >> 18), s += (char)(0x80 | (c >> 12 & 63)), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
    }
    unsigned hex4() {
        unsigned v = 0;
        for (int i = 0; i < 4; i++) {
            if (p >= end) { fail = true; return 0; }
            char c = *p++;
            v = v * 16 + (isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10) & 15);
        }
        return v;
    }
    std::string string() {
        std::string s;
        p++;  // "
        while (p < end && *p != '"') {
            char c = *p++;
            if (c != '\\') { s += c; continue; }
            if (p >= end) break;
            c = *p++;
            switch (c) {
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': s += '\r'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'u': {
                unsigned u = hex4();
                if (u >= 0xD800 && u < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned lo = hex4();
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(s, u);
                break;
            }
            default: s += c;
            }
        }
        if (p >= end) fail = true;
        else p++;
        return s;
    }
    Json value(int depth = 0) {
        Json j;
        ws();
        if (p >= end || depth > 64) { fail = true; return j; }
        char c = *p;
        if (c == '{') {
            j.t = Json::OBJ;
            p++;
            ws();
            if (p < end && *p == '}') { p++; return j; }
            while (!fail) {
                ws();
                if (p >= end || *p != '"') { fail = true; break; }
                std::string k = string();
                ws();
                if (p >= end || *p != ':') { fail = true; break; }
                p++;
                j.o.emplace_back(std::move(k), value(depth + 1));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; break; }
                fail = true;
            }
        } else if (c == '[') {
            j.t = Json::ARR;
            p++;
            ws();
            if (p < end && *p == ']') { p++; return j; }
            while (!fail) {
                j.a.push_back(value(depth + 1));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; break; }
                fail = true;
            }
        } else if (c == '"') {
            j.t = Json::STR;
            j.s = string();
        } else if (c == 't') {
            j.t = Json::BOOL, j.b = true, lit("true");
        } else if (c == 'f') {
            j.t = Json::BOOL, lit("false");
        } else if (c == 'n') {
            lit("null");
        } else {
            char* e = nullptr;
            j.t = Json::NUM;
            j.n = strtod(p, &e);
            if (e == p) fail = true;
            p = e;
        }
        return j;
    }
};

}  // namespace jsonlite

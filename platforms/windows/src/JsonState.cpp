#include "JsonState.h"
#include "Globals.h"
#include <cstdlib>
#include <cstring>

// 极简 JSON 解析器：只够解析核心状态 JSON（对象/数组/字符串/数字/布尔/null）。
namespace {

struct Parser {
    const char* p;
    const char* end;

    void SkipWs() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool Eat(char c) {
        SkipWs();
        if (p < end && *p == c) { ++p; return true; }
        return false;
    }
    bool ParseLiteral(const char* lit) {
        SkipWs();
        size_t n = 0;
        while (lit[n]) ++n;
        if ((size_t)(end - p) >= n && memcmp(p, lit, n) == 0) { p += n; return true; }
        return false;
    }
    // 解析 JSON 字符串，返回 UTF-8（\uXXXX 转成 UTF-8，含代理对）。
    bool ParseString(std::string& out) {
        SkipWs();
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end && *p != '"') {
            unsigned char c = (unsigned char)*p;
            if (c == '\\') {
                ++p;
                if (p >= end) return false;
                char e = *p++;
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
                    auto hex4 = [&](unsigned& v) -> bool {
                        if (end - p < 4) return false;
                        v = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = *p++;
                            v <<= 4;
                            if (h >= '0' && h <= '9') v += (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') v += (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') v += (unsigned)(h - 'A' + 10);
                            else return false;
                        }
                        return true;
                    };
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // 高代理：尝试读低代理
                        const char* save = p;
                        if (end - p >= 2 && p[0] == '\\' && p[1] == 'u') {
                            p += 2;
                            unsigned lo = 0;
                            if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF)
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            else
                                p = save;
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
                }
            } else {
                out += (char)c;
                ++p;
            }
        }
        if (p >= end) return false;
        ++p; // closing quote
        return true;
    }
    static void AppendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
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
    bool ParseNumber(double& out) {
        SkipWs();
        if (p >= end) return false;
        char* stop = nullptr;
        out = strtod(p, &stop);
        if (stop == p) return false;
        p = stop;
        return true;
    }
    bool SkipValue() {
        SkipWs();
        if (p >= end) return false;
        if (*p == '"') { std::string s; return ParseString(s); }
        if (*p == '{') {
            ++p;
            if (Eat('}')) return true;
            for (;;) {
                std::string k;
                if (!ParseString(k) || !Eat(':') || !SkipValue()) return false;
                if (Eat('}')) return true;
                if (!Eat(',')) return false;
            }
        }
        if (*p == '[') {
            ++p;
            if (Eat(']')) return true;
            for (;;) {
                if (!SkipValue()) return false;
                if (Eat(']')) return true;
                if (!Eat(',')) return false;
            }
        }
        if (ParseLiteral("true") || ParseLiteral("false") || ParseLiteral("null"))
            return true;
        double d;
        return ParseNumber(d);
    }
    bool ParseCandidateArray(std::vector<CandidateItem>& out) {
        out.clear();
        if (!Eat('[')) return false;
        if (Eat(']')) return true;
        for (;;) {
            CandidateItem item;
            if (!Eat('{')) return false;
            if (!Eat('}')) {
                for (;;) {
                    std::string key;
                    if (!ParseString(key) || !Eat(':')) return false;
                    if (key == "text" || key == "pinyin" || key == "annotation") {
                        std::string v;
                        if (!ParseString(v)) return false;
                        if (key == "text") item.text = Utf8ToWide(v);
                        else if (key == "pinyin") item.pinyin = Utf8ToWide(v);
                        else item.annotation = Utf8ToWide(v);
                    } else if (!SkipValue()) {
                        return false;
                    }
                    if (Eat('}')) break;
                    if (!Eat(',')) return false;
                }
            }
            out.push_back(item);
            if (Eat(']')) return true;
            if (!Eat(',')) return false;
        }
    }
};

} // namespace

bool ParseEngineState(const char* utf8Json, EngineState& out) {
    if (!utf8Json) return false;
    Parser ps{utf8Json, utf8Json + strlen(utf8Json)};
    out = EngineState{};
    if (!ps.Eat('{')) return false;
    if (ps.Eat('}')) return true;
    for (;;) {
        std::string key;
        if (!ps.ParseString(key) || !ps.Eat(':')) return false;
        if (key == "chinese_mode" || key == "handled") {
            bool v;
            if (ps.ParseLiteral("true")) v = true;
            else if (ps.ParseLiteral("false")) v = false;
            else return false;
            if (key == "chinese_mode") out.chineseMode = v;
            else out.handled = v;
        } else if (key == "raw_input" || key == "preedit") {
            std::string v;
            if (!ps.ParseString(v)) return false;
            if (key == "raw_input") out.rawInput = Utf8ToWide(v);
            else out.preedit = Utf8ToWide(v);
        } else if (key == "highlighted_index" || key == "page" ||
                   key == "total_pages" || key == "total_candidates") {
            double d;
            if (!ps.ParseNumber(d)) return false;
            if (key == "highlighted_index") out.highlightedIndex = (int)d;
            else if (key == "page") out.page = (int)d;
            else if (key == "total_pages") out.totalPages = (int)d;
            else out.totalCandidates = (int)d;
        } else if (key == "committed_text") {
            if (ps.ParseLiteral("null")) {
                out.hasCommitted = false;
            } else {
                std::string v;
                if (!ps.ParseString(v)) return false;
                out.hasCommitted = true;
                out.committedText = Utf8ToWide(v);
            }
        } else if (key == "candidates") {
            if (!ps.ParseCandidateArray(out.candidates)) return false;
        } else if (key == "associations") {
            if (!ps.ParseCandidateArray(out.associations)) return false;
        } else if (!ps.SkipValue()) {
            return false;
        }
        if (ps.Eat('}')) return true;
        if (!ps.Eat(',')) return false;
    }
}

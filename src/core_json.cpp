#include "core_json.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ff {

namespace {

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

struct Parser {
    const char* p;
    const char* end;
    std::string err;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }

    bool parse_hex4(uint32_t& val) {
        if (end - p < 4) { err = "Truncated unicode escape"; return false; }
        val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p++;
            val <<= 4;
            if (c >= '0' && c <= '9') val |= (c - '0');
            else if (c >= 'a' && c <= 'f') val |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= (c - 'A' + 10);
            else { err = "Invalid hex digit in unicode escape"; return false; }
        }
        return true;
    }

    bool parse_string(std::string& out) {
        if (p >= end || *p != '"') { err = "Expected '\"'"; return false; }
        ++p;
        out.clear();
        while (p < end) {
            unsigned char c = static_cast<unsigned char>(*p++);
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= end) { err = "Truncated escape"; return false; }
                char e = *p++;
                switch (e) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (end - p >= 2 && p[0] == '\\' && p[1] == 'u') {
                                p += 2;
                                uint32_t low = 0;
                                if (!parse_hex4(low)) return false;
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    cp = 0xFFFD;
                                }
                            } else {
                                cp = 0xFFFD;
                            }
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp = 0xFFFD;
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        out.push_back(e);
                        break;
                }
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        err = "Unterminated string";
        return false;
    }

    bool parse_number(double& out) {
        const char* start = p;
        if (p < end && *p == '-') ++p;
        if (p >= end) { err = "Expected digit"; return false; }
        if (*p == '0') ++p;
        else if (*p >= '1' && *p <= '9') {
            while (p < end && *p >= '0' && *p <= '9') ++p;
        } else { err = "Invalid number"; return false; }
        if (p < end && *p == '.') {
            ++p;
            if (p >= end || *p < '0' || *p > '9') { err = "Invalid fraction"; return false; }
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (p >= end || *p < '0' || *p > '9') { err = "Invalid exponent"; return false; }
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        std::string tmp(start, static_cast<size_t>(p - start));
        char* ep = nullptr;
        out = std::strtod(tmp.c_str(), &ep);
        return ep != tmp.c_str();
    }

    bool parse_value(Json& v, int depth) {
        if (depth > 64) { err = "Max JSON depth exceeded"; return false; }
        ws();
        if (p >= end) { err = "Unexpected end of JSON"; return false; }
        char c = *p;
        if (c == 'n') {
            if (end - p >= 4 && std::memcmp(p, "null", 4) == 0) {
                p += 4; v.type = Json::Null; return true;
            }
            err = "Invalid token"; return false;
        }
        if (c == 't') {
            if (end - p >= 4 && std::memcmp(p, "true", 4) == 0) {
                p += 4; v.type = Json::Bool; v.b = true; return true;
            }
            err = "Invalid token"; return false;
        }
        if (c == 'f') {
            if (end - p >= 5 && std::memcmp(p, "false", 5) == 0) {
                p += 5; v.type = Json::Bool; v.b = false; return true;
            }
            err = "Invalid token"; return false;
        }
        if (c == '"') {
            v.type = Json::Str;
            return parse_string(v.s);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            v.type = Json::Num;
            return parse_number(v.n);
        }
        if (c == '[') {
            ++p;
            v.type = Json::Arr;
            ws();
            if (p < end && *p == ']') { ++p; return true; }
            for (;;) {
                Json item;
                if (!parse_value(item, depth + 1)) return false;
                v.arr.push_back(std::move(item));
                ws();
                if (p >= end) { err = "Unterminated array"; return false; }
                if (*p == ']') { ++p; return true; }
                if (*p != ',') { err = "Expected ',' or ']'"; return false; }
                ++p;
            }
        }
        if (c == '{') {
            ++p;
            v.type = Json::Obj;
            ws();
            if (p < end && *p == '}') { ++p; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!parse_string(key)) return false;
                ws();
                if (p >= end || *p != ':') { err = "Expected ':'"; return false; }
                ++p;
                Json val;
                if (!parse_value(val, depth + 1)) return false;
                v.obj[std::move(key)] = std::move(val);
                ws();
                if (p >= end) { err = "Unterminated object"; return false; }
                if (*p == '}') { ++p; return true; }
                if (*p != ',') { err = "Expected ',' or '}'"; return false; }
                ++p;
            }
        }
        err = "Unexpected character in JSON";
        return false;
    }
};

uint32_t next_utf8_cp(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; return c; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        i += 2; return cp;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        uint32_t cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6)
                    | (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        i += 3; return cp;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        uint32_t cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12)
                    | ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6)
                    | (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        i += 4; return cp;
    }
    ++i; return 0xFFFD;
}

char fold_cp(uint32_t cp) {
    if (cp < 128) return static_cast<char>(std::tolower(static_cast<unsigned char>(cp)));
    switch (cp) {
        case 0x00E1: case 0x00C1: case 0x00E0: case 0x00C0: case 0x00E4: case 0x00C4: case 0x00E2: case 0x00C2: return 'a';
        case 0x010D: case 0x010C: case 0x0107: case 0x0106: case 0x00E7: case 0x00C7: return 'c';
        case 0x010F: case 0x010E: return 'd';
        case 0x00E9: case 0x00C9: case 0x011B: case 0x011A: case 0x00E8: case 0x00C8: case 0x00EB: case 0x00CB: return 'e';
        case 0x00ED: case 0x00CD: case 0x00EC: case 0x00CC: case 0x00EF: case 0x00CF: return 'i';
        case 0x013E: case 0x013D: case 0x013A: case 0x0139: case 0x0142: case 0x0141: return 'l';
        case 0x0148: case 0x0147: case 0x00F1: case 0x00D1: return 'n';
        case 0x00F3: case 0x00D3: case 0x00F6: case 0x00D6: case 0x00F4: case 0x00D4: return 'o';
        case 0x0159: case 0x0158: case 0x0155: case 0x0154: return 'r';
        case 0x0161: case 0x0160: case 0x015B: case 0x015A: return 's';
        case 0x0165: case 0x0164: return 't';
        case 0x00FA: case 0x00DA: case 0x016F: case 0x016E: case 0x00FC: case 0x00DC: case 0x00F9: case 0x00D9: return 'u';
        case 0x00FD: case 0x00DD: return 'y';
        case 0x017E: case 0x017D: case 0x017A: case 0x0179: case 0x017C: case 0x017B: return 'z';
        default: return 0;
    }
}

bool iequals_ascii_at(const std::string& s, size_t pos, const char* tag) {
    size_t len = std::strlen(tag);
    if (pos + len > s.size()) return false;
    for (size_t i = 0; i < len; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[pos + i])) != std::tolower(static_cast<unsigned char>(tag[i])))
            return false;
    }
    return true;
}

} // namespace

bool json_parse(const std::string& input, Json& out, std::string* err) {
    Parser parser{input.data(), input.data() + input.size(), {}};
    // Skip UTF-8 BOM if present
    if (input.size() >= 3 && static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB && static_cast<unsigned char>(input[2]) == 0xBF) {
        parser.p += 3;
    }
    bool ok = parser.parse_value(out, 0);
    if (ok) {
        parser.ws();
        if (parser.p != parser.end) {
            ok = false;
            parser.err = "Trailing garbage after JSON value";
        }
    }
    if (!ok && err) *err = parser.err;
    return ok;
}

std::string json_quote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string json_dump(const Json& v) {
    switch (v.type) {
        case Json::Null: return "null";
        case Json::Bool: return v.b ? "true" : "false";
        case Json::Num: {
            char buf[64];
            if (std::floor(v.n) == v.n && std::fabs(v.n) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v.n));
            } else {
                std::snprintf(buf, sizeof(buf), "%.6g", v.n);
            }
            return buf;
        }
        case Json::Str: return json_quote(v.s);
        case Json::Arr: {
            std::string out = "[";
            for (size_t i = 0; i < v.arr.size(); ++i) {
                if (i) out.push_back(',');
                out += json_dump(v.arr[i]);
            }
            out.push_back(']');
            return out;
        }
        case Json::Obj: {
            std::string out = "{";
            bool first = true;
            for (const auto& kv : v.obj) {
                if (!first) out.push_back(',');
                first = false;
                out += json_quote(kv.first);
                out.push_back(':');
                out += json_dump(kv.second);
            }
            out.push_back('}');
            return out;
        }
    }
    return "null";
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && static_cast<unsigned char>(s[a]) <= ' ') ++a;
    while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') --b;
    return s.substr(a, b - a);
}

std::string strip_thinking_and_fences(const std::string& text) {
    // Strip <think>...</think> and <thought>...</thought> blocks (case-insensitive)
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (iequals_ascii_at(text, i, "<think>")) {
            i += 7;
            size_t close = std::string::npos;
            for (size_t j = i; j < text.size(); ++j) {
                if (iequals_ascii_at(text, j, "</think>")) { close = j; break; }
            }
            if (close == std::string::npos) break; // unclosed thinking block
            i = close + 8;
            continue;
        }
        if (iequals_ascii_at(text, i, "<thought>")) {
            i += 9;
            size_t close = std::string::npos;
            for (size_t j = i; j < text.size(); ++j) {
                if (iequals_ascii_at(text, j, "</thought>")) { close = j; break; }
            }
            if (close == std::string::npos) break;
            i = close + 10;
            continue;
        }
        out.push_back(text[i++]);
    }
    out = trim(out);
    // Strip outer markdown ```json ... ``` fences if present
    if (out.size() >= 6 && out.compare(0, 3, "```") == 0) {
        size_t nl = out.find('\n');
        size_t last = out.rfind("```");
        if (nl != std::string::npos && last != std::string::npos && last > nl) {
            out = trim(out.substr(nl + 1, last - nl - 1));
        }
    }
    return out;
}

bool extract_json_object(const std::string& text, std::string& obj_out) {
    // Search for balanced {...}, preferring the last valid JSON object in case prose contains braces
    std::vector<std::string> candidates;
    for (size_t start = 0; start < text.size(); ++start) {
        if (text[start] != '{') continue;
        int depth = 0;
        bool in_str = false, esc = false;
        for (size_t i = start; i < text.size(); ++i) {
            char c = text[i];
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') ++depth;
                else if (c == '}') {
                    --depth;
                    if (depth == 0) {
                        std::string cand = text.substr(start, i - start + 1);
                        Json parsed;
                        if (json_parse(cand, parsed) && parsed.is_obj()) {
                            candidates.push_back(std::move(cand));
                        }
                        start = i; // skip past this balanced object
                        break;
                    }
                }
            }
        }
    }
    if (candidates.empty()) return false;
    obj_out = candidates.back();
    return true;
}

bool extract_chat_content(const std::string& response_body, std::string& content_out, std::string* err_out) {
    Json root;
    std::string perr;
    if (!json_parse(response_body, root, &perr)) {
        if (err_out) *err_out = "Neplatná JSON odpověď serveru: " + perr;
        return false;
    }
    if (root.has("error")) {
        if (err_out) *err_out = extract_api_error(response_body);
        return false;
    }
    const Json& choices = root.get("choices");
    if (!choices.is_arr() || choices.arr.empty()) {
        if (err_out) *err_out = "Odpověď serveru neobsahuje pole 'choices'.";
        return false;
    }
    const Json& msg = choices.arr[0].get("message");
    const Json& content = msg.get("content");
    std::string raw;
    if (content.is_str()) {
        raw = content.s;
    } else if (content.is_arr()) {
        for (const auto& part : content.arr) {
            if (part.is_str()) raw += part.s;
            else if (part.is_obj() && part.get("type").as_str() == "text") raw += part.get("text").as_str();
        }
    } else {
        if (err_out) *err_out = "Model vrátil prázdnou odpověď (zkuste zvýšit max_tokens nebo vypnout thinking).";
        return false;
    }
    content_out = strip_thinking_and_fences(raw);
    if (content_out.empty()) {
        if (err_out) *err_out = "Model vrátil pouze prázdný text / thinking blok.";
        return false;
    }
    return true;
}

std::vector<std::string> extract_model_ids(const std::string& response_body) {
    std::vector<std::string> ids;
    Json root;
    if (!json_parse(response_body, root)) return ids;
    const Json& data = root.get("data");
    if (data.is_arr()) {
        for (const auto& item : data.arr) {
            std::string id = item.get("id").as_str();
            if (!id.empty()) ids.push_back(id);
        }
    }
    // Ollama /api/tags fallback format
    const Json& models = root.get("models");
    if (ids.empty() && models.is_arr()) {
        for (const auto& item : models.arr) {
            std::string id = item.get("name").as_str();
            if (id.empty()) id = item.get("model").as_str();
            if (!id.empty()) ids.push_back(id);
        }
    }
    return ids;
}

std::string extract_api_error(const std::string& response_body) {
    Json root;
    if (json_parse(response_body, root)) {
        const Json& err = root.get("error");
        if (err.is_str()) return err.s;
        if (err.is_obj()) {
            std::string msg = err.get("message").as_str();
            if (!msg.empty()) return msg;
        }
        std::string msg = root.get("message").as_str();
        if (!msg.empty()) return msg;
    }
    std::string t = trim(response_body);
    if (t.size() > 260) t.resize(260);
    return t;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static const char* kTab = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16)
                   | (i + 1 < len ? (static_cast<uint32_t>(data[i + 1]) << 8) : 0)
                   | (i + 2 < len ? static_cast<uint32_t>(data[i + 2]) : 0);
        out.push_back(kTab[(v >> 18) & 63]);
        out.push_back(kTab[(v >> 12) & 63]);
        out.push_back(i + 1 < len ? kTab[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < len ? kTab[v & 63] : '=');
    }
    return out;
}

std::string fold_to_ascii_lower(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = next_utf8_cp(utf8, i);
        char f = fold_cp(cp);
        if (f) out.push_back(f);
        else out.push_back(' ');
    }
    return trim(out);
}

std::string sanitize_folder_name(const std::string& utf8, const std::string& fallback) {
    std::string low = fold_to_ascii_lower(utf8);
    std::string out;
    bool prev_us = false;
    for (char c : low) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
            out.push_back(c);
            prev_us = false;
        } else if (!prev_us && !out.empty()) {
            out.push_back('_');
            prev_us = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) return fallback;
    if (out.size() > 40) out.resize(40);
    return out;
}

std::string csv_escape(const std::string& s) {
    bool need = false;
    for (char c : s) {
        if (c == ';' || c == ',' || c == '"' || c == '\n' || c == '\r') { need = true; break; }
    }
    if (!need) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else if (c == '\r' || c == '\n') out.push_back(' ');
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;"; break;
            case '<':  out += "&lt;"; break;
            case '>':  out += "&gt;"; break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::wstring utf8_to_wide(const std::string& utf8) {
    std::wstring w;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = next_utf8_cp(utf8, i);
        if (cp <= 0xFFFF) {
            w.push_back(static_cast<wchar_t>(cp));
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            w.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            w.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    std::string out;
    out.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(static_cast<std::make_unsigned<wchar_t>::type>(w[i]));
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size()) {
            uint32_t low = static_cast<uint32_t>(static_cast<std::make_unsigned<wchar_t>::type>(w[i + 1]));
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                ++i;
            }
        }
        append_utf8(out, cp);
    }
    return out;
}

} // namespace ff

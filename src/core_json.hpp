#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ff {

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;

    bool is_null() const { return type == Null; }
    bool is_bool() const { return type == Bool; }
    bool is_num()  const { return type == Num; }
    bool is_str()  const { return type == Str; }
    bool is_arr()  const { return type == Arr; }
    bool is_obj()  const { return type == Obj; }

    bool has(const std::string& k) const {
        return type == Obj && obj.find(k) != obj.end();
    }
    const Json& get(const std::string& k) const {
        static const Json nullv;
        if (type != Obj) return nullv;
        auto it = obj.find(k);
        return it == obj.end() ? nullv : it->second;
    }
    std::string as_str(const std::string& def = "") const {
        return type == Str ? s : def;
    }
    double as_num(double def = 0.0) const {
        return type == Num ? n : def;
    }
    bool as_bool(bool def = false) const {
        if (type == Bool) return b;
        if (type == Str) {
            if (s == "true" || s == "1" || s == "yes" || s == "ano") return true;
            if (s == "false" || s == "0" || s == "no" || s == "ne") return false;
        }
        return def;
    }
};

// Parse JSON text; returns true on success.
bool json_parse(const std::string& input, Json& out, std::string* err = nullptr);

// Escape a UTF-8 string into a JSON double-quoted string literal.
std::string json_quote(const std::string& s);

// Serialize Json value back to compact UTF-8 JSON.
std::string json_dump(const Json& v);

// Strip <think>...</think> (and unclosed <think>...) and markdown code fences.
std::string strip_thinking_and_fences(const std::string& text);

// Extract first balanced JSON object {...} from text (handles quotes/escapes).
bool extract_json_object(const std::string& text, std::string& obj_out);

// Extract the assistant's text reply from an OpenAI-compatible /v1/chat/completions JSON body.
// Ignores reasoning_content / reasoning fields and strips <think>...</think> blocks.
bool extract_chat_content(const std::string& response_body, std::string& content_out, std::string* err_out = nullptr);

// Extract model IDs from GET /v1/models JSON response.
std::vector<std::string> extract_model_ids(const std::string& response_body);

// Extract a short readable error message from an API error JSON body.
std::string extract_api_error(const std::string& response_body);

// Base64 encode raw bytes.
std::string base64_encode(const uint8_t* data, size_t len);

// Lowercase & fold Czech/European diacritics to plain ASCII for robust matching.
std::string fold_to_ascii_lower(const std::string& utf8);

// Clean text for safe Windows folder names (keeps ASCII/letters/digits/underscore/hyphen).
std::string sanitize_folder_name(const std::string& utf8, const std::string& fallback = "ostatni");

// Trim ASCII whitespace from both ends.
std::string trim(const std::string& s);

// Replace unsafe chars for CSV cells.
std::string csv_escape(const std::string& s);

// Escape text for HTML output.
std::string html_escape(const std::string& s);

// Convert UTF-8 string to UTF-16 wstring (portable, handles surrogate pairs).
std::wstring utf8_to_wide(const std::string& utf8);

// Convert UTF-16 wstring to UTF-8 string (portable, handles surrogate pairs).
std::string wide_to_utf8(const std::wstring& w);

} // namespace ff

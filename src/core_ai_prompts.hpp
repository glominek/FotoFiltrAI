#pragma once
#include <string>
#include <vector>

namespace ff {

struct AiRequestOptions {
    std::string model;
    int max_tokens = 320;
    bool disable_thinking = true;
    bool is_ollama = false;
    bool use_json_mode = false;
};

struct ClassifyResult {
    bool ok = false;
    bool has_text = false;
    std::string category = "ostatni";
    int quality = 5;       // 1..10
    bool is_blurry = false;
    int confidence = 50;   // 0..100
    std::string reason;
    std::string raw;
};

struct FilterResult {
    bool ok = false;
    bool match = false;
    int confidence = 50;
    std::string reason;
    std::string raw;
};

struct BlurVerifyResult {
    bool ok = false;
    bool is_blurry = false;
    std::string kind = "ostra"; // ostra | pohybove_rozmazani | neostre | bokeh_zamerne
    int confidence = 50;
    std::string reason;
    std::string raw;
};

struct ExposureVerifyResult {
    bool ok = false;
    bool is_bad = false;
    std::string kind = "ok"; // ok | preexponovane | podexponovane | zamerne_svetle | zamerne_tmave
    int confidence = 50;
    std::string reason;
    std::string raw;
};

struct PairVerifyResult {
    bool ok = false;
    bool same_scene = false;
    bool near_duplicate = false;
    int better_index = 0; // 1 = first, 2 = second, 0 = tie
    int confidence = 50;
    std::string reason;
    std::string raw;
};

struct BestPickResult {
    bool ok = false;
    int best_index = 0; // 0-based index into images vector
    int confidence = 50;
    std::string reason;
    std::string raw;
};

// Default category list (ASCII folder names)
std::vector<std::string> default_categories();

// Parse comma-separated categories from GUI text box.
std::vector<std::string> parse_categories(const std::string& csv);

// Detect likely vision-capable models by name heuristic.
bool looks_like_vision_model(const std::string& model_id);

// Build OpenAI-compatible /v1/chat/completions JSON body with one or more JPEG images.
std::string build_vision_chat_body(
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::vector<std::string>& jpeg_base64_list,
    const AiRequestOptions& opt);

// Prompt builders (strict JSON output in pure English for maximum local VLM accuracy).
std::string make_classify_prompt(const std::vector<std::string>& categories);
std::string make_custom_filter_prompt(const std::string& user_condition);
std::string make_blur_verify_prompt(double local_score, bool motion_hint, bool dual_crop = false, bool slow_shutter_hint = false);
std::string make_exposure_verify_prompt(const std::string& local_hint, double mean_luma, double over_pct, double under_pct);
std::string make_pair_verify_prompt();
std::string make_best_pick_prompt(size_t count);

// Robust JSON + fallback parsers (handle Czech diacritics, synonyms, thinking models).
ClassifyResult parse_classify_reply(const std::string& content, const std::vector<std::string>& categories);
FilterResult parse_filter_reply(const std::string& content);
BlurVerifyResult parse_blur_reply(const std::string& content);
ExposureVerifyResult parse_exposure_reply(const std::string& content);
PairVerifyResult parse_pair_reply(const std::string& content);
BestPickResult parse_best_pick_reply(const std::string& content, size_t count);

} // namespace ff

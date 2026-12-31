#include "core_ai_prompts.hpp"
#include "core_json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace ff {

namespace {

int clamp_pct(double v, int def = 50) {
    if (std::isnan(v)) return def;
    if (v > 0.0 && v <= 1.0) return static_cast<int>(std::round(v * 100.0));
    return std::clamp(static_cast<int>(std::round(v)), 0, 100);
}

std::string map_category(const std::string& raw, const std::vector<std::string>& categories) {
    std::string f = sanitize_folder_name(raw, "");
    if (f.empty()) return "ostatni";
    for (const auto& c : categories) {
        if (f == c) return c;
    }
    // Check substring / synonym mapping for common Czech & English outputs
    struct Syn { const char* needle; const char* target; };
    static const Syn kSyns[] = {
        {"lide", "lide"}, {"clovek", "lide"}, {"osoba", "lide"}, {"osoby", "lide"}, {"portret", "lide"},
        {"people", "lide"}, {"person", "lide"}, {"human", "lide"}, {"portrait", "lide"}, {"selfie", "lide"},
        {"rodina", "lide"}, {"deti", "lide"}, {"dite", "lide"}, {"family", "lide"}, {"group", "lide"},
        {"zvir", "zvirata"}, {"pes", "zvirata"}, {"kock", "zvirata"}, {"ptak", "zvirata"}, {"kun", "zvirata"},
        {"animal", "zvirata"}, {"dog", "zvirata"}, {"cat", "zvirata"}, {"pet", "zvirata"}, {"wildlife", "zvirata"},
        {"prirod", "priroda"}, {"krajin", "priroda"}, {"les", "priroda"}, {"hor", "priroda"}, {"kvit", "priroda"},
        {"nature", "priroda"}, {"landscape", "priroda"}, {"forest", "priroda"}, {"mountain", "priroda"},
        {"flower", "priroda"}, {"plant", "priroda"}, {"sea", "priroda"}, {"beach", "priroda"}, {"sky", "priroda"},
        {"mest", "mesto"}, {"budov", "mesto"}, {"ulic", "mesto"}, {"archit", "mesto"}, {"hrad", "mesto"},
        {"city", "mesto"}, {"street", "mesto"}, {"building", "mesto"}, {"urban", "mesto"}, {"town", "mesto"},
        {"jidl", "jidlo"}, {"napoj", "jidlo"}, {"kav", "jidlo"}, {"dezert", "jidlo"}, {"pivo", "jidlo"},
        {"food", "jidlo"}, {"drink", "jidlo"}, {"meal", "jidlo"}, {"coffee", "jidlo"}, {"restaurant", "jidlo"},
        {"vozid", "vozidla"}, {"aut", "vozidla"}, {"motork", "vozidla"}, {"letadl", "vozidla"}, {"vlak", "vozidla"},
        {"car", "vozidla"}, {"vehicle", "vozidla"}, {"bike", "vozidla"}, {"train", "vozidla"}, {"plane", "vozidla"},
        {"dokum", "dokumenty"}, {"uctenk", "dokumenty"}, {"faktur", "dokumenty"}, {"text", "dokumenty"}, {"scan", "dokumenty"},
        {"document", "dokumenty"}, {"receipt", "dokumenty"}, {"invoice", "dokumenty"}, {"paper", "dokumenty"}, {"book", "dokumenty"},
        {"screen", "screenshoty"}, {"snimek_obraz", "screenshoty"}, {"ui", "screenshoty"}, {"obrazovk", "screenshoty"},
        {"ostat", "ostatni"}, {"other", "ostatni"}, {"misc", "ostatni"}
    };
    for (const auto& s : kSyns) {
        if (f.find(s.needle) != std::string::npos) {
            for (const auto& c : categories) {
                if (c == s.target) return c;
            }
        }
    }
    for (const auto& c : categories) {
        if (f.find(c) != std::string::npos || c.find(f) != std::string::npos) return c;
    }
    return "ostatni";
}

} // namespace

std::vector<std::string> default_categories() {
    return {"lide", "zvirata", "priroda", "mesto", "jidlo", "vozidla", "dokumenty", "screenshoty", "ostatni"};
}

std::vector<std::string> parse_categories(const std::string& csv) {
    std::vector<std::string> out;
    std::stringstream ss(csv);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        std::string clean = sanitize_folder_name(tok, "");
        if (!clean.empty() && std::find(out.begin(), out.end(), clean) == out.end()) {
            out.push_back(clean);
        }
    }
    if (out.empty()) return default_categories();
    if (std::find(out.begin(), out.end(), "ostatni") == out.end()) out.push_back("ostatni");
    return out;
}

bool looks_like_vision_model(const std::string& model_id) {
    std::string low = fold_to_ascii_lower(model_id);
    static const char* kKeys[] = {
        "vl", "vision", "llava", "minicpm", "internvl", "pixtral", "moondream",
        "gemma-3", "gemma3", "gemma-4", "gemma4", "qwen2.5-vl", "qwen2-vl", "qwen3-vl",
        "qwen3.5", "phi-4-multimodal", "phi-3.5-vision", "smolvlm", "mistral-small-3",
        "omni", "multimodal", "mmproj", "granite-vision", "bakllava", "cogvlm", "janus"
    };
    for (const char* k : kKeys) {
        if (low.find(k) != std::string::npos) return true;
    }
    return false;
}

std::string build_vision_chat_body(
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::vector<std::string>& jpeg_base64_list,
    const AiRequestOptions& opt)
{
    std::string body;
    body.reserve(1024 + jpeg_base64_list.size() * 140000);
    body += "{";
    if (!opt.model.empty()) {
        body += "\"model\":" + json_quote(opt.model) + ",";
    }
    body += "\"temperature\":0,";
    body += "\"max_tokens\":" + std::to_string(opt.max_tokens) + ",";
    if (opt.disable_thinking) {
        // Works with LM Studio / llama.cpp / Qwen3 / vLLM templates that support thinking toggle.
        body += "\"chat_template_kwargs\":{\"enable_thinking\":false},";
        if (opt.is_ollama) {
            body += "\"think\":false,";
        }
    }
    if (opt.use_json_mode) {
        body += "\"response_format\":{\"type\":\"json_object\"},";
    }
    body += "\"messages\":[";
    if (!system_prompt.empty()) {
        body += "{\"role\":\"system\",\"content\":" + json_quote(system_prompt) + "},";
    }
    body += "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":" + json_quote(user_prompt) + "}";
    for (const auto& b64 : jpeg_base64_list) {
        body += ",{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,";
        body += b64;
        body += "\"}}";
    }
    body += "]}]}";
    return body;
}

std::string make_classify_prompt(const std::vector<std::string>& categories) {
    std::string cat_list;
    for (size_t i = 0; i < categories.size(); ++i) {
        if (i) cat_list += ", ";
        cat_list += categories[i];
    }
    return "Analyze this image carefully and answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"has_text\": true/false, \"category\": \"<one of: " + cat_list + ">\", "
           "\"quality\": <integer 1-10>, \"blurry\": true/false, \"confidence\": <integer 0-100>, "
           "\"reason\": \"<short English explanation max 10 words>\"}\n"
           "Rules:\n"
           "- has_text=true ONLY if readable text (signs, documents, subtitles, UI, receipts, labels) is clearly visible.\n"
           "- blurry=true if the main subject is out of focus or motion-blurred (intentional background bokeh is NOT blurry).\n"
           "- Pick the single most accurate category describing the main subject.";
}

std::string make_custom_filter_prompt(const std::string& user_condition_cz) {
    return "Evaluate whether this image matches the following user condition (may be in Czech or English):\n"
           "CONDITION: \"" + user_condition_cz + "\"\n\n"
           "Answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"match\": true/false, \"confidence\": <integer 0-100>, \"reason\": \"<short English explanation max 12 words>\"}\n"
           "Be accurate and conservative: set match=true only if the condition is clearly satisfied.";
}

std::string make_blur_verify_prompt(double local_score, bool motion_hint, bool dual_crop, bool slow_shutter_hint) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%.1f", local_score);
    std::string images_desc = dual_crop
        ? "You are given TWO images:\n"
          "- Image 1: full photo (resized) for overall subject and composition context.\n"
          "- Image 2: 1:1 (512x512) detail crop of the main/sharpest subject region so you can judge true focus, eye/label/texture sharpness, and motion smear accurately.\n"
        : "Inspect the MAIN SUBJECT sharpness in this photo carefully.\n";
    std::string hint = motion_hint
        ? "Note: local multi-scale edge detector suspected directional motion blur (verify it is NOT sharp straight lines, blinds, or architecture)."
        : "Note: local sharpness score was " + std::string(buf) + " (verify it is NOT intentional bokeh, fog, or a minimalist soft scene).";
    if (slow_shutter_hint) {
        hint += " EXIF indicates a slow shutter speed relative to focal length without flash — watch carefully for slight camera shake or subject motion blur.";
    }
    return images_desc + hint + "\n"
           "Answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"is_blurry\": true/false, \"kind\": \"<sharp|motion_blur|out_of_focus|intentional_bokeh>\", "
           "\"confidence\": <integer 0-100>, \"reason\": \"<short English explanation max 10 words>\"}\n"
           "Rules:\n"
           "- If the main subject (person, face, eye, animal, text/label, building, flower, object) is crisp in the 1:1 crop/subject area and only background/sky is soft, is_blurry MUST be false.\n"
           "- Set is_blurry=true ONLY if the photo is genuinely spoiled by focus miss, motion blur, or camera shake.";
}

std::string make_exposure_verify_prompt(const std::string& local_hint, double mean_luma, double over_pct, double under_pct) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "Local histogram stats: mean=%.0f/255, clipped_white=%.1f%%, crushed_black=%.1f%%. Hint: %s",
                  mean_luma, over_pct, under_pct, local_hint.c_str());
    return "Evaluate whether this photo has a RUINED exposure or an intentional bright/dark scene (snow, beach, white background, night sky, concert, silhouette).\n"
           + std::string(buf) + "\n"
           "Answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"is_bad\": true/false, \"kind\": \"<ok|overexposed|underexposed|intentional_bright|intentional_dark>\", "
           "\"confidence\": <integer 0-100>, \"reason\": \"<short English explanation max 10 words>\"}\n"
           "Set is_bad=true ONLY if important subject detail is ruined by severe overexposure or underexposure.";
}

std::string make_pair_verify_prompt() {
    return "Compare Image 1 (first) and Image 2 (second).\n"
           "Answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"same_scene\": true/false, \"near_duplicate\": true/false, \"better\": <0|1|2>, "
           "\"confidence\": <integer 0-100>, \"reason\": \"<short English explanation max 12 words>\"}\n"
           "Rules:\n"
           "- near_duplicate=true if they show the same photo/burst/crop/edited version (even if the subject moved slightly).\n"
           "- better=1 if Image 1 is clearly sharper/better exposed/better expression (eyes open!), better=2 if Image 2, better=0 if equal.";
}

std::string make_best_pick_prompt(size_t count) {
    return "Compare these " + std::to_string(count) + " similar photos (numbered 1 to " + std::to_string(count) + " in order).\n"
           "Choose the single BEST photo to keep considering: 1) sharpness on the main subject/faces, 2) eyes open & natural expression, "
           "3) exposure & framing, 4) no motion blur or obstructions.\n"
           "Answer ONLY with one valid JSON object, no markdown, no extra text:\n"
           "{\"best\": <integer 1.." + std::to_string(count) + ">, \"confidence\": <integer 0-100>, \"reason\": \"<short English explanation max 14 words>\"}";
}

ClassifyResult parse_classify_reply(const std::string& content, const std::vector<std::string>& categories) {
    ClassifyResult r;
    r.raw = content;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj()) {
            r.has_text = j.get("has_text").as_bool(false);
            r.category = map_category(j.get("category").as_str("ostatni"), categories);
            r.quality = std::clamp(static_cast<int>(std::round(j.get("quality").as_num(5.0))), 1, 10);
            r.is_blurry = j.get("blurry").as_bool(false);
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
            return r;
        }
    }
    // Fallback for plain text replies (e.g. legacy "NOTEXT lide")
    std::string low = fold_to_ascii_lower(content);
    bool has_notext = (low.find("notext") != std::string::npos || low.find("bez_textu") != std::string::npos || low.find("bez textu") != std::string::npos);
    bool has_text = !has_notext && (low.find("text") != std::string::npos);
    std::string best_cat;
    for (const auto& c : categories) {
        if (low.find(c) != std::string::npos) { best_cat = c; break; }
    }
    if (!best_cat.empty()) {
        r.category = best_cat;
        r.has_text = has_text;
        r.confidence = 65;
        r.reason = "Parsed from plain text";
        r.ok = true;
    }
    return r;
}

FilterResult parse_filter_reply(const std::string& content) {
    FilterResult r;
    r.raw = content;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj() && j.has("match")) {
            r.match = j.get("match").as_bool(false);
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
            return r;
        }
    }
    std::string low = fold_to_ascii_lower(content);
    if (low == "true" || low == "yes" || low == "ano") { r.ok = true; r.match = true; r.confidence = 65; }
    else if (low == "false" || low == "no" || low == "ne") { r.ok = true; r.match = false; r.confidence = 65; }
    return r;
}

BlurVerifyResult parse_blur_reply(const std::string& content) {
    BlurVerifyResult r;
    r.raw = content;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj() && j.has("is_blurry")) {
            r.is_blurry = j.get("is_blurry").as_bool(false);
            r.kind = trim(j.get("kind").as_str(r.is_blurry ? "out_of_focus" : "sharp"));
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
        }
    }
    return r;
}

ExposureVerifyResult parse_exposure_reply(const std::string& content) {
    ExposureVerifyResult r;
    r.raw = content;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj() && j.has("is_bad")) {
            r.is_bad = j.get("is_bad").as_bool(false);
            r.kind = trim(j.get("kind").as_str(r.is_bad ? "overexposed" : "ok"));
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
        }
    }
    return r;
}

PairVerifyResult parse_pair_reply(const std::string& content) {
    PairVerifyResult r;
    r.raw = content;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj()) {
            r.same_scene = j.get("same_scene").as_bool(false);
            r.near_duplicate = j.get("near_duplicate").as_bool(r.same_scene);
            r.better_index = std::clamp(static_cast<int>(std::round(j.get("better").as_num(0.0))), 0, 2);
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
        }
    }
    return r;
}

BestPickResult parse_best_pick_reply(const std::string& content, size_t count) {
    BestPickResult r;
    r.raw = content;
    if (count == 0) return r;
    std::string obj_str;
    if (extract_json_object(content, obj_str)) {
        Json j;
        if (json_parse(obj_str, j) && j.is_obj() && j.has("best")) {
            int idx1 = static_cast<int>(std::round(j.get("best").as_num(1.0)));
            r.best_index = std::clamp(idx1 - 1, 0, static_cast<int>(count) - 1);
            r.confidence = clamp_pct(j.get("confidence").as_num(80.0), 80);
            r.reason = trim(j.get("reason").as_str(""));
            r.ok = true;
        }
    }
    return r;
}

} // namespace ff

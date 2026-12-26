#pragma once
#include "core_ai_prompts.hpp"
#include <string>
#include <vector>
#include <windows.h>

namespace ff {

struct AiEndpoint {
    std::string base_url = "http://127.0.0.1:1234";
    std::string api_key;
    std::string model;
    int timeout_sec = 180;
    bool disable_thinking = true;
    int max_tokens = 380;
    int jpeg_max_side = 768;
    int jpeg_quality = 85;
};

struct HttpResult {
    bool ok = false;
    DWORD status_code = 0;
    std::string body;
    std::string error_cz;
};

bool is_ollama_url(const std::string& base_url);

// Fetch available model IDs via GET /v1/models (with Ollama /api/tags fallback).
bool ai_list_models(const AiEndpoint& ep, std::vector<std::string>& models_out, std::string& err_cz);

// Call OpenAI-compatible POST /v1/chat/completions with one or more JPEG images.
// Returns assistant reply text (thinking blocks stripped) in content_out.
bool ai_chat_vision(
    const AiEndpoint& ep,
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::vector<std::string>& jpeg_b64_list,
    std::string& content_out,
    std::string& err_cz,
    volatile LONG* stop_flag = nullptr);

// Quick health check (lists models + checks reachability).
bool ai_test_connection(const AiEndpoint& ep, std::string& summary_cz);

} // namespace ff

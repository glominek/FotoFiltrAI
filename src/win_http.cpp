#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "win_http.hpp"
#include "core_json.hpp"
#include <algorithm>
#include <cstdio>
#include <winhttp.h>

namespace ff {

namespace {

std::string normalize_base_url(std::string url) {
    url = trim(url);
    while (!url.empty() && url.back() == '/') url.pop_back();
    if (url.size() >= 3 && url.compare(url.size() - 3, 3, "/v1") == 0) {
        url.resize(url.size() - 3);
    }
    if (url.empty()) url = "http://127.0.0.1:1234";
    if (url.find("://") == std::string::npos) url = "http://" + url;
    return url;
}

HttpResult http_request(
    const std::string& full_url,
    const wchar_t* method,
    const std::string* body_utf8,
    const std::string& api_key,
    int timeout_sec)
{
    HttpResult res;
    std::wstring wurl = utf8_to_wide(full_url);

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0};
    wchar_t path[1024] = {0};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1023;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        res.error_cz = "Neplatná URL adresa AI serveru: " + full_url;
        return res;
    }

    HINTERNET ses = WinHttpOpen(L"FotoFiltrAI/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    if (!ses) {
        res.error_cz = "Nepodařilo se inicializovat WinHTTP.";
        return res;
    }
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) {
        WinHttpCloseHandle(ses);
        res.error_cz = "Nelze se připojit na " + wide_to_utf8(host) + ":" + std::to_string(uc.nPort);
        return res;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(con, method, path[0] ? path : L"/", nullptr, nullptr, nullptr, flags);
    if (!req) {
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        res.error_cz = "Nelze vytvořit HTTP požadavek.";
        return res;
    }

    int recv_ms = std::clamp(timeout_sec, 10, 600) * 1000;
    WinHttpSetTimeouts(req, 5000, 5000, 60000, recv_ms);

    std::wstring headers = L"Accept: application/json\r\n";
    if (body_utf8) headers += L"Content-Type: application/json\r\n";
    if (!api_key.empty()) {
        headers += L"Authorization: Bearer " + utf8_to_wide(api_key) + L"\r\n";
    }

    LPVOID bptr = body_utf8 ? const_cast<char*>(body_utf8->data()) : WINHTTP_NO_REQUEST_DATA;
    DWORD blen = body_utf8 ? static_cast<DWORD>(body_utf8->size()) : 0;

    if (!WinHttpSendRequest(req, headers.c_str(), -1L, bptr, blen, blen, 0) ||
        !WinHttpReceiveResponse(req, nullptr))
    {
        DWORD err = GetLastError();
        if (err == ERROR_WINHTTP_CANNOT_CONNECT) {
            res.error_cz = "AI server neběží nebo odmítl spojení (" + full_url + "). Spusť LM Studio / Ollama / llama-server.";
        } else if (err == ERROR_WINHTTP_TIMEOUT) {
            res.error_cz = "Vypršel čas čekání na odpověď AI serveru (zkuste menší rozlišení obrázku nebo vypnout thinking).";
        } else {
            res.error_cz = "Chyba HTTP spojení (kód " + std::to_string(err) + ").";
        }
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return res;
    }

    DWORD code = 0, csz = sizeof(code);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &csz, nullptr);
    res.status_code = code;

    char buf[16384];
    DWORD got = 0;
    size_t max_body = 4 * 1024 * 1024;
    while (res.body.size() < max_body && WinHttpReadData(req, buf, sizeof(buf), &got) && got > 0) {
        res.body.append(buf, got);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    if (code >= 200 && code < 300) {
        res.ok = true;
    } else {
        res.error_cz = "AI server vrátil HTTP " + std::to_string(code) + ": " + extract_api_error(res.body);
    }
    return res;
}

} // namespace

bool is_ollama_url(const std::string& base_url) {
    return base_url.find(":11434") != std::string::npos;
}

bool ai_list_models(const AiEndpoint& ep, std::vector<std::string>& models_out, std::string& err_cz) {
    models_out.clear();
    std::string base = normalize_base_url(ep.base_url);
    HttpResult r = http_request(base + "/v1/models", L"GET", nullptr, ep.api_key, 15);
    if (r.ok) {
        models_out = extract_model_ids(r.body);
    }
    if (models_out.empty() && is_ollama_url(base)) {
        HttpResult r2 = http_request(base + "/api/tags", L"GET", nullptr, ep.api_key, 15);
        if (r2.ok) {
            models_out = extract_model_ids(r2.body);
            return !models_out.empty();
        }
    }
    if (!r.ok) {
        err_cz = r.error_cz;
        return false;
    }
    if (models_out.empty()) {
        err_cz = "Server odpověděl, ale nemá načtený žádný model.";
        return false;
    }
    return true;
}

bool ai_chat_vision(
    const AiEndpoint& ep,
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::vector<std::string>& jpeg_b64_list,
    std::string& content_out,
    std::string& err_cz,
    volatile LONG* stop_flag)
{
    std::string base = normalize_base_url(ep.base_url);
    AiRequestOptions opt;
    opt.model = ep.model;
    opt.max_tokens = ep.max_tokens;
    opt.disable_thinking = ep.disable_thinking;
    opt.is_ollama = is_ollama_url(base);
    opt.use_json_mode = false; // keep compatible across LM Studio / Ollama / llama.cpp models

    std::string body = build_vision_chat_body(system_prompt, user_prompt, jpeg_b64_list, opt);
    std::string url = base + "/v1/chat/completions";

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (stop_flag && *stop_flag) {
            err_cz = "Zastaveno uživatelem.";
            return false;
        }
        HttpResult r = http_request(url, L"POST", &body, ep.api_key, ep.timeout_sec);
        if (r.ok) {
            if (extract_chat_content(r.body, content_out, &err_cz)) {
                return true;
            }
            // Retry once if model returned empty / truncated output
            if (attempt == 0 && opt.max_tokens < 900) {
                opt.max_tokens = 900;
                body = build_vision_chat_body(system_prompt, user_prompt, jpeg_b64_list, opt);
                continue;
            }
            return false;
        }
        err_cz = r.error_cz;
        // Don't retry on connection refused or 4xx errors
        if (r.status_code >= 400 && r.status_code < 500) break;
        if (r.error_cz.find("neb") != std::string::npos) break;
    }
    return false;
}

bool ai_test_connection(const AiEndpoint& ep, std::string& summary_cz) {
    std::vector<std::string> models;
    std::string err;
    if (!ai_list_models(ep, models, err)) {
        summary_cz = "Chyba spojení: " + err;
        return false;
    }
    size_t vision_cnt = 0;
    for (const auto& m : models) {
        if (looks_like_vision_model(m)) ++vision_cnt;
    }
    std::string chosen = ep.model.empty() ? models[0] : ep.model;
    summary_cz = "OK! Připojeno k " + ep.base_url +
                 "\nNalezeno modelů: " + std::to_string(models.size()) +
                 " (pravděpodobně vision: " + std::to_string(vision_cnt) + ")" +
                 "\nVybraný model: " + chosen;
    if (!looks_like_vision_model(chosen)) {
        summary_cz += "\nPoznámka: Název modelu neobsahuje obvyklé označení pro obrázky (VL/vision/gemma-3/llava...). Ujisti se, že model podporuje vstup z obrázků (mmproj).";
    }
    return true;
}

} // namespace ff

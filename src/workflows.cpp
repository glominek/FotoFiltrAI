#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "workflows.hpp"
#include "core_ai_prompts.hpp"
#include "core_json.hpp"
#include "win_imaging.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <shellapi.h>

namespace ff {

namespace {

static const char* kSystemJson =
    "You are an accurate photo curation assistant. Always respond with valid JSON only, no markdown fences, no commentary.";

std::wstring base_name(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

std::wstring dir_name(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : p.substr(0, pos);
}

std::wstring stem_name(const std::wstring& p) {
    std::wstring b = base_name(p);
    size_t dot = b.find_last_of(L'.');
    return dot == std::wstring::npos ? b : b.substr(0, dot);
}

std::string fmt1(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

std::string fmt_eta(ULONGLONG start_ms, int done, int total) {
    if (done <= 0 || total <= done) return "";
    double elapsed = (GetTickCount64() - start_ms) / 1000.0;
    double per_item = elapsed / done;
    int rem = static_cast<int>(std::round(per_item * (total - done)));
    if (rem < 60) return " (zbývá ~" + std::to_string(rem) + " s)";
    return " (zbývá ~" + std::to_string(rem / 60) + " min " + std::to_string(rem % 60) + " s)";
}

AiEndpoint endpoint_from_cfg(const AppConfig& cfg) {
    AiEndpoint ep;
    ep.base_url = cfg.server_url;
    ep.api_key = cfg.api_key;
    ep.model = cfg.model;
    ep.disable_thinking = cfg.disable_thinking;
    ep.jpeg_max_side = cfg.jpeg_max_side;
    ep.jpeg_quality = 85;
    ep.timeout_sec = 180;
    ep.max_tokens = cfg.disable_thinking ? 320 : 1200;
    return ep;
}

std::string img_to_b64_jpeg(const Img& img, int max_side, int quality = 85) {
    auto jpg = encode_jpeg(img, quality, max_side);
    if (jpg.empty()) return "";
    return base64_encode(jpg.data(), jpg.size());
}

bool stopped(const WorkflowCallbacks& cb) {
    return cb.stop_flag && (*cb.stop_flag != 0);
}

// ---------- 1. Exact Duplicates ----------
void run_exact(std::vector<MediaFile>& files, MoveJournal& journal, const WorkflowCallbacks& cb) {
    std::sort(files.begin(), files.end(), [](const MediaFile& a, const MediaFile& b) {
        return a.size < b.size;
    });
    size_t n = files.size();
    int to_hash = 0;
    for (size_t i = 0; i < n; ++i) {
        if ((i > 0 && files[i - 1].size == files[i].size) || (i + 1 < n && files[i + 1].size == files[i].size))
            ++to_hash;
    }
    cb.log("Kandidátů se stejnou velikostí: " + std::to_string(to_hash) + " (z " + std::to_string(n) + " souborů)\n");

    int hashed = 0;
    ULONGLONG t0 = GetTickCount64();
    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        bool same_sz = (i > 0 && files[i - 1].size == files[i].size) || (i + 1 < n && files[i + 1].size == files[i].size);
        if (!same_sz) continue;
        ++hashed;
        cb.progress(hashed, std::max(1, to_hash), "Počítám SHA-256: " + std::to_string(hashed) + "/" + std::to_string(to_hash) + fmt_eta(t0, hashed, to_hash));
        files[i].hash_ok = compute_sha256(files[i].path, files[i].size, files[i].sha256);
        if (!files[i].hash_ok) {
            cb.log("Nelze přečíst: " + wide_to_utf8(files[i].path) + "\n");
            record_report_only(journal, "error", "duplikat", files[i].path, "", "Chyba čtení souboru");
        }
    }
    if (stopped(cb)) return;

    std::sort(files.begin(), files.end(), [](const MediaFile& a, const MediaFile& b) {
        if (a.hash_ok != b.hash_ok) return a.hash_ok > b.hash_ok;
        if (a.size != b.size) return a.size < b.size;
        int c = std::memcmp(a.sha256, b.sha256, 32);
        if (c != 0) return c < 0;
        if (a.write_time != b.write_time) return a.write_time < b.write_time;
        if (a.path.size() != b.path.size()) return a.path.size() < b.path.size();
        return _wcsicmp(a.path.c_str(), b.path.c_str()) < 0;
    });

    auto is_same = [](const MediaFile& a, const MediaFile& b) {
        return a.hash_ok && b.hash_ok && a.size == b.size && std::memcmp(a.sha256, b.sha256, 32) == 0;
    };

    std::vector<std::pair<size_t, size_t>> dup_pairs; // (keep, drop)
    ULONGLONG dup_bytes = 0;
    size_t keep = 0;
    for (size_t i = 1; i < n; ++i) {
        if (!is_same(files[keep], files[i])) { keep = i; continue; }
        if (i == keep + 1) cb.log("\nNECHÁM: " + wide_to_utf8(files[keep].path) + "\n");
        cb.log("   duplikát: " + wide_to_utf8(files[i].path) + "\n");
        dup_pairs.push_back({keep, i});
        dup_bytes += files[i].size;
    }

    char mb[64];
    std::snprintf(mb, sizeof(mb), "%.1f MB", dup_bytes / 1048576.0);
    cb.log("\nPřesných duplikátů: " + std::to_string(dup_pairs.size()) + " (" + mb + ")\n");
    if (dup_pairs.empty()) return;

    if (journal.dry_run) {
        for (const auto& p : dup_pairs) {
            record_report_only(journal, "dry_move", "presny_duplikat_do_kose", files[p.second].path,
                               "SHA-256 shoda", "Shodný s: " + wide_to_utf8(base_name(files[p.first].path)), 100);
            ++journal.moved_count;
            --journal.kept_count;
        }
        return;
    }

    std::string q = "Přesunout " + std::to_string(dup_pairs.size()) + " přesných duplikátů (" + mb + ") do koše?\n"
                    "Originály zůstanou zachovány (nejstarší / nejkratší cesta).";
    if (!cb.confirm || !cb.confirm("Potvrzení smazání", q)) {
        cb.log("Zrušeno uživatelem — nic nebylo smazáno.\n");
        return;
    }

    int deleted = 0;
    for (const auto& p : dup_pairs) {
        if (stopped(cb)) break;
        const std::wstring& kpath = files[p.first].path;
        const std::wstring& dpath = files[p.second].path;
        if (GetFileAttributesW(win_long_path(kpath).c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring from = dpath;
        from.push_back(L'\0');
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT;
        if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
            ++deleted;
            record_report_only(journal, "moved", "do_kose", dpath, "SHA-256 shoda",
                               "Přesunuto do koše (zachováno: " + wide_to_utf8(base_name(kpath)) + ")", 100);
            ++journal.moved_count;
            --journal.kept_count;
        } else {
            cb.log("Nelze přesunout do koše: " + wide_to_utf8(dpath) + "\n");
            record_report_only(journal, "error", "do_kose", dpath, "SHA-256 shoda", "Chyba při mazání");
        }
    }
    cb.log("Přesunuto do koše: " + std::to_string(deleted) + " z " + std::to_string(dup_pairs.size()) + "\n");
}

// ---------- 2. Similar Photos (pHash + dHash + Color + Union-Find + optional AI) ----------
void run_similar(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    size_t n = files.size();
    std::vector<ImageSig> sigs(n);
    std::vector<bool> is_vid(n, false);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    "Počítám otisky (pHash/dHash): " + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        is_vid[i] = is_video_file(files[i].path);
        Img img = load_image_bgra(files[i].path, 512, true);
        if (img.valid()) sigs[i] = compute_signature(img);
    }
    if (stopped(cb)) return;

    DisjointSet ds(n);
    int ai_checks = 0;
    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (!sigs[i].valid || sigs[i].is_flat) continue;
        for (size_t j = i + 1; j < n && !stopped(cb); ++j) {
            if (!sigs[j].valid || sigs[j].is_flat || is_vid[i] != is_vid[j]) continue;
            if (ds.find(i) == ds.find(j)) continue;
            SimilarityResult sim = compare_signatures(sigs[i], sigs[j], sens);
            if (sim.is_match) {
                ds.unite(i, j);
            } else if (sim.borderline && ai_ok && ai_checks < 250) {
                ++ai_checks;
                cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                            "AI ověřuje podobnou dvojici #" + std::to_string(ai_checks) + "…");
                Img im1 = load_image_bgra(files[i].path, ep.jpeg_max_side, true);
                Img im2 = load_image_bgra(files[j].path, ep.jpeg_max_side, true);
                if (!im1.valid() || !im2.valid()) continue;
                std::string b1 = img_to_b64_jpeg(im1, ep.jpeg_max_side);
                std::string b2 = img_to_b64_jpeg(im2, ep.jpeg_max_side);
                std::string reply, err;
                if (!ai_chat_vision(ep, kSystemJson, make_pair_verify_prompt(), {b1, b2}, reply, err, cb.stop_flag)) {
                    cb.log("AI ověření přeskočeno (" + err + ") — pokračuji pouze lokálně.\n");
                    ai_ok = false;
                } else {
                    auto pr = parse_pair_reply(reply);
                    if (pr.ok && pr.near_duplicate && pr.confidence >= cfg.min_confidence) {
                        ds.unite(i, j);
                        cb.log("AI potvrdilo podobnost: " + wide_to_utf8(base_name(files[i].path)) + " ~ " +
                               wide_to_utf8(base_name(files[j].path)) + " (" + pr.reason + ")\n");
                    }
                }
            }
        }
    }

    std::map<size_t, std::vector<size_t>> groups;
    for (size_t i = 0; i < n; ++i) {
        if (sigs[i].valid && !sigs[i].is_flat) groups[ds.find(i)].push_back(i);
    }

    int gnum = 0;
    for (const auto& kv : groups) {
        if (kv.second.size() < 2) continue;
        ++gnum;
        wchar_t sub[64];
        swprintf(sub, 64, L"_Podobne\\skupina_%04d", gnum);
        std::string label = "skupina_" + std::to_string(gnum) + " (" + std::to_string(kv.second.size()) + " ks)";
        cb.log("Skupina " + std::to_string(gnum) + ": " + std::to_string(kv.second.size()) + " podobných souborů\n");
        for (size_t idx : kv.second) {
            move_to_subdir(journal, sub, files[idx].path, label, "", "Podobná fotka / duplicita", -1, false);
        }
    }
    cb.log("\nHotovo. Vytvořeno skupin podobných: " + std::to_string(gnum) + " (AI ověření: " + std::to_string(ai_checks) + ")\n");
}

// ---------- 3. Blur Filter (Local math + optional AI confirmation on flagged/borderline) ----------
void run_blur(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    size_t n = files.size();
    int ai_calls = 0;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (is_video_file(files[i].path)) continue;
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    "Kontroluji ostrost: " + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));

        Img img = load_image_bgra(files[i].path, 1024, false);
        if (!img.valid()) {
            record_report_only(journal, "error", "rozmazane", files[i].path, "", "Nepodařilo se dekódovat obrázek");
            continue;
        }
        SharpnessResult sh = analyze_sharpness(img, sens);
        if (!sh.valid) {
            record_report_only(journal, "kept", "preskoceno", files[i].path, "", sh.reason);
            continue;
        }

        std::string score_txt = "ostrost " + fmt1(sh.score) + (sh.noise_est > 3.0 ? " (šum " + fmt1(sh.noise_est) + ")" : "");
        if (!sh.is_blurry && !sh.is_borderline) {
            record_report_only(journal, "kept", "ostra", files[i].path, score_txt, sh.reason);
            continue;
        }

        // Flagged or borderline -> ask local AI if enabled!
        if (ai_ok) {
            ++ai_calls;
            std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side);
            std::string reply, err;
            if (!ai_chat_vision(ep, kSystemJson, make_blur_verify_prompt(sh.score, sh.is_motion_blur), {b64}, reply, err, cb.stop_flag)) {
                cb.log("AI server nedostupný (" + err + ") — pokračuji lokálně.\n");
                ai_ok = false;
            } else {
                auto br = parse_blur_reply(reply);
                if (br.ok) {
                    if (!br.is_blurry) {
                        cb.log("AI zachránilo ostrou/bokeh fotku: " + wide_to_utf8(base_name(files[i].path)) + " — " + br.reason + "\n");
                        record_report_only(journal, "kept", br.kind, files[i].path, score_txt, "AI: " + br.reason, br.confidence);
                        continue;
                    }
                    if (br.confidence < cfg.min_confidence) {
                        move_to_subdir(journal, L"_Ke_Kontrole\\rozmazane", files[i].path, "nejiste_rozmazane", score_txt,
                                       "AI (nízká jistota): " + br.reason, br.confidence, true);
                        continue;
                    }
                    std::wstring sub = (br.kind.find("pohyb") != std::string::npos) ? L"_Rozmazane\\pohybove" : L"_Rozmazane\\rozmazane";
                    cb.log("Rozmazaná (" + std::to_string(br.confidence) + "%): " + wide_to_utf8(base_name(files[i].path)) + " — " + br.reason + "\n");
                    move_to_subdir(journal, sub, files[i].path, br.kind, score_txt, "AI: " + br.reason, br.confidence, false);
                    continue;
                }
            }
        }

        // Local-only fallback
        if (sh.is_blurry) {
            std::wstring sub = sh.is_motion_blur ? L"_Rozmazane\\pohybove" : L"_Rozmazane\\rozmazane";
            cb.log("Rozmazaná (" + score_txt + "): " + wide_to_utf8(base_name(files[i].path)) + "\n");
            move_to_subdir(journal, sub, files[i].path, sh.is_motion_blur ? "pohybove" : "rozmazane", score_txt, sh.reason, -1, false);
        } else {
            move_to_subdir(journal, L"_Ke_Kontrole\\rozmazane", files[i].path, "mozna_rozmazana", score_txt, sh.reason, -1, true);
        }
    }
    cb.log("\nHotovo. Rozmazaných: " + std::to_string(journal.moved_count) +
           ", ke kontrole: " + std::to_string(journal.review_count) +
           ", AI ověření: " + std::to_string(ai_calls) + "\n");
}

// ---------- 4. Exposure Filter (Histogram + RGB clip + optional AI verification) ----------
void run_exposure(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    size_t n = files.size();
    int ai_calls = 0;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (is_video_file(files[i].path)) continue;
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    "Kontroluji expozici: " + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));

        Img img = load_image_bgra(files[i].path, 1024, false);
        if (!img.valid()) continue;
        SharpnessResult sh = analyze_sharpness(img, sens);
        ExposureResult ex = analyze_exposure(img, &sh, sens);
        if (!ex.valid) continue;

        std::string score_txt = "jas " + fmt1(ex.mean) + ", bíl.clip " + fmt1(ex.over_pct) + "%, tm.clip " + fmt1(ex.under_pct) + "%";
        if (ex.kind == ExposureKind::Ok) {
            record_report_only(journal, "kept", "expozice_ok", files[i].path, score_txt, "OK");
            continue;
        }

        if (ai_ok) {
            ++ai_calls;
            std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side);
            std::string reply, err;
            if (!ai_chat_vision(ep, kSystemJson, make_exposure_verify_prompt(ex.reason, ex.mean, ex.over_pct, ex.under_pct), {b64}, reply, err, cb.stop_flag)) {
                cb.log("AI server nedostupný (" + err + ") — pokračuji lokálně.\n");
                ai_ok = false;
            } else {
                auto er = parse_exposure_reply(reply);
                if (er.ok) {
                    if (!er.is_bad) {
                        cb.log("AI zachránilo záměrně světlou/tmavou fotku: " + wide_to_utf8(base_name(files[i].path)) + " — " + er.reason + "\n");
                        record_report_only(journal, "kept", er.kind, files[i].path, score_txt, "AI: " + er.reason, er.confidence);
                        continue;
                    }
                    if (er.confidence < cfg.min_confidence) {
                        move_to_subdir(journal, L"_Ke_Kontrole\\expozice", files[i].path, er.kind, score_txt, "AI (nízká jistota): " + er.reason, er.confidence, true);
                        continue;
                    }
                    std::wstring sub = (er.kind.find("pod") != std::string::npos) ? L"_Expozice\\podexponovane" : L"_Expozice\\preexponovane";
                    move_to_subdir(journal, sub, files[i].path, er.kind, score_txt, "AI: " + er.reason, er.confidence, false);
                    continue;
                }
            }
        }

        // Local-only fallback
        if (ex.kind == ExposureKind::HighKeyCheck || ex.kind == ExposureKind::LowKeyCheck) {
            move_to_subdir(journal, L"_Ke_Kontrole\\expozice", files[i].path, "zkontrolovat_ostry_objekt", score_txt, ex.reason, -1, true);
        } else if (ex.kind == ExposureKind::Overexposed) {
            move_to_subdir(journal, L"_Expozice\\preexponovane", files[i].path, "preexponovane", score_txt, ex.reason, -1, false);
        } else {
            move_to_subdir(journal, L"_Expozice\\podexponovane", files[i].path, "podexponovane", score_txt, ex.reason, -1, false);
        }
    }
    cb.log("\nHotovo. Špatná expozice: " + std::to_string(journal.moved_count) +
           ", ke kontrole: " + std::to_string(journal.review_count) +
           ", AI ověření: " + std::to_string(ai_calls) + "\n");
}

// ---------- 5. Classify (Text + Category + Quality + Confidence routing) ----------
void run_classify(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    auto cats = parse_categories(cfg.categories);
    std::string prompt = make_classify_prompt(cats);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    size_t n = files.size();
    ULONGLONG t0 = GetTickCount64();
    int consecutive_errs = 0;

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    "Třídím pomocí AI: " + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        Img img = load_image_bgra(files[i].path, ep.jpeg_max_side, true);
        if (!img.valid()) {
            record_report_only(journal, "error", "trideni", files[i].path, "", "Nelze načíst obrázek");
            continue;
        }
        std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side, ep.jpeg_quality);
        std::string reply, err;
        if (!ai_chat_vision(ep, kSystemJson, prompt, {b64}, reply, err, cb.stop_flag)) {
            cb.log("Chyba AI (" + wide_to_utf8(base_name(files[i].path)) + "): " + err + "\n");
            record_report_only(journal, "error", "trideni", files[i].path, "", err);
            if (++consecutive_errs >= 3) {
                cb.log("\nZastaveno po 3 po sobě jdoucích chybách AI serveru.\n");
                break;
            }
            continue;
        }
        consecutive_errs = 0;
        auto cls = parse_classify_reply(reply, cats);
        if (!cls.ok) {
            cb.log("Nerozpoznaná odpověď pro " + wide_to_utf8(base_name(files[i].path)) + ": " + reply.substr(0, 140) + "\n");
            move_to_subdir(journal, L"_Ke_Kontrole\\trideni", files[i].path, "necititelna_odpoved", "", reply.substr(0, 120), 0, true);
            continue;
        }

        std::string score_txt = "kvalita " + std::to_string(cls.quality) + "/10" + (cls.is_blurry ? ", neostrá" : "");
        std::string label = std::string(cls.has_text ? "s_textem/" : "bez_textu/") + cls.category;
        if (cls.confidence < cfg.min_confidence) {
            move_to_subdir(journal, L"_Ke_Kontrole\\trideni", files[i].path, label, score_txt, "Nízká jistota: " + cls.reason, cls.confidence, true);
            cb.log("? " + wide_to_utf8(base_name(files[i].path)) + " -> _Ke_Kontrole (" + label + ", " + std::to_string(cls.confidence) + "%)\n");
        } else {
            std::wstring sub = std::wstring(L"_Roztridene\\") + (cls.has_text ? L"s_textem\\" : L"bez_textu\\") + utf8_to_wide(cls.category);
            move_to_subdir(journal, sub, files[i].path, label, score_txt, cls.reason, cls.confidence, false);
            cb.log("✓ " + wide_to_utf8(base_name(files[i].path)) + " -> " + label + " (" + std::to_string(cls.confidence) + "%) " + cls.reason + "\n");
        }
    }
    cb.log("\nRoztříděno: " + std::to_string(journal.moved_count) + ", ke kontrole: " + std::to_string(journal.review_count) +
           ", chyby: " + std::to_string(journal.error_count) + "\n");
}

// ---------- 6. Custom AI Filter ----------
void run_custom_filter(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    std::string cond = trim(cfg.custom_prompt);
    if (cond.empty()) {
        cb.log("Zadej nejprve text podmínky pro vlastní AI filtr (např. \"fotky se psem nebo kočkou\").\n");
        return;
    }
    std::string prompt = make_custom_filter_prompt(cond);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    size_t n = files.size();
    ULONGLONG t0 = GetTickCount64();
    int consecutive_errs = 0;

    cb.log("Vlastní AI filtr: \"" + cond + "\"\n");
    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    "AI filtruje: " + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        Img img = load_image_bgra(files[i].path, ep.jpeg_max_side, true);
        if (!img.valid()) continue;
        std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side, ep.jpeg_quality);
        std::string reply, err;
        if (!ai_chat_vision(ep, kSystemJson, prompt, {b64}, reply, err, cb.stop_flag)) {
            cb.log("Chyba AI (" + wide_to_utf8(base_name(files[i].path)) + "): " + err + "\n");
            record_report_only(journal, "error", "filtr_ai", files[i].path, "", err);
            if (++consecutive_errs >= 3) {
                cb.log("\nZastaveno po 3 po sobě jdoucích chybách AI serveru.\n");
                break;
            }
            continue;
        }
        consecutive_errs = 0;
        auto fr = parse_filter_reply(reply);
        if (!fr.ok) {
            move_to_subdir(journal, L"_Ke_Kontrole\\filtr_ai", files[i].path, "necititelna_odpoved", "", reply.substr(0, 120), 0, true);
            continue;
        }
        if (fr.match && fr.confidence >= cfg.min_confidence) {
            move_to_subdir(journal, L"_Filtr_AI\\vyhovuje", files[i].path, "vyhovuje", "", fr.reason, fr.confidence, false);
            cb.log("✓ VYHOVUJE (" + std::to_string(fr.confidence) + "%): " + wide_to_utf8(base_name(files[i].path)) + " — " + fr.reason + "\n");
        } else if (fr.match || fr.confidence < cfg.min_confidence) {
            move_to_subdir(journal, L"_Ke_Kontrole\\filtr_ai", files[i].path, fr.match ? "mozna_vyhovuje" : "nejiste", "", fr.reason, fr.confidence, true);
        } else {
            record_report_only(journal, "kept", "nevyhovuje", files[i].path, "", fr.reason, fr.confidence);
        }
    }
    cb.log("\nVyhovuje: " + std::to_string(journal.moved_count) + ", ke kontrole: " + std::to_string(journal.review_count) +
           ", nevyhovuje/ponecháno: " + std::to_string(journal.kept_count) + "\n");
}

// ---------- Shared Shot Data for Series / PickBest ----------
struct Shot {
    size_t idx = 0;
    ULONGLONG t = 0;
    std::array<float, 64 * 64> g64{};
    std::array<double, 16> foc{};
    double local_q = 0.0;
    double mean_luma = 0.0;
    int w = 0, h = 0;
    bool ok = false;
    bool is_blur = false;
};

std::vector<Shot> load_shots_sorted(const std::vector<MediaFile>& files, bool need_sharp_q, Sensitivity sens, const WorkflowCallbacks& cb) {
    std::vector<Shot> shots;
    shots.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        if (is_video_file(files[i].path)) continue;
        Shot s;
        s.idx = i;
        s.t = get_capture_time(files[i].path, files[i].write_time);
        shots.push_back(std::move(s));
    }
    std::sort(shots.begin(), shots.end(), [&](const Shot& a, const Shot& b) {
        std::wstring da = dir_name(files[a.idx].path);
        std::wstring db = dir_name(files[b.idx].path);
        int c = _wcsicmp(da.c_str(), db.c_str());
        if (c != 0) return c < 0;
        if (a.t != b.t) return a.t < b.t;
        return _wcsicmp(files[a.idx].path.c_str(), files[b.idx].path.c_str()) < 0;
    });

    ULONGLONG t0 = GetTickCount64();
    for (size_t k = 0; k < shots.size() && !stopped(cb); ++k) {
        cb.progress(static_cast<int>(k + 1), static_cast<int>(shots.size()),
                    "Analyzuji snímky: " + std::to_string(k + 1) + "/" + std::to_string(shots.size()) + fmt_eta(t0, static_cast<int>(k + 1), static_cast<int>(shots.size())));
        Img img = load_image_bgra(files[shots[k].idx].path, need_sharp_q ? 1024 : 768, false);
        if (!img.valid() || img.w < 64 || img.h < 64) continue;
        build_gray64(img, shots[k].g64);
        double sum = 0;
        for (float v : shots[k].g64) sum += v;
        shots[k].mean_luma = sum / (64.0 * 64.0);
        compute_focus_map16(img, shots[k].foc);
        shots[k].w = img.w;
        shots[k].h = img.h;
        shots[k].ok = true;
        if (need_sharp_q) {
            auto sh = analyze_sharpness(img, sens);
            auto ex = analyze_exposure(img, &sh, sens);
            shots[k].is_blur = sh.is_blurry || sh.is_motion_blur;
            shots[k].local_q = compute_local_quality(img, sh, ex);
        }
    }
    return shots;
}

bool same_dir(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(dir_name(a).c_str(), dir_name(b).c_str()) == 0;
}

// ---------- 7. Pick Best (Burst Grouping + Local Score + Multi-image AI Jury) ----------
void run_pick_best(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    auto shots = load_shots_sorted(files, true, sens, cb);
    if (stopped(cb)) return;

    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    int groups = 0;

    for (size_t start = 0, k = 1; k <= shots.size() && !stopped(cb); ++k) {
        bool link = false;
        if (k < shots.size()) {
            const Shot& a = shots[start];
            const Shot& prev = shots[k - 1];
            const Shot& b = shots[k];
            int sh = 0;
            if (a.ok && b.ok && same_dir(files[a.idx].path, files[b.idx].path) &&
                b.t >= prev.t && (b.t - prev.t) <= 600000000ULL &&
                ((a.w > a.h) == (b.w > b.h)) &&
                match_gray64(a.g64.data(), b.g64.data(), 8, 8, &sh) >= 0.84 &&
                std::fabs(a.mean_luma - b.mean_luma) < 25.0 &&
                !is_refocused_pair(a.foc, b.foc))
            {
                link = true;
            }
        }
        if (link) continue;

        if (k - start > 1) {
            ++groups;
            size_t cnt = k - start;
            size_t best_j = start;
            for (size_t j = start + 1; j < k; ++j) {
                if (shots[j].local_q > shots[best_j].local_q) best_j = j;
            }
            std::string ai_note = "Lokální skóre (ostrost + expozice + DR)";
            int conf = -1;

            if (ai_ok && cnt >= 2 && cnt <= 6) {
                std::vector<std::string> imgs_b64;
                for (size_t j = start; j < k; ++j) {
                    Img im = load_image_bgra(files[shots[j].idx].path, std::min(ep.jpeg_max_side, 768), false);
                    if (im.valid()) imgs_b64.push_back(img_to_b64_jpeg(im, std::min(ep.jpeg_max_side, 768), 82));
                }
                if (imgs_b64.size() == cnt) {
                    std::string reply, err;
                    cb.progress(static_cast<int>(k), static_cast<int>(shots.size()),
                                "AI vybírá nejlepší ze skupiny #" + std::to_string(groups) + " (" + std::to_string(cnt) + " fotek)…");
                    if (ai_chat_vision(ep, kSystemJson, make_best_pick_prompt(cnt), imgs_b64, reply, err, cb.stop_flag)) {
                        auto bp = parse_best_pick_reply(reply, cnt);
                        if (bp.ok && bp.confidence >= 55) {
                            best_j = start + static_cast<size_t>(bp.best_index);
                            ai_note = "AI porota: " + bp.reason;
                            conf = bp.confidence;
                        }
                    } else {
                        cb.log("AI vícenásobný obrázek selhal (" + err + ") — používám lokální skóre.\n");
                        ai_ok = false;
                    }
                }
            }

            std::wstring best_stem = stem_name(files[shots[best_j].idx].path);
            std::wstring sub = L"_Horsi\\" + best_stem;
            cb.log("NECHÁM: " + wide_to_utf8(base_name(files[shots[best_j].idx].path)) + " (skóre " + fmt1(shots[best_j].local_q) + ") — " + ai_note + "\n");
            record_report_only(journal, "kept", "nejlepsi", files[shots[best_j].idx].path, "skóre " + fmt1(shots[best_j].local_q), ai_note, conf);

            for (size_t j = start; j < k; ++j) {
                if (j == best_j) continue;
                move_to_subdir(journal, sub, files[shots[j].idx].path, "horsi_z_serie",
                               "skóre " + fmt1(shots[j].local_q),
                               "Vybrána jiná fotka: " + wide_to_utf8(base_name(files[shots[best_j].idx].path)), conf, false);
            }
        }
        start = k;
    }
    cb.log("\nSkupin sérií: " + std::to_string(groups) + ", přesunuto horších: " + std::to_string(journal.moved_count) + "\n");
}

// ---------- 8, 9, 10. Macro / Panorama / HDR Series ----------
void run_series(WorkflowMode mode, std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool is_pano = (mode == WorkflowMode::PanoramaSeries);
    bool is_hdr  = (mode == WorkflowMode::HdrSeries);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    auto shots = load_shots_sorted(files, is_pano, sens, cb);
    if (stopped(cb)) return;

    int groups = 0;
    if (is_hdr) {
        int fixed_n = (cfg.hdr_count == 1) ? 3 : (cfg.hdr_count == 2) ? 5 : (cfg.hdr_count == 3) ? 7 : 0; // 0 = auto
        for (size_t k = 0; k < shots.size() && !stopped(cb); ) {
            size_t run_end = k + 1;
            while (run_end < shots.size() && run_end - k < 9) {
                const Shot& a = shots[run_end - 1];
                const Shot& b = shots[run_end];
                int sh = 0;
                if (!a.ok || !b.ok || !same_dir(files[a.idx].path, files[b.idx].path) ||
                    b.t < a.t || (b.t - a.t) > 50000000ULL || ((a.w > a.h) != (b.w > b.h)) ||
                    match_gray64(a.g64.data(), b.g64.data(), 6, 6, &sh) < 0.78)
                    break;
                ++run_end;
            }
            size_t len = run_end - k;
            if ((fixed_n == 0 && len >= 3) || (fixed_n > 0 && len >= static_cast<size_t>(fixed_n))) {
                size_t take = (fixed_n > 0) ? static_cast<size_t>(fixed_n) : len;
                // Real HDR brackets have distinct, wide exposure steps (not slight cloud/AE drift)
                std::vector<double> lumas;
                for (size_t j = k; j < k + take; ++j) lumas.push_back(shots[j].mean_luma);
                std::sort(lumas.begin(), lumas.end());
                double spread = lumas.back() - lumas.front();
                bool distinct = (spread >= 32.0);
                for (size_t j = 1; j < lumas.size() && distinct; ++j) {
                    if (lumas[j] - lumas[j - 1] < 14.0) distinct = false;
                }
                if (distinct) {
                    ++groups;
                    wchar_t sub[64];
                    swprintf(sub, 64, L"_Serie\\hdr_%04d", groups);
                    std::string label = "hdr_" + std::to_string(groups) + " (" + std::to_string(take) + " ks)";
                    for (size_t j = k; j < k + take; ++j) {
                        move_to_subdir(journal, sub, files[shots[j].idx].path, label, "jas " + fmt1(shots[j].mean_luma), "HDR bracketing series");
                    }
                    k += take;
                    continue;
                }
            }
            ++k;
        }
        cb.log("\nVytvořeno HDR sérií: " + std::to_string(groups) + "\n");
        return;
    }

    if (!is_pano) {
        // Two-stage Macro Focus-Stack detection:
        // 1. Cluster consecutive burst shots with near-identical framing anchored to BOTH
        //    the previous frame and the cluster start (prevents panorama drift and drops no middle frames).
        // 2. Require at least 6 shots and verify across the ENTIRE cluster that focus shifts across >= 2 planes.
        const ULONGLONG max_gap = (sens == Sensitivity::Strict) ? 20000000ULL
                                : (sens == Sensitivity::Balanced) ? 40000000ULL
                                                                  : 60000000ULL; // 2s / 4s / 6s
        const size_t min_macro_shots = 6;
        size_t start = 0;
        while (start < shots.size() && !stopped(cb)) {
            if (!shots[start].ok) { ++start; continue; }
            size_t end = start + 1;
            double min_ncc_seen = 1.0;
            int max_sh_seen = 0;
            while (end < shots.size() && end - start < 40) {
                const Shot& anchor = shots[start];
                const Shot& prev = shots[end - 1];
                const Shot& cur = shots[end];
                if (!cur.ok || !same_dir(files[anchor.idx].path, files[cur.idx].path) ||
                    cur.t < prev.t || (cur.t - prev.t) > max_gap)
                    break;
                double asp_a = static_cast<double>(anchor.w) / std::max(1, anchor.h);
                double asp_p = static_cast<double>(prev.w) / std::max(1, prev.h);
                double asp_c = static_cast<double>(cur.w) / std::max(1, cur.h);
                double ncc_prev = 0.0, ncc_anc = 0.0;
                int sh_prev = 0, sh_anc = 0;
                if (!is_macro_same_framing(prev.g64.data(), cur.g64.data(), prev.mean_luma, cur.mean_luma, asp_p, asp_c, sens, &ncc_prev, &sh_prev) ||
                    !is_macro_same_framing(anchor.g64.data(), cur.g64.data(), anchor.mean_luma, cur.mean_luma, asp_a, asp_c, sens, &ncc_anc, &sh_anc))
                    break;
                min_ncc_seen = std::min(min_ncc_seen, std::min(ncc_prev, ncc_anc));
                max_sh_seen = std::max(max_sh_seen, std::max(sh_prev, sh_anc));
                ++end;
            }
            size_t cnt = end - start;
            if (cnt >= min_macro_shots) {
                std::vector<std::array<double, 16>> fmaps;
                fmaps.reserve(cnt);
                for (size_t j = start; j < end; ++j) fmaps.push_back(shots[j].foc);
                double max_ratio = 1.0;
                int winners = 0;
                if (is_focus_stack_cluster(fmaps, sens, &max_ratio, &winners)) {
                    ++groups;
                    wchar_t sub[64];
                    swprintf(sub, 64, L"_Serie\\macro_%04d", groups);
                    std::string label = "macro_" + std::to_string(groups);
                    std::string score_txt = "shoda " + std::to_string(static_cast<int>(std::round(min_ncc_seen * 100.0))) +
                                            "%, posun " + std::to_string(max_sh_seen) +
                                            "/64, ostrost " + fmt1(max_ratio) + "x (" + std::to_string(winners) + " rovin)";
                    cb.log(label + ": " + std::to_string(cnt) + " fotek — " + score_txt + "\n");
                    for (size_t j = start; j < end; ++j) {
                        move_to_subdir(journal, sub, files[shots[j].idx].path, label, score_txt, "Macro focus-stack series");
                    }
                }
            }
            start = end;
        }
        cb.log("\nVytvořeno makro sérií: " + std::to_string(groups) + "\n");
        return;
    }

    // Panorama: require at least 3 overlapping sharp frames to eliminate casual 2-shot coincidences
    for (size_t start = 0, k = 1; k <= shots.size() && !stopped(cb); ++k) {
        bool link = false;
        if (k < shots.size()) {
            const Shot& a = shots[k - 1];
            const Shot& b = shots[k];
            if (a.ok && b.ok && !a.is_blur && !b.is_blur &&
                same_dir(files[a.idx].path, files[b.idx].path) &&
                b.t >= a.t && (b.t - a.t) <= 80000000ULL &&
                ((a.w > a.h) == (b.w > b.h)))
            {
                link = is_panorama_pair(a.g64.data(), b.g64.data());
            }
        }
        if (link) continue;
        if (k - start >= 3) {
            ++groups;
            wchar_t sub[64];
            swprintf(sub, 64, L"_Serie\\panorama_%04d", groups);
            std::string label = "panorama_" + std::to_string(groups);
            cb.log(label + ": " + std::to_string(k - start) + " fotek\n");
            for (size_t j = start; j < k; ++j) {
                move_to_subdir(journal, sub, files[shots[j].idx].path, label, "", "Panorama series");
            }
        }
        start = k;
    }
    cb.log("\nVytvořeno panorama sérií: " + std::to_string(groups) + "\n");
}

} // namespace

std::string workflow_mode_name(WorkflowMode m) {
    switch (m) {
        case WorkflowMode::ExactDuplicates: return "Přesné duplikáty";
        case WorkflowMode::SimilarPhotos:   return "Podobné fotky";
        case WorkflowMode::BlurFilter:      return "Rozmazané fotky";
        case WorkflowMode::ExposureFilter:  return "Expozice";
        case WorkflowMode::PickBest:        return "Vybrat nejlepší";
        case WorkflowMode::Classify:        return "Třídit (text + téma)";
        case WorkflowMode::CustomFilter:    return "Vlastní AI filtr";
        case WorkflowMode::MacroSeries:     return "Makro série";
        case WorkflowMode::PanoramaSeries:  return "Panorama série";
        case WorkflowMode::HdrSeries:       return "HDR série";
    }
    return "FotoFiltr AI";
}

WorkflowSummary run_workflow(
    WorkflowMode mode,
    const std::wstring& root_folder,
    const AppConfig& cfg,
    const WorkflowCallbacks& cb)
{
    WorkflowSummary sum;
    ULONGLONG t_start = GetTickCount64();

    MoveJournal journal;
    journal.root = root_folder;
    journal.session_id = make_session_id();
    journal.mode_name = workflow_mode_name(mode);
    journal.dry_run = cfg.dry_run;

    cb.log("=== " + journal.mode_name + (cfg.dry_run ? " [ZKUŠEBNÍ REŽIM — nic se nepřesouvá]" : "") + " ===\n");
    cb.log("Složka: " + wide_to_utf8(root_folder) + "\n");

    int scan_errs = 0;
    cb.progress(0, 1, "Prohledávám složku…");
    auto files = scan_media_folder(root_folder, cfg.include_subfolders, scan_errs, cb.stop_flag);
    sum.total_files = static_cast<int>(files.size());
    cb.log("Nalezeno souborů: " + std::to_string(files.size()) +
           (scan_errs ? (" (chyb při skenování: " + std::to_string(scan_errs) + ")") : "") + "\n\n");

    if (!files.empty() && !stopped(cb)) {
        switch (mode) {
            case WorkflowMode::ExactDuplicates: run_exact(files, journal, cb); break;
            case WorkflowMode::SimilarPhotos:   run_similar(files, cfg, journal, cb); break;
            case WorkflowMode::BlurFilter:      run_blur(files, cfg, journal, cb); break;
            case WorkflowMode::ExposureFilter:  run_exposure(files, cfg, journal, cb); break;
            case WorkflowMode::PickBest:        run_pick_best(files, cfg, journal, cb); break;
            case WorkflowMode::Classify:        run_classify(files, cfg, journal, cb); break;
            case WorkflowMode::CustomFilter:    run_custom_filter(files, cfg, journal, cb); break;
            case WorkflowMode::MacroSeries:
            case WorkflowMode::PanoramaSeries:
            case WorkflowMode::HdrSeries:       run_series(mode, files, cfg, journal, cb); break;
        }
    }

    if (cfg.generate_reports && !journal.entries.empty()) {
        std::wstring html_path;
        if (write_reports(journal, &html_path)) {
            sum.html_report_path = html_path;
            cb.log("Uložen HTML náhled: " + wide_to_utf8(html_path) + "\n");
        }
    }

    sum.stopped = stopped(cb);
    sum.completed = !sum.stopped;
    sum.moved = journal.moved_count;
    sum.review = journal.review_count;
    sum.kept = journal.kept_count;
    sum.errors = journal.error_count + scan_errs;
    sum.elapsed_sec = (GetTickCount64() - t_start) / 1000.0;

    if (sum.stopped) cb.log("\n*** Zastaveno uživatelem. ***\n");
    cb.progress(1, 1, sum.stopped ? "Zastaveno" : "Hotovo (" + fmt1(sum.elapsed_sec) + " s)");
    return sum;
}

} // namespace ff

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
#include <cwchar>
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

// Language-aware output folder helpers (0 = CZ, 1 = EN, 2 = ES, 3 = RU, 4 = JA)
std::wstring dir_similar(int lang, int gnum) {
    wchar_t sub[64];
    const wchar_t* root = lang == 0 ? L"_Podobne" : lang == 2 ? L"_Similares" :
                          lang == 3 ? L"_Похожие" : lang == 4 ? L"_類似写真" : L"_Similar";
    const wchar_t* group = lang == 0 ? L"skupina" : lang == 2 ? L"grupo" :
                           lang == 3 ? L"группа" : lang == 4 ? L"グループ" : L"group";
    swprintf(sub, 64, L"%ls\\%ls_%04d", root, group, gnum);
    return sub;
}
std::wstring dir_blurry(int lang, bool motion) {
    if (lang == 0) return motion ? L"_Rozmazane\\pohybove" : L"_Rozmazane\\rozmazane";
    if (lang == 2) return motion ? L"_Desenfocadas\\movimiento" : L"_Desenfocadas\\desenfocadas";
    if (lang == 3) return motion ? L"_Размытые\\смазанные" : L"_Размытые\\нечеткие";
    if (lang == 4) return motion ? L"_ぼけ写真\\手ブレ" : L"_ぼけ写真\\ピンぼけ";
    return motion ? L"_Blurry\\motion" : L"_Blurry\\blurry";
}
std::wstring dir_exposure(int lang, bool under) {
    if (lang == 0) return under ? L"_Expozice\\podexponovane" : L"_Expozice\\preexponovane";
    if (lang == 2) return under ? L"_Exposicion\\subexpuestas" : L"_Exposicion\\sobreexpuestas";
    if (lang == 3) return under ? L"_Экспозиция\\недоэкспонированные" : L"_Экспозиция\\переэкспонированные";
    if (lang == 4) return under ? L"_露出\\露出不足" : L"_露出\\露出過多";
    return under ? L"_Exposure\\underexposed" : L"_Exposure\\overexposed";
}
std::wstring dir_review(int lang, const wchar_t* kind) {
    const wchar_t* root = lang == 0 ? L"_Ke_Kontrole" : lang == 2 ? L"_Revision" :
                          lang == 3 ? L"_На_проверку" : lang == 4 ? L"_要確認" : L"_Review";
    const wchar_t* sub = kind;
    if (wcscmp(kind, L"blurry") == 0) {
        sub = lang == 0 ? L"rozmazane" : lang == 2 ? L"desenfoque" : lang == 3 ? L"размытие" : lang == 4 ? L"ぼけ" : L"blurry";
    } else if (wcscmp(kind, L"exposure") == 0) {
        sub = lang == 0 ? L"expozice" : lang == 2 ? L"exposicion" : lang == 3 ? L"экспозиция" : lang == 4 ? L"露出" : L"exposure";
    } else if (wcscmp(kind, L"sorted") == 0) {
        sub = lang == 0 ? L"trideni" : lang == 2 ? L"clasificacion" : lang == 3 ? L"сортировка" : lang == 4 ? L"分類" : L"sorted";
    } else if (wcscmp(kind, L"ai_filter") == 0) {
        sub = lang == 0 ? L"filtr_ai" : lang == 2 ? L"filtro_ia" : lang == 3 ? L"фильтр_ии" : lang == 4 ? L"AIフィルター" : L"ai_filter";
    }
    return std::wstring(root) + L"\\" + sub;
}
std::wstring dir_worse(int lang, const std::wstring& best_stem) {
    const wchar_t* root = lang == 0 ? L"_Horsi" : lang == 2 ? L"_Peores" :
                          lang == 3 ? L"_Худшие" : lang == 4 ? L"_低評価" : L"_Worse";
    return std::wstring(root) + L"\\" + best_stem;
}
std::wstring dir_sorted(int lang, bool has_text, const std::string& category) {
    const wchar_t* root = lang == 0 ? L"_Roztridene" : lang == 2 ? L"_Clasificadas" :
                          lang == 3 ? L"_Отсортированные" : lang == 4 ? L"_分類済み" : L"_Sorted";
    const wchar_t* text = lang == 0 ? (has_text ? L"s_textem" : L"bez_textu") :
                          lang == 2 ? (has_text ? L"con_texto" : L"sin_texto") :
                          lang == 3 ? (has_text ? L"с_текстом" : L"без_текста") :
                          lang == 4 ? (has_text ? L"テキストあり" : L"テキストなし") :
                                      (has_text ? L"with_text" : L"no_text");
    return std::wstring(root) + L"\\" + text + L"\\" + utf8_to_wide(category);
}
std::wstring dir_ai_filter(int lang) {
    if (lang == 0) return L"_Filtr_AI\\vyhovuje";
    if (lang == 2) return L"_Filtro_IA\\coinciden";
    if (lang == 3) return L"_Фильтр_ИИ\\совпадения";
    if (lang == 4) return L"_AIフィルター\\一致";
    return L"_AI_Filter\\matched";
}
std::wstring dir_series(int lang, const wchar_t* kind, int gnum) {
    wchar_t sub[64];
    const wchar_t* root = lang == 0 ? L"_Serie" : lang == 3 ? L"_Серии" :
                          lang == 4 ? L"_シリーズ" : L"_Series";
    const wchar_t* localized_kind = kind;
    if (wcscmp(kind, L"macro") == 0) {
        localized_kind = lang == 0 ? L"makro" : lang == 3 ? L"макро" : lang == 4 ? L"マクロ" : L"macro";
    } else if (wcscmp(kind, L"panorama") == 0) {
        localized_kind = lang == 0 ? L"panorama" : lang == 2 ? L"panoramica" : lang == 3 ? L"панорама" : lang == 4 ? L"パノラマ" : L"panorama";
    }
    swprintf(sub, 64, L"%ls\\%ls_%04d", root, localized_kind, gnum);
    return sub;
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

// ---------- 2. Similar Photos (pHash + dHash + Color + Keypoint RANSAC + Union-Find + optional AI) ----------
void run_similar(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    size_t n = files.size();
    std::vector<ImageSig> sigs(n);
    std::vector<FeatureSet> feats(n);
    std::vector<bool> is_vid(n, false);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    (en ? "Computing fingerprints: " : "Počítám otisky (pHash/dHash + body): ") +
                    std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        is_vid[i] = is_video_file(files[i].path);
        Img img = load_image_bgra(files[i].path, 512, true);
        if (img.valid()) {
            sigs[i] = compute_signature(img);
            if (!sigs[i].is_flat && !is_vid[i]) {
                feats[i] = extract_features(img, 320, 220);
            }
        }
    }
    if (stopped(cb)) return;

    DisjointSet ds(n);
    int ai_checks = 0;
    int kp_rescued = 0;
    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (!sigs[i].valid || sigs[i].is_flat) continue;
        for (size_t j = i + 1; j < n && !stopped(cb); ++j) {
            if (!sigs[j].valid || sigs[j].is_flat || is_vid[i] != is_vid[j]) continue;
            if (ds.find(i) == ds.find(j)) continue;
            SimilarityResult sim = compare_signatures(sigs[i], sigs[j], sens);

            // Keypoint inlier verification for slightly moved subjects on the same background (e.g. caterpillar bursts)
            if (!sim.is_match && !is_vid[i] && feats[i].valid() && feats[j].valid() && sim.color_diff < 52.0f) {
                double aspect_ratio = std::max(sigs[i].aspect / sigs[j].aspect, sigs[j].aspect / sigs[i].aspect);
                if (aspect_ratio <= 1.25) {
                    RansacTranslation tr = estimate_translation(feats[i], feats[j], 6.0f);
                    // Only merge small-shift bursts (reject wide panorama pans)
                    if (tr.ok && tr.shift_frac <= 0.14f && tr.inlier_ratio >= 0.35f) {
                        sim = compare_signatures(sigs[i], sigs[j], sens, tr.inliers);
                        if (sim.is_match) ++kp_rescued;
                    }
                }
            }

            if (sim.is_match) {
                ds.unite(i, j);
            } else if (sim.borderline && ai_ok && ai_checks < 250) {
                ++ai_checks;
                cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                            (en ? "AI verifying pair #" : "AI ověřuje podobnou dvojici #") + std::to_string(ai_checks) + "…");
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
        std::wstring sub = dir_similar(cfg.language, gnum);
        std::string label = (en ? "group_" : "skupina_") + std::to_string(gnum) + " (" + std::to_string(kv.second.size()) + (en ? " pcs)" : " ks)");
        cb.log((en ? "Group " : "Skupina ") + std::to_string(gnum) + ": " + std::to_string(kv.second.size()) +
               (en ? " similar files\n" : " podobných souborů\n"));
        for (size_t idx : kv.second) {
            move_to_subdir(journal, sub, files[idx].path, label, "", en ? "Similar photo / duplicate" : "Podobná fotka / duplicita", -1, false);
        }
    }
    cb.log("\n" + std::string(en ? "Done. Similar groups: " : "Hotovo. Vytvořeno skupin podobných: ") + std::to_string(gnum) +
           " (keypoint: " + std::to_string(kp_rescued) + ", AI: " + std::to_string(ai_checks) + ")\n");
}

// ---------- 3. Blur Filter (Local math + optional AI confirmation on flagged/borderline) ----------
void run_blur(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    size_t n = files.size();
    int ai_calls = 0;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (is_video_file(files[i].path)) continue;
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    (en ? "Checking sharpness: " : "Kontroluji ostrost: ") + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));

        Img img = load_image_bgra(files[i].path, 1024, false);
        if (!img.valid()) {
            record_report_only(journal, "error", en ? "blurry" : "rozmazane", files[i].path, "", en ? "Failed to decode image" : "Nepodařilo se dekódovat obrázek");
            continue;
        }
        ExifInfo exif = read_exif_info(files[i].path);
        SharpnessResult sh = analyze_sharpness(img, sens, &exif);
        if (!sh.valid) {
            record_report_only(journal, "kept", en ? "skipped" : "preskoceno", files[i].path, "", sh.reason);
            continue;
        }

        std::string score_txt = (en ? "sharp " : "ostrost ") + fmt1(sh.score) +
                                " (480: " + fmt1(sh.score_half) + ", r=" + fmt1(sh.scale_ratio) + ")" +
                                (sh.noise_est > 3.0 ? ((en ? " noise " : " šum ") + fmt1(sh.noise_est)) : "") +
                                (sh.slow_shutter_risk ? " [slow shutter]" : "");
        if (!sh.is_blurry && !sh.is_borderline) {
            record_report_only(journal, "kept", en ? "sharp" : "ostra", files[i].path, score_txt, sh.reason);
            continue;
        }

        // Flagged or borderline -> dual-crop AI verification (full photo + 1:1 512x512 focus crop)
        if (ai_ok) {
            ++ai_calls;
            std::string b64_full = img_to_b64_jpeg(img, ep.jpeg_max_side);
            double cx = 0.5, cy = 0.5;
            find_focus_crop_center(img, cx, cy);
            Img crop = load_image_crop_1to1(files[i].path, cx, cy, 512);
            if (!crop.valid()) {
                crop = extract_focus_crop(img, 512);
            }
            std::vector<std::string> payload;
            payload.push_back(std::move(b64_full));
            bool dual_crop = false;
            if (crop.valid()) {
                std::string b64_crop = img_to_b64_jpeg(crop, 512, std::max(ep.jpeg_quality, 88));
                if (!b64_crop.empty()) {
                    payload.push_back(std::move(b64_crop));
                    dual_crop = true;
                }
            }
            std::string reply, err;
            std::string prompt = make_blur_verify_prompt(sh.score, sh.is_motion_blur, dual_crop, sh.slow_shutter_risk);
            if (!ai_chat_vision(ep, kSystemJson, prompt, payload, reply, err, cb.stop_flag)) {
                cb.log((en ? "AI server unavailable (" : "AI server nedostupný (") + err + (en ? ") — continuing locally.\n" : ") — pokračuji lokálně.\n"));
                ai_ok = false;
            } else {
                auto br = parse_blur_reply(reply);
                if (br.ok) {
                    if (!br.is_blurry) {
                        cb.log((en ? "AI kept sharp/bokeh photo: " : "AI zachránilo ostrou/bokeh fotku: ") + wide_to_utf8(base_name(files[i].path)) + " — " + br.reason + "\n");
                        record_report_only(journal, "kept", br.kind, files[i].path, score_txt, "AI: " + br.reason, br.confidence);
                        continue;
                    }
                    if (br.confidence < cfg.min_confidence) {
                        move_to_subdir(journal, dir_review(cfg.language, L"blurry"), files[i].path,
                                       en ? "uncertain_blur" : "nejiste_rozmazane", score_txt,
                                       "AI (low conf): " + br.reason, br.confidence, true);
                        continue;
                    }
                    bool is_motion = (br.kind.find("pohyb") != std::string::npos || br.kind.find("motion") != std::string::npos);
                    std::wstring sub = dir_blurry(cfg.language, is_motion);
                    cb.log((en ? "Blurry (" : "Rozmazaná (") + std::to_string(br.confidence) + "%): " + wide_to_utf8(base_name(files[i].path)) + " — " + br.reason + "\n");
                    move_to_subdir(journal, sub, files[i].path, br.kind, score_txt, "AI: " + br.reason, br.confidence, false);
                    continue;
                }
            }
        }

        // Local-only fallback
        if (sh.is_blurry) {
            std::wstring sub = dir_blurry(cfg.language, sh.is_motion_blur);
            cb.log((en ? "Blurry (" : "Rozmazaná (") + score_txt + "): " + wide_to_utf8(base_name(files[i].path)) + "\n");
            move_to_subdir(journal, sub, files[i].path,
                           sh.is_motion_blur ? (en ? "motion" : "pohybove") : (en ? "blurry" : "rozmazane"),
                           score_txt, sh.reason, -1, false);
        } else {
            move_to_subdir(journal, dir_review(cfg.language, L"blurry"), files[i].path,
                           en ? "maybe_blurry" : "mozna_rozmazana", score_txt, sh.reason, -1, true);
        }
    }
    cb.log("\n" + std::string(en ? "Done. Blurry: " : "Hotovo. Rozmazaných: ") + std::to_string(journal.moved_count) +
           (en ? ", review: " : ", ke kontrole: ") + std::to_string(journal.review_count) +
           (en ? ", AI verified: " : ", AI ověření: ") + std::to_string(ai_calls) + "\n");
}

// ---------- 4. Exposure Filter (Histogram + RGB clip + optional AI verification) ----------
void run_exposure(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    bool ai_ok = cfg.use_ai_verify;
    size_t n = files.size();
    int ai_calls = 0;
    ULONGLONG t0 = GetTickCount64();

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        if (is_video_file(files[i].path)) continue;
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    (en ? "Checking exposure: " : "Kontroluji expozici: ") + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));

        Img img = load_image_bgra(files[i].path, 1024, false);
        if (!img.valid()) continue;
        SharpnessResult sh = analyze_sharpness(img, sens);
        ExposureResult ex = analyze_exposure(img, &sh, sens);
        if (!ex.valid) continue;

        std::string score_txt = (en ? "luma " : "jas ") + fmt1(ex.mean) + ", hi.clip " + fmt1(ex.over_pct) + "%, lo.clip " + fmt1(ex.under_pct) + "%";
        if (ex.kind == ExposureKind::Ok) {
            record_report_only(journal, "kept", "exposure_ok", files[i].path, score_txt, "OK");
            continue;
        }

        if (ai_ok) {
            ++ai_calls;
            std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side);
            std::string reply, err;
            if (!ai_chat_vision(ep, kSystemJson, make_exposure_verify_prompt(ex.reason, ex.mean, ex.over_pct, ex.under_pct), {b64}, reply, err, cb.stop_flag)) {
                cb.log((en ? "AI server unavailable (" : "AI server nedostupný (") + err + (en ? ") — continuing locally.\n" : ") — pokračuji lokálně.\n"));
                ai_ok = false;
            } else {
                auto er = parse_exposure_reply(reply);
                if (er.ok) {
                    if (!er.is_bad) {
                        cb.log((en ? "AI kept intentional bright/dark photo: " : "AI zachránilo záměrně světlou/tmavou fotku: ") + wide_to_utf8(base_name(files[i].path)) + " — " + er.reason + "\n");
                        record_report_only(journal, "kept", er.kind, files[i].path, score_txt, "AI: " + er.reason, er.confidence);
                        continue;
                    }
                    if (er.confidence < cfg.min_confidence) {
                        move_to_subdir(journal, dir_review(cfg.language, L"exposure"), files[i].path, er.kind, score_txt, "AI (low conf): " + er.reason, er.confidence, true);
                        continue;
                    }
                    bool is_under = (er.kind.find("pod") != std::string::npos || er.kind.find("under") != std::string::npos);
                    move_to_subdir(journal, dir_exposure(cfg.language, is_under), files[i].path, er.kind, score_txt, "AI: " + er.reason, er.confidence, false);
                    continue;
                }
            }
        }

        // Local-only fallback
        if (ex.kind == ExposureKind::HighKeyCheck || ex.kind == ExposureKind::LowKeyCheck) {
            move_to_subdir(journal, dir_review(cfg.language, L"exposure"), files[i].path,
                           en ? "check_sharp_subject" : "zkontrolovat_ostry_objekt", score_txt, ex.reason, -1, true);
        } else if (ex.kind == ExposureKind::Overexposed) {
            move_to_subdir(journal, dir_exposure(cfg.language, false), files[i].path, en ? "overexposed" : "preexponovane", score_txt, ex.reason, -1, false);
        } else {
            move_to_subdir(journal, dir_exposure(cfg.language, true), files[i].path, en ? "underexposed" : "podexponovane", score_txt, ex.reason, -1, false);
        }
    }
    cb.log("\n" + std::string(en ? "Done. Bad exposure: " : "Hotovo. Špatná expozice: ") + std::to_string(journal.moved_count) +
           (en ? ", review: " : ", ke kontrole: ") + std::to_string(journal.review_count) +
           (en ? ", AI verified: " : ", AI ověření: ") + std::to_string(ai_calls) + "\n");
}

// ---------- 5. Classify (Text + Category + Quality + Confidence routing) ----------
void run_classify(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    auto cats = parse_categories(cfg.categories);
    std::string prompt = make_classify_prompt(cats);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    size_t n = files.size();
    ULONGLONG t0 = GetTickCount64();
    int consecutive_errs = 0;

    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    (en ? "Classifying with AI: " : "Třídím pomocí AI: ") + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        Img img = load_image_bgra(files[i].path, ep.jpeg_max_side, true);
        if (!img.valid()) {
            record_report_only(journal, "error", en ? "classify" : "trideni", files[i].path, "", en ? "Cannot load image" : "Nelze načíst obrázek");
            continue;
        }
        std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side, ep.jpeg_quality);
        std::string reply, err;
        if (!ai_chat_vision(ep, kSystemJson, prompt, {b64}, reply, err, cb.stop_flag)) {
            cb.log((en ? "AI error (" : "Chyba AI (") + wide_to_utf8(base_name(files[i].path)) + "): " + err + "\n");
            record_report_only(journal, "error", en ? "classify" : "trideni", files[i].path, "", err);
            if (++consecutive_errs >= 3) {
                cb.log(en ? "\nStopped after 3 consecutive AI server errors.\n" : "\nZastaveno po 3 po sobě jdoucích chybách AI serveru.\n");
                break;
            }
            continue;
        }
        consecutive_errs = 0;
        auto cls = parse_classify_reply(reply, cats);
        if (!cls.ok) {
            cb.log((en ? "Unparsed reply for " : "Nerozpoznaná odpověď pro ") + wide_to_utf8(base_name(files[i].path)) + ": " + reply.substr(0, 140) + "\n");
            move_to_subdir(journal, dir_review(cfg.language, L"sorted"), files[i].path, en ? "unreadable_reply" : "necititelna_odpoved", "", reply.substr(0, 120), 0, true);
            continue;
        }

        std::string score_txt = (en ? "quality " : "kvalita ") + std::to_string(cls.quality) + "/10" + (cls.is_blurry ? (en ? ", blurry" : ", neostrá") : "");
        std::string label = (en ? (cls.has_text ? "with_text/" : "no_text/") : (cls.has_text ? "s_textem/" : "bez_textu/")) + cls.category;
        if (cls.confidence < cfg.min_confidence) {
            move_to_subdir(journal, dir_review(cfg.language, L"sorted"), files[i].path, label, score_txt, "Low conf: " + cls.reason, cls.confidence, true);
            cb.log("? " + wide_to_utf8(base_name(files[i].path)) + " -> " + (en ? "_Review" : "_Ke_Kontrole") + " (" + label + ", " + std::to_string(cls.confidence) + "%)\n");
        } else {
            std::wstring sub = dir_sorted(cfg.language, cls.has_text, cls.category);
            move_to_subdir(journal, sub, files[i].path, label, score_txt, cls.reason, cls.confidence, false);
            cb.log("✓ " + wide_to_utf8(base_name(files[i].path)) + " -> " + label + " (" + std::to_string(cls.confidence) + "%) " + cls.reason + "\n");
        }
    }
    cb.log("\n" + std::string(en ? "Sorted: " : "Roztříděno: ") + std::to_string(journal.moved_count) +
           (en ? ", review: " : ", ke kontrole: ") + std::to_string(journal.review_count) +
           (en ? ", errors: " : ", chyby: ") + std::to_string(journal.error_count) + "\n");
}

// ---------- 6. Custom AI Filter ----------
void run_custom_filter(std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    std::string cond = trim(cfg.custom_prompt);
    if (cond.empty()) {
        cb.log(en ? "Enter a custom AI filter condition first.\n"
                  : "Zadej nejprve text podmínky pro vlastní AI filtr (např. \"fotky se psem nebo kočkou\").\n");
        return;
    }
    std::string prompt = make_custom_filter_prompt(cond);
    AiEndpoint ep = endpoint_from_cfg(cfg);
    size_t n = files.size();
    ULONGLONG t0 = GetTickCount64();
    int consecutive_errs = 0;

    cb.log((en ? "Custom AI filter: \"" : "Vlastní AI filtr: \"") + cond + "\"\n");
    for (size_t i = 0; i < n && !stopped(cb); ++i) {
        cb.progress(static_cast<int>(i + 1), static_cast<int>(n),
                    (en ? "AI filtering: " : "AI filtruje: ") + std::to_string(i + 1) + "/" + std::to_string(n) + fmt_eta(t0, static_cast<int>(i + 1), static_cast<int>(n)));
        Img img = load_image_bgra(files[i].path, ep.jpeg_max_side, true);
        if (!img.valid()) continue;
        std::string b64 = img_to_b64_jpeg(img, ep.jpeg_max_side, ep.jpeg_quality);
        std::string reply, err;
        if (!ai_chat_vision(ep, kSystemJson, prompt, {b64}, reply, err, cb.stop_flag)) {
            cb.log((en ? "AI error (" : "Chyba AI (") + wide_to_utf8(base_name(files[i].path)) + "): " + err + "\n");
            record_report_only(journal, "error", en ? "ai_filter" : "filtr_ai", files[i].path, "", err);
            if (++consecutive_errs >= 3) {
                cb.log(en ? "\nStopped after 3 consecutive AI server errors.\n" : "\nZastaveno po 3 po sobě jdoucích chybách AI serveru.\n");
                break;
            }
            continue;
        }
        consecutive_errs = 0;
        auto fr = parse_filter_reply(reply);
        if (!fr.ok) {
            move_to_subdir(journal, dir_review(cfg.language, L"ai_filter"), files[i].path, en ? "unreadable_reply" : "necititelna_odpoved", "", reply.substr(0, 120), 0, true);
            continue;
        }
        if (fr.match && fr.confidence >= cfg.min_confidence) {
            move_to_subdir(journal, dir_ai_filter(cfg.language), files[i].path, en ? "matched" : "vyhovuje", "", fr.reason, fr.confidence, false);
            cb.log((en ? "✓ MATCH (" : "✓ VYHOVUJE (") + std::to_string(fr.confidence) + "%): " + wide_to_utf8(base_name(files[i].path)) + " — " + fr.reason + "\n");
        } else if (fr.match || fr.confidence < cfg.min_confidence) {
            move_to_subdir(journal, dir_review(cfg.language, L"ai_filter"), files[i].path,
                           fr.match ? (en ? "maybe_match" : "mozna_vyhovuje") : (en ? "uncertain" : "nejiste"),
                           "", fr.reason, fr.confidence, true);
        } else {
            record_report_only(journal, "kept", en ? "not_matched" : "nevyhovuje", files[i].path, "", fr.reason, fr.confidence);
        }
    }
    cb.log("\n" + std::string(en ? "Matched: " : "Vyhovuje: ") + std::to_string(journal.moved_count) +
           (en ? ", review: " : ", ke kontrole: ") + std::to_string(journal.review_count) +
           (en ? ", kept: " : ", nevyhovuje/ponecháno: ") + std::to_string(journal.kept_count) + "\n");
}

// ---------- Shared Shot Data for Series / PickBest ----------
struct Shot {
    size_t idx = 0;
    ULONGLONG t = 0;
    ExifInfo exif;
    std::array<float, 64 * 64> g64{};
    std::array<double, 16> foc{};
    FeatureSet feat;
    double local_q = 0.0;
    double mean_luma = 0.0;
    int w = 0, h = 0;
    bool ok = false;
    bool is_blur = false;
};

std::vector<Shot> load_shots_sorted(
    const std::vector<MediaFile>& files,
    bool need_sharp_q,
    bool need_features,
    Sensitivity sens,
    bool en,
    const WorkflowCallbacks& cb)
{
    std::vector<Shot> shots;
    shots.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        if (is_video_file(files[i].path)) continue;
        Shot s;
        s.idx = i;
        s.exif = read_exif_info(files[i].path);
        s.t = get_capture_time(files[i].path, files[i].write_time, &s.exif);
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
                    (en ? "Analyzing shots: " : "Analyzuji snímky: ") + std::to_string(k + 1) + "/" + std::to_string(shots.size()) + fmt_eta(t0, static_cast<int>(k + 1), static_cast<int>(shots.size())));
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
        if (need_features) {
            shots[k].feat = extract_features(img, 320, 220);
        }
        if (need_sharp_q) {
            auto sh = analyze_sharpness(img, sens, &shots[k].exif);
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
    bool en = (cfg.language != 0);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    auto shots = load_shots_sorted(files, true, false, sens, en, cb);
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
            std::string ai_note = en ? "Local score (sharpness + exposure + DR)" : "Lokální skóre (ostrost + expozice + DR)";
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
                                (en ? "AI picking best in burst #" : "AI vybírá nejlepší ze skupiny #") + std::to_string(groups) + " (" + std::to_string(cnt) + ")…");
                    if (ai_chat_vision(ep, kSystemJson, make_best_pick_prompt(cnt), imgs_b64, reply, err, cb.stop_flag)) {
                        auto bp = parse_best_pick_reply(reply, cnt);
                        if (bp.ok && bp.confidence >= 55) {
                            best_j = start + static_cast<size_t>(bp.best_index);
                            ai_note = (en ? "AI jury: " : "AI porota: ") + bp.reason;
                            conf = bp.confidence;
                        }
                    } else {
                        cb.log((en ? "AI multi-image failed (" : "AI vícenásobný obrázek selhal (") + err + (en ? ") — using local score.\n" : ") — používám lokální skóre.\n"));
                        ai_ok = false;
                    }
                }
            }

            std::wstring best_stem = stem_name(files[shots[best_j].idx].path);
            std::wstring sub = dir_worse(cfg.language, best_stem);
            cb.log((en ? "KEEP: " : "NECHÁM: ") + wide_to_utf8(base_name(files[shots[best_j].idx].path)) +
                   (en ? " (score " : " (skóre ") + fmt1(shots[best_j].local_q) + ") — " + ai_note + "\n");
            record_report_only(journal, "kept", en ? "best" : "nejlepsi", files[shots[best_j].idx].path,
                               (en ? "score " : "skóre ") + fmt1(shots[best_j].local_q), ai_note, conf);

            for (size_t j = start; j < k; ++j) {
                if (j == best_j) continue;
                move_to_subdir(journal, sub, files[shots[j].idx].path, en ? "worse_in_burst" : "horsi_z_serie",
                               (en ? "score " : "skóre ") + fmt1(shots[j].local_q),
                               (en ? "Picked better shot: " : "Vybrána jiná fotka: ") + wide_to_utf8(base_name(files[shots[best_j].idx].path)), conf, false);
            }
        }
        start = k;
    }
    cb.log("\n" + std::string(en ? "Burst groups: " : "Skupin sérií: ") + std::to_string(groups) +
           (en ? ", moved worse: " : ", přesunuto horších: ") + std::to_string(journal.moved_count) + "\n");
}

// ---------- 8, 9, 10. Macro / Panorama / HDR Series ----------
void run_series(WorkflowMode mode, std::vector<MediaFile>& files, const AppConfig& cfg, MoveJournal& journal, const WorkflowCallbacks& cb) {
    bool en = (cfg.language != 0);
    bool is_pano = (mode == WorkflowMode::PanoramaSeries);
    bool is_hdr  = (mode == WorkflowMode::HdrSeries);
    Sensitivity sens = static_cast<Sensitivity>(cfg.sensitivity);
    auto shots = load_shots_sorted(files, is_pano, is_pano, sens, en, cb);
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
                std::vector<double> lumas;
                std::vector<ExifInfo> exifs;
                lumas.reserve(take);
                exifs.reserve(take);
                for (size_t j = k; j < k + take; ++j) {
                    lumas.push_back(shots[j].mean_luma);
                    exifs.push_back(shots[j].exif);
                }
                bool used_exif = false;
                std::string detail;
                if (is_hdr_bracket_series(lumas, exifs, &used_exif, &detail)) {
                    ++groups;
                    std::wstring sub = dir_series(cfg.language, L"hdr", groups);
                    std::string label = "hdr_" + std::to_string(groups) + " (" + std::to_string(take) + (en ? " pcs)" : " ks)");
                    cb.log(label + " — " + detail + "\n");
                    for (size_t j = k; j < k + take; ++j) {
                        std::string sc = (en ? "luma " : "jas ") + fmt1(shots[j].mean_luma);
                        if (shots[j].exif.has_exposure_bias) {
                            char evb[24];
                            std::snprintf(evb, sizeof(evb), " (%+.1f EV)", shots[j].exif.exposure_bias);
                            sc += evb;
                        }
                        move_to_subdir(journal, sub, files[shots[j].idx].path, label, sc, "HDR bracketing (" + detail + ")");
                    }
                    k += take;
                    continue;
                }
            }
            ++k;
        }
        cb.log("\n" + std::string(en ? "HDR series found: " : "Vytvořeno HDR sérií: ") + std::to_string(groups) + "\n");
        return;
    }

    if (!is_pano) {
        // Two-stage Macro Focus-Stack detection:
        // 1. Cluster consecutive burst shots using sub-second EXIF timestamps when available,
        //    with near-identical framing anchored to BOTH previous frame and cluster start.
        // 2. Require >= 6 shots and verify across the ENTIRE cluster that focus shifts across >= 2 planes.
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
            bool has_subsec = shots[start].exif.has_subsec;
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
                has_subsec = has_subsec || cur.exif.has_subsec;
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
                    std::wstring sub = dir_series(cfg.language, L"macro", groups);
                    std::string label = "macro_" + std::to_string(groups);
                    std::string score_txt = (en ? "match " : "shoda ") + std::to_string(static_cast<int>(std::round(min_ncc_seen * 100.0))) +
                                            (en ? "%, shift " : "%, posun ") + std::to_string(max_sh_seen) +
                                            (en ? "/64, focus " : "/64, ostrost ") + fmt1(max_ratio) +
                                            "x (" + std::to_string(winners) + (en ? " planes)" : " rovin)") +
                                            (has_subsec ? " [ms]" : "");
                    cb.log(label + ": " + std::to_string(cnt) + (en ? " shots — " : " fotek — ") + score_txt + "\n");
                    for (size_t j = start; j < end; ++j) {
                        move_to_subdir(journal, sub, files[shots[j].idx].path, label, score_txt, "Macro focus-stack series");
                    }
                }
            }
            start = end;
        }
        cb.log("\n" + std::string(en ? "Macro series found: " : "Vytvořeno makro sérií: ") + std::to_string(groups) + "\n");
        return;
    }

    // Panorama: require >= 3 overlapping sharp frames with keypoint RANSAC translation consensus
    // consistently moving in ONE direction (axis + sign locked across the entire sequence).
    int pan_axis = 0; // 0 = unset, 1 = horizontal, 2 = vertical
    int pan_sign = 0; // +1 or -1 along dominant axis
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
                RansacTranslation tr;
                int sh = 0;
                if (is_panorama_pair(a.g64.data(), b.g64.data(), &a.feat, &b.feat, &sh, &tr)) {
                    int cur_axis = (std::fabs(tr.dx) >= std::fabs(tr.dy)) ? 1 : 2;
                    int cur_sign = (cur_axis == 1) ? (tr.dx >= 0.0f ? 1 : -1) : (tr.dy >= 0.0f ? 1 : -1);
                    if (pan_axis == 0) {
                        pan_axis = cur_axis;
                        pan_sign = cur_sign;
                        link = true;
                    } else if (cur_axis == pan_axis && cur_sign == pan_sign) {
                        link = true;
                    }
                }
            }
        }
        if (link) continue;
        if (k - start >= 3) {
            ++groups;
            std::wstring sub = dir_series(cfg.language, L"panorama", groups);
            std::string label = "panorama_" + std::to_string(groups);
            cb.log(label + ": " + std::to_string(k - start) + (en ? " shots\n" : " fotek\n"));
            for (size_t j = start; j < k; ++j) {
                move_to_subdir(journal, sub, files[shots[j].idx].path, label, "", "Panorama series (RANSAC verified)");
            }
        }
        start = k;
        pan_axis = 0;
        pan_sign = 0;
    }
    cb.log("\n" + std::string(en ? "Panorama series found: " : "Vytvořeno panorama sérií: ") + std::to_string(groups) + "\n");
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
    bool en = (cfg.language != 0);
    WorkflowSummary sum;
    ULONGLONG t_start = GetTickCount64();

    MoveJournal journal;
    journal.root = root_folder;
    journal.session_id = make_session_id();
    journal.mode_name = workflow_mode_name(mode);
    journal.dry_run = cfg.dry_run;
    journal.language = cfg.language;

    cb.log("=== " + journal.mode_name + (cfg.dry_run ? (en ? " [DRY RUN — no files moved]" : " [ZKUŠEBNÍ REŽIM — nic se nepřesouvá]") : "") + " ===\n");
    cb.log((en ? "Folder: " : "Složka: ") + wide_to_utf8(root_folder) + "\n");

    int scan_errs = 0;
    cb.progress(0, 1, en ? "Scanning folder…" : "Prohledávám složku…");
    auto files = scan_media_folder(root_folder, cfg.include_subfolders, scan_errs, cb.stop_flag);
    sum.total_files = static_cast<int>(files.size());
    cb.log((en ? "Files found: " : "Nalezeno souborů: ") + std::to_string(files.size()) +
           (scan_errs ? ((en ? " (scan errors: " : " (chyb při skenování: ") + std::to_string(scan_errs) + ")") : "") + "\n\n");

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
            cb.log((en ? "Saved HTML gallery: " : "Uložen HTML náhled: ") + wide_to_utf8(html_path) + "\n");
        }
    }

    sum.stopped = stopped(cb);
    sum.completed = !sum.stopped;
    sum.moved = journal.moved_count;
    sum.review = journal.review_count;
    sum.kept = journal.kept_count;
    sum.errors = journal.error_count + scan_errs;
    sum.elapsed_sec = (GetTickCount64() - t_start) / 1000.0;

    if (sum.stopped) cb.log(en ? "\n*** Stopped by user. ***\n" : "\n*** Zastaveno uživatelem. ***\n");
    cb.progress(1, 1, (sum.stopped ? (en ? "Stopped" : "Zastaveno") : (en ? "Done (" : "Hotovo (")) + (sum.stopped ? "" : fmt1(sum.elapsed_sec) + " s)"));
    return sum;
}

} // namespace ff

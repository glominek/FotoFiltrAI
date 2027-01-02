#include "../src/core_json.hpp"
#include "../src/core_vision.hpp"
#include "../src/core_ai_prompts.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace ff;

static Img make_synthetic_scene(int w, int h, double blur_sigma = 0.0, double noise_sigma = 0.0,
                                double bright_add = 0.0, bool crop_shift = false, bool stripes_only = false,
                                double motion_blur_px = 0.0) {
    Img img;
    img.w = w; img.h = h;
    img.bgra.resize(static_cast<size_t>(w) * h * 4);
    std::vector<float> buf(static_cast<size_t>(w) * h * 3);

    int ox = crop_shift ? w / 16 : 0;
    int oy = crop_shift ? h / 16 : 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double u = (x + ox) / static_cast<double>(w);
            double v = (y + oy) / static_cast<double>(h);
            double r = 30, g = 40, b = 55;
            if (stripes_only) {
                // Sharp architectural vertical blinds
                double stripe = (x % 16 < 8) ? 210.0 : 35.0;
                r = g = b = stripe;
            } else {
                // Checkerboard + concentric rings + sky gradient + colored block
                r = 40 + 110 * (1.0 - v);
                g = 60 + 130 * (1.0 - v);
                b = 90 + 150 * (1.0 - v);
                if (u > 0.25 && u < 0.75 && v > 0.25 && v < 0.75) {
                    int cx = static_cast<int>(u * 24);
                    int cy = static_cast<int>(v * 24);
                    if ((cx + cy) % 2 == 0) { r = 220; g = 180; b = 60; }
                    else { r = 25; g = 35; b = 80; }
                }
                double dx = u - 0.5, dy = v - 0.5;
                double dist = std::sqrt(dx * dx + dy * dy);
                if (dist < 0.18) {
                    double ring = std::sin(dist * 180.0);
                    r = ring > 0 ? 235 : 20;
                    g = ring > 0 ? 80 : 20;
                    b = ring > 0 ? 50 : 25;
                }
            }
            size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            buf[idx + 0] = static_cast<float>(b);
            buf[idx + 1] = static_cast<float>(g);
            buf[idx + 2] = static_cast<float>(r);
        }
    }

    // Optional isotropic box blur (3 passes ~ Gaussian)
    if (blur_sigma > 0.5) {
        int rad = std::max(1, static_cast<int>(std::round(blur_sigma)));
        std::vector<float> tmp(buf.size());
        for (int pass = 0; pass < 3; ++pass) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    float sr = 0, sg = 0, sb = 0; int c = 0;
                    for (int k = -rad; k <= rad; ++k) {
                        int xx = std::clamp(x + k, 0, w - 1);
                        size_t i = (static_cast<size_t>(y) * w + xx) * 3;
                        sb += buf[i]; sg += buf[i + 1]; sr += buf[i + 2]; ++c;
                    }
                    size_t o = (static_cast<size_t>(y) * w + x) * 3;
                    tmp[o] = sb / c; tmp[o + 1] = sg / c; tmp[o + 2] = sr / c;
                }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    float sr = 0, sg = 0, sb = 0; int c = 0;
                    for (int k = -rad; k <= rad; ++k) {
                        int yy = std::clamp(y + k, 0, h - 1);
                        size_t i = (static_cast<size_t>(yy) * w + x) * 3;
                        sb += tmp[i]; sg += tmp[i + 1]; sr += tmp[i + 2]; ++c;
                    }
                    size_t o = (static_cast<size_t>(y) * w + x) * 3;
                    buf[o] = sb / c; buf[o + 1] = sg / c; buf[o + 2] = sr / c;
                }
            }
        }
    }

    // Optional horizontal motion blur
    if (motion_blur_px >= 2.0) {
        int rad = static_cast<int>(std::round(motion_blur_px));
        std::vector<float> tmp(buf.size());
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float sr = 0, sg = 0, sb = 0; int c = 0;
                for (int k = -rad; k <= rad; ++k) {
                    int xx = std::clamp(x + k, 0, w - 1);
                    size_t i = (static_cast<size_t>(y) * w + xx) * 3;
                    sb += buf[i]; sg += buf[i + 1]; sr += buf[i + 2]; ++c;
                }
                size_t o = (static_cast<size_t>(y) * w + x) * 3;
                tmp[o] = sb / c; tmp[o + 1] = sg / c; tmp[o + 2] = sr / c;
            }
        }
        buf.swap(tmp);
    }

    std::mt19937 rng(42);
    std::normal_distribution<float> nd(0.0f, static_cast<float>(noise_sigma));
    for (int i = 0; i < w * h; ++i) {
        float nval = noise_sigma > 0 ? nd(rng) : 0.0f;
        img.bgra[i * 4 + 0] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 0] + bright_add + nval, 0.0, 255.0));
        img.bgra[i * 4 + 1] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 1] + bright_add + nval, 0.0, 255.0));
        img.bgra[i * 4 + 2] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 2] + bright_add + nval, 0.0, 255.0));
        img.bgra[i * 4 + 3] = 255;
    }
    return img;
}

static Img make_bokeh_portrait(int w, int h) {
    // Soft blurry background + crisp central subject!
    Img bg = make_synthetic_scene(w, h, 6.0);
    Img sharp = make_synthetic_scene(w, h, 0.0);
    for (int y = h / 3; y < 2 * h / 3; ++y) {
        for (int x = w / 3; x < 2 * w / 3; ++x) {
            size_t i = (static_cast<size_t>(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c) bg.bgra[i + c] = sharp.bgra[i + c];
        }
    }
    return bg;
}

int main() {
    // 1. JSON + thinking model extraction tests
    {
        std::string resp = R"({"choices":[{"message":{"reasoning_content":"lide NOTEXT","content":"<think>Maybe lide or NOTEXT? Wait no, there is a receipt with clear Czech text!</think>\n```json\n{\"has_text\": true, \"category\": \"účtenka\", \"quality\": 8, \"blurry\": false, \"confidence\": 94, \"reason\": \"Čitelná účtenka\"}\n```"}}]})";
        std::string content, err;
        assert(extract_chat_content(resp, content, &err));
        auto cats = default_categories();
        auto cls = parse_classify_reply(content, cats);
        assert(cls.ok);
        assert(cls.has_text == true);
        assert(cls.category == "dokumenty"); // Czech synonym 'účtenka' mapped!
        assert(cls.quality == 8);
        assert(cls.confidence == 94);
        assert(cls.reason == "Čitelná účtenka");
        std::puts("[OK] JSON + <think> + Czech diacritics + synonym classification");
    }

    // 2. Test /v1/models parsing & vision model detection
    {
        std::string models_json = R"({"data":[{"id":"qwen2.5-coder-7b"},{"id":"qwen2.5-vl-7b-instruct"},{"id":"gemma-3-12b-it"}]})";
        auto ids = extract_model_ids(models_json);
        assert(ids.size() == 3);
        assert(!looks_like_vision_model(ids[0]));
        assert(looks_like_vision_model(ids[1]));
        assert(looks_like_vision_model(ids[2]));
        std::puts("[OK] Model list parsing + vision heuristic");
    }

    // 3. Test custom filter & blur verify & exposure verify & pair verify & best pick
    {
        auto fr = parse_filter_reply(R"({"match": true, "confidence": 0.91, "reason": "Na fotce je pes"})");
        assert(fr.ok && fr.match && fr.confidence == 91);
        auto br = parse_blur_reply(R"({"is_blurry": false, "kind": "bokeh_zamerne", "confidence": 88, "reason": "Rozostřené pozadí, motiv ostrý"})");
        assert(br.ok && !br.is_blurry && br.confidence == 88);
        auto er = parse_exposure_reply(R"({"is_bad": false, "kind": "zamerne_svetle", "confidence": 85, "reason": "Zasněžená krajina"})");
        assert(er.ok && !er.is_bad && er.confidence == 85);
        auto pr = parse_pair_reply(R"({"same_scene": true, "near_duplicate": true, "better": 2, "confidence": 92, "reason": "Druhá fotka má otevřené oči"})");
        assert(pr.ok && pr.near_duplicate && pr.better_index == 2);
        auto bp = parse_best_pick_reply(R"({"best": 3, "confidence": 87, "reason": "Nejostřejší snímek"})", 4);
        assert(bp.ok && bp.best_index == 2);
        std::puts("[OK] All AI reply parsers");
    }

    // 4. Test UTF-8 <-> UTF-16 roundtrip with Czech diacritics
    {
        std::string cz = "Příliš žluťoučký kůň úpěl ďábelské ódy";
        assert(wide_to_utf8(utf8_to_wide(cz)) == cz);
        assert(sanitize_folder_name("Účtenky / Daně 2026") == "uctenky_dane_2026");
        std::puts("[OK] UTF-8/UTF-16 Czech roundtrip + folder sanitization");
    }

    // 5. Test perceptual hashing & similarity (exact, bright-edited, cropped, different)
    {
        Img base = make_synthetic_scene(320, 240);
        Img bright = make_synthetic_scene(320, 240, 0.0, 0.0, 25.0);
        Img cropped = make_synthetic_scene(320, 240, 0.0, 0.0, 0.0, true);
        Img diff = make_synthetic_scene(320, 240, 0.0, 0.0, 0.0, false, true);
        Img flat; flat.w = 200; flat.h = 200; flat.bgra.assign(200 * 200 * 4, 200);

        auto s_base = compute_signature(base);
        auto s_bright = compute_signature(bright);
        auto s_crop = compute_signature(cropped);
        auto s_diff = compute_signature(diff);
        auto s_flat = compute_signature(flat);

        auto r_bright = compare_signatures(s_base, s_bright, Sensitivity::Balanced);
        auto r_crop = compare_signatures(s_base, s_crop, Sensitivity::Balanced);
        auto r_diff = compare_signatures(s_base, s_diff, Sensitivity::Balanced);
        auto r_flat = compare_signatures(s_flat, s_flat, Sensitivity::Balanced);

        std::printf("  sim(base,bright): match=%d score=%d ph=%d dh=%d col=%.1f\n", r_bright.is_match, r_bright.score, r_bright.phash_dist, r_bright.dhash_dist, r_bright.color_diff);
        std::printf("  sim(base,crop):   match=%d border=%d score=%d ph=%d dh=%d crop=%d col=%.1f\n", r_crop.is_match, r_crop.borderline, r_crop.score, r_crop.phash_dist, r_crop.dhash_dist, r_crop.crop_dist, r_crop.color_diff);
        std::printf("  sim(base,diff):   match=%d score=%d ph=%d dh=%d col=%.1f\n", r_diff.is_match, r_diff.score, r_diff.phash_dist, r_diff.dhash_dist, r_diff.color_diff);

        assert(r_bright.is_match && r_bright.score >= 80);
        assert(!r_diff.is_match);
        assert(s_flat.is_flat && !r_flat.is_match);
        std::puts("[OK] Perceptual hash similarity + flat guard");
    }

    // 6. Test sharpness: sharp vs blurred vs noisy-blurred vs bokeh vs sharp stripes vs motion blur
    {
        Img sharp = make_synthetic_scene(640, 480, 0.0);
        Img blurry = make_synthetic_scene(640, 480, 5.0);
        Img noisy_blur = make_synthetic_scene(640, 480, 5.0, 12.0);
        Img bokeh = make_bokeh_portrait(640, 480);
        Img stripes = make_synthetic_scene(640, 480, 0.0, 0.0, 0.0, false, true);
        Img mblur = make_synthetic_scene(640, 480, 0.0, 0.0, 0.0, false, false, 14.0);

        auto sh = analyze_sharpness(sharp, Sensitivity::Balanced);
        auto bl = analyze_sharpness(blurry, Sensitivity::Balanced);
        auto nb = analyze_sharpness(noisy_blur, Sensitivity::Balanced);
        auto bk = analyze_sharpness(bokeh, Sensitivity::Balanced);
        auto st = analyze_sharpness(stripes, Sensitivity::Balanced);
        auto mb = analyze_sharpness(mblur, Sensitivity::Balanced);

        std::printf("  sharp:      score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", sh.score, sh.subject_score, sh.noise_est, sh.motion_coherence, sh.angle_conc, sh.is_blurry, sh.is_motion_blur);
        std::printf("  blurry:     score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", bl.score, bl.subject_score, bl.noise_est, bl.motion_coherence, bl.angle_conc, bl.is_blurry, bl.is_motion_blur);
        std::printf("  noisy_blur: score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", nb.score, nb.subject_score, nb.noise_est, nb.motion_coherence, nb.angle_conc, nb.is_blurry, nb.is_motion_blur);
        std::printf("  bokeh:      score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", bk.score, bk.subject_score, bk.noise_est, bk.motion_coherence, bk.angle_conc, bk.is_blurry, bk.is_motion_blur);
        std::printf("  stripes:    score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", st.score, st.subject_score, st.noise_est, st.motion_coherence, st.angle_conc, st.is_blurry, st.is_motion_blur);
        std::printf("  motionblur: score=%.1f subj=%.1f noise=%.1f coh=%.2f ang=%.2f blur=%d mb=%d\n", mb.score, mb.subject_score, mb.noise_est, mb.motion_coherence, mb.angle_conc, mb.is_blurry, mb.is_motion_blur);

        assert(!sh.is_blurry && !sh.is_motion_blur);
        assert(bl.is_blurry);
        assert(nb.is_blurry); // High-ISO noise must NOT fool sharpness!
        assert(!bk.is_blurry); // Sharp subject with bokeh background must pass!
        assert(!st.is_blurry && !st.is_motion_blur); // Sharp blinds/architecture must NOT trigger motion blur!
        assert(mb.is_motion_blur || mb.is_blurry);
        std::puts("[OK] Sharpness, noise resilience, bokeh, sharp-stripes, and motion blur");
    }

    // 7. Test exposure: ok vs over vs under
    {
        Img ok = make_synthetic_scene(320, 240);
        Img over = make_synthetic_scene(320, 240, 2.0, 0.0, 175.0);
        Img under = make_synthetic_scene(320, 240, 2.0, 0.0, -140.0);
        auto e_ok = analyze_exposure(ok, nullptr, Sensitivity::Balanced);
        auto e_over = analyze_exposure(over, nullptr, Sensitivity::Balanced);
        auto e_under = analyze_exposure(under, nullptr, Sensitivity::Balanced);
        assert(e_ok.kind == ExposureKind::Ok);
        assert(e_over.kind == ExposureKind::Overexposed);
        assert(e_under.kind == ExposureKind::Underexposed);
        std::puts("[OK] Exposure histogram classification");
    }

    // 8. Test DisjointSet + fast NCC
    {
        DisjointSet ds(5);
        ds.unite(0, 1);
        ds.unite(1, 2);
        assert(ds.find(0) == ds.find(2));
        assert(ds.find(0) != ds.find(3));

        Img a = make_synthetic_scene(320, 240);
        Img b = make_synthetic_scene(320, 240, 0.0, 0.0, 0.0, true);
        std::array<float, 64 * 64> ga, gb;
        build_gray64(a, ga);
        build_gray64(b, gb);
        int sh = 0;
        double r = match_gray64(ga.data(), gb.data(), 10, 10, &sh);
        std::printf("  ncc(base,shifted): r=%.3f shift=%d\n", r, sh);
        assert(r > 0.85);
        std::puts("[OK] DisjointSet + coarse-to-fine NCC");
    }

    // 9. Test macro focus-stacking vs panorama pan vs camera-shake duplicate
    {
        // A. Real 3-shot focus stack (same framing, top/mid/bottom sharp in different shots)
        std::array<double, 16> f0{}, f1{}, f2{};
        for (int i = 0; i < 16; ++i) { f0[i] = 10.0; f1[i] = 10.0; f2[i] = 10.0; }
        f0[0] = f0[1] = f0[2] = f0[3] = 220.0;     // top sharp
        f1[4] = f1[5] = f1[6] = f1[7] = 220.0;     // middle sharp
        f2[8] = f2[9] = f2[10] = f2[11] = 220.0;   // bottom sharp
        double ratio = 0.0; int winners = 0;
        assert(is_focus_stack_cluster({f0, f1, f2}, Sensitivity::Balanced, &ratio, &winners));
        assert(winners == 3 && ratio > 5.0);

        // B. Sharp + globally shaken duplicate (only shot 0 wins -> NOT a focus stack)
        std::array<double, 16> g_sharp{}, g_shake{};
        for (int i = 0; i < 16; ++i) { g_sharp[i] = 180.0; g_shake[i] = 35.0; }
        int w2 = 0;
        assert(!is_focus_stack_cluster({g_sharp, g_shake}, Sensitivity::Balanced, nullptr, &w2));
        assert(w2 <= 1);

        // C. Identical framing with small focus breathing passes is_macro_same_framing
        Img base = make_synthetic_scene(320, 240);
        Img same_soft = make_synthetic_scene(320, 240, 2.0);
        std::array<float, 64 * 64> gb0, gb1;
        build_gray64(base, gb0);
        build_gray64(same_soft, gb1);
        auto m0 = 120.0, m1 = 120.0;
        double ncc_ok = 0.0; int sh_ok = 0;
        assert(is_macro_same_framing(gb0.data(), gb1.data(), m0, m1, 320.0/240.0, 320.0/240.0, Sensitivity::Balanced, &ncc_ok, &sh_ok));
        std::printf("  macro_same: ncc=%.3f shift=%d\n", ncc_ok, sh_ok);

        // D. Panorama pan (horizontal shift ~20% of frame) MUST be rejected as macro
        Img pano_b = base;
        int pan_dx = base.w / 5;
        for (int y = 0; y < base.h; ++y) {
            for (int x = 0; x < base.w; ++x) {
                int sx = (x + pan_dx) % base.w;
                for (int c = 0; c < 4; ++c) {
                    pano_b.bgra[(y * base.w + x) * 4 + c] = base.bgra[(y * base.w + sx) * 4 + c];
                }
            }
        }
        std::array<float, 64 * 64> gp;
        build_gray64(pano_b, gp);
        assert(!is_macro_same_framing(gb0.data(), gp.data(), m0, m0, 320.0/240.0, 320.0/240.0, Sensitivity::Balanced));

        // E. Exposure bracket (large brightness jump) MUST be rejected as macro
        assert(!is_macro_same_framing(gb0.data(), gb1.data(), 100.0, 145.0, 320.0/240.0, 320.0/240.0, Sensitivity::Balanced));

        std::puts("[OK] Macro focus-stack cluster vs panorama pan vs camera shake vs HDR");
    }

    // 10. Test multi-scale blur, smeared grass motion blur, EXIF slow-shutter prior, and focus crop
    {
        auto make_grass = [](int w, int h, int smear_px) -> Img {
            Img img;
            img.w = w; img.h = h;
            img.bgra.resize(static_cast<size_t>(w) * h * 4);
            std::vector<float> buf(static_cast<size_t>(w) * h * 3);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    size_t i = (static_cast<size_t>(y) * w + x) * 3;
                    buf[i + 0] = 20.0f; buf[i + 1] = 48.0f; buf[i + 2] = 22.0f;
                }
            }
            // Crisp overlapping multi-angle blades (high contrast like sunlit grass)
            std::mt19937 rng(12345);
            std::uniform_int_distribution<int> ux(0, w - 1);
            std::uniform_int_distribution<int> uy(0, h - 1);
            std::uniform_int_distribution<int> ulen(35, 110);
            std::uniform_int_distribution<int> uang(-35, 35);
            std::uniform_int_distribution<int> ub(100, 240);
            for (int k = 0; k < 2400; ++k) {
                float sx = static_cast<float>(ux(rng));
                float sy = static_cast<float>(uy(rng));
                float len = static_cast<float>(ulen(rng));
                float ang = (uang(rng) * 3.1415926f) / 180.0f;
                float dx = std::sin(ang), dy = -std::cos(ang);
                float g = static_cast<float>(ub(rng));
                float r = g * 0.62f;
                float b = g * 0.25f;
                for (float t = 0.0f; t < len; t += 0.8f) {
                    int px = static_cast<int>(sx + dx * t);
                    int py = static_cast<int>(sy + dy * t);
                    if (px < 1 || px >= w - 1 || py < 1 || py >= h - 1) continue;
                    for (int ox = 0; ox <= 1; ++ox) {
                        size_t i = (static_cast<size_t>(py) * w + (px + ox)) * 3;
                        buf[i + 0] = b; buf[i + 1] = g; buf[i + 2] = r;
                    }
                }
            }
            if (smear_px > 0) {
                std::vector<float> tmp(buf.size(), 0.0f);
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        float sb = 0, sg = 0, sr = 0;
                        int cnt = 0;
                        for (int k = -smear_px; k <= smear_px; ++k) {
                            int xx = std::clamp(x + k, 0, w - 1);
                            size_t i = (static_cast<size_t>(y) * w + xx) * 3;
                            sb += buf[i]; sg += buf[i + 1]; sr += buf[i + 2];
                            ++cnt;
                        }
                        size_t o = (static_cast<size_t>(y) * w + x) * 3;
                        tmp[o] = sb / cnt; tmp[o + 1] = sg / cnt; tmp[o + 2] = sr / cnt;
                    }
                }
                buf.swap(tmp);
            }
            for (int i = 0; i < w * h; ++i) {
                img.bgra[i * 4 + 0] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 0], 0.0f, 255.0f));
                img.bgra[i * 4 + 1] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 1], 0.0f, 255.0f));
                img.bgra[i * 4 + 2] = static_cast<uint8_t>(std::clamp(buf[i * 3 + 2], 0.0f, 255.0f));
                img.bgra[i * 4 + 3] = 255;
            }
            return img;
        };

        Img grass_sharp = make_grass(960, 640, 0);
        Img grass_smear = make_grass(960, 640, 10);
        Img blinds = make_synthetic_scene(960, 640, 0.0, 0.0, 0.0, false, true);

        auto gs = analyze_sharpness(grass_sharp, Sensitivity::Balanced);
        auto gm = analyze_sharpness(grass_smear, Sensitivity::Balanced);
        auto bl = analyze_sharpness(blinds, Sensitivity::Balanced);

        std::printf("  grass_sharp: score=%.1f h=%.1f ratio=%.2f coh=%.2f ang=%.2f blur=%d mb=%d bord=%d\n",
                    gs.score, gs.score_half, gs.scale_ratio, gs.motion_coherence, gs.angle_conc, gs.is_blurry, gs.is_motion_blur, gs.is_borderline);
        std::printf("  grass_smear: score=%.1f h=%.1f ratio=%.2f coh=%.2f ang=%.2f blur=%d mb=%d bord=%d\n",
                    gm.score, gm.score_half, gm.scale_ratio, gm.motion_coherence, gm.angle_conc, gm.is_blurry, gm.is_motion_blur, gm.is_borderline);
        std::printf("  blinds960:   score=%.1f h=%.1f ratio=%.2f coh=%.2f ang=%.2f blur=%d mb=%d bord=%d\n",
                    bl.score, bl.score_half, bl.scale_ratio, bl.motion_coherence, bl.angle_conc, bl.is_blurry, bl.is_motion_blur, bl.is_borderline);

        assert(!gs.is_blurry && !gs.is_motion_blur);
        assert(gm.is_motion_blur || gm.is_blurry);
        assert(!bl.is_blurry && !bl.is_motion_blur);

        // EXIF slow-shutter soft prior: 50mm lens, 1/30s (0.033s > 1/75s = 0.0133s) without flash
        ExifInfo slow_no_flash;
        slow_no_flash.has_focal_length = true; slow_no_flash.focal_length = 50.0;
        slow_no_flash.has_exposure_time = true; slow_no_flash.exposure_time = 1.0 / 30.0;
        slow_no_flash.has_flash = true; slow_no_flash.flash_fired = false;

        ExifInfo slow_with_flash = slow_no_flash;
        slow_with_flash.flash_fired = true;

        ExifInfo fast_exif = slow_no_flash;
        fast_exif.exposure_time = 1.0 / 250.0;

        Img mild_soft = make_synthetic_scene(960, 640, 2.0);
        auto ms_fast = analyze_sharpness(mild_soft, Sensitivity::Balanced, &fast_exif);
        auto ms_slow = analyze_sharpness(mild_soft, Sensitivity::Balanced, &slow_no_flash);
        auto ms_flash = analyze_sharpness(mild_soft, Sensitivity::Balanced, &slow_with_flash);
        assert(!ms_fast.slow_shutter_risk);
        assert(ms_slow.slow_shutter_risk && (ms_slow.is_borderline || ms_slow.is_blurry));
        assert(!ms_flash.slow_shutter_risk);

        // Focus crop extraction finds the sharp subject in a bokeh scene
        Img bokeh = make_bokeh_portrait(800, 600);
        Img crop = extract_focus_crop(bokeh, 512);
        assert(crop.valid() && crop.w == 512 && crop.h == 512);
        double cx = 0, cy = 0;
        find_focus_crop_center(bokeh, cx, cy);
        assert(cx > 0.25 && cx < 0.75 && cy > 0.25 && cy < 0.75);

        std::puts("[OK] Multi-scale sharpness, smeared grass, EXIF slow-shutter prior, and focus crop");
    }

    // 11. Test keypoint FAST+BRIEF+RANSAC translation: panorama vs unrelated vs moved-subject burst
    {
        // Build a wide textured world canvas so shifting the viewport yields realistic parallax-free panorama frames
        auto render_world = [](int world_w, int world_h, uint32_t seed) -> Img {
            Img w;
            w.w = world_w; w.h = world_h;
            w.bgra.resize(static_cast<size_t>(world_w) * world_h * 4);
            std::mt19937 rng(seed);
            std::uniform_int_distribution<int> ux(10, world_w - 40);
            std::uniform_int_distribution<int> uy(10, world_h - 40);
            std::uniform_int_distribution<int> us(10, 38);
            std::uniform_int_distribution<int> uc(20, 240);

            for (int y = 0; y < world_h; ++y) {
                for (int x = 0; x < world_w; ++x) {
                    size_t i = (static_cast<size_t>(y) * world_w + x) * 4;
                    w.bgra[i + 0] = static_cast<uint8_t>(40 + (y * 120) / world_h);
                    w.bgra[i + 1] = static_cast<uint8_t>(60 + (y * 90) / world_h);
                    w.bgra[i + 2] = static_cast<uint8_t>(80 + (x * 70) / world_w);
                    w.bgra[i + 3] = 255;
                }
            }
            for (int k = 0; k < 220; ++k) {
                int x0 = ux(rng), y0 = uy(rng), sw = us(rng), sh = us(rng);
                uint8_t b = static_cast<uint8_t>(uc(rng));
                uint8_t g = static_cast<uint8_t>(uc(rng));
                uint8_t r = static_cast<uint8_t>(uc(rng));
                for (int y = y0; y < std::min(world_h, y0 + sh); ++y) {
                    for (int x = x0; x < std::min(world_w, x0 + sw); ++x) {
                        size_t i = (static_cast<size_t>(y) * world_w + x) * 4;
                        w.bgra[i + 0] = b; w.bgra[i + 1] = g; w.bgra[i + 2] = r; w.bgra[i + 3] = 255;
                    }
                }
            }
            return w;
        };

        auto crop_view = [](const Img& world, int ox, int oy, int cw, int ch) -> Img {
            Img out;
            out.w = cw; out.h = ch;
            out.bgra.resize(static_cast<size_t>(cw) * ch * 4);
            for (int y = 0; y < ch; ++y) {
                for (int x = 0; x < cw; ++x) {
                    size_t si = (static_cast<size_t>(oy + y) * world.w + (ox + x)) * 4;
                    size_t di = (static_cast<size_t>(y) * cw + x) * 4;
                    for (int c = 0; c < 4; ++c) out.bgra[di + c] = world.bgra[si + c];
                }
            }
            return out;
        };

        Img world1 = render_world(1200, 600, 777);
        Img world2 = render_world(1200, 600, 999);
        Img p1 = crop_view(world1, 100, 60, 640, 480);
        Img p2 = crop_view(world1, 290, 60, 640, 480); // horizontal pan (+190 px = ~30% shift)
        Img unrelated = crop_view(world2, 100, 60, 640, 480);

        std::array<float, 64 * 64> g1, g2, gu;
        build_gray64(p1, g1);
        build_gray64(p2, g2);
        build_gray64(unrelated, gu);

        FeatureSet f1 = extract_features(p1, 320, 220);
        FeatureSet f2 = extract_features(p2, 320, 220);
        FeatureSet fu = extract_features(unrelated, 320, 220);

        RansacTranslation tr_pano;
        int sh_pano = 0;
        bool ok_pano = is_panorama_pair(g1.data(), g2.data(), &f1, &f2, &sh_pano, &tr_pano);
        std::printf("  pano(true):      ok=%d matches=%d inliers=%d ratio=%.2f dx=%.1f dy=%.1f shift=%.2f purity=%.2f\n",
                    ok_pano, tr_pano.matches, tr_pano.inliers, tr_pano.inlier_ratio, tr_pano.dx, tr_pano.dy, tr_pano.shift_frac, tr_pano.axis_purity);
        assert(ok_pano && tr_pano.inliers >= 10 && tr_pano.dx < -40.0f && tr_pano.axis_purity > 0.90f);

        RansacTranslation tr_bad;
        bool ok_bad = is_panorama_pair(g1.data(), gu.data(), &f1, &fu, nullptr, &tr_bad);
        std::printf("  pano(unrelated): ok=%d matches=%d inliers=%d ratio=%.2f\n",
                    ok_bad, tr_bad.matches, tr_bad.inliers, tr_bad.inlier_ratio);
        assert(!ok_bad);

        // Moved subject on static background (caterpillar burst)
        Img burst_a = p1;
        Img burst_b = p1;
        // Paint a large bright moving subject in two different positions
        auto draw_box = [](Img& im, int bx, int by, int bw, int bh, uint8_t b, uint8_t g, uint8_t r) {
            for (int y = by; y < std::min(im.h, by + bh); ++y) {
                for (int x = bx; x < std::min(im.w, bx + bw); ++x) {
                    size_t i = (static_cast<size_t>(y) * im.w + x) * 4;
                    im.bgra[i + 0] = b; im.bgra[i + 1] = g; im.bgra[i + 2] = r;
                }
            }
        };
        draw_box(burst_a, 140, 180, 160, 120, 20, 220, 240);
        draw_box(burst_b, 320, 200, 160, 120, 20, 220, 240);
        FeatureSet fa = extract_features(burst_a, 320, 220);
        FeatureSet fb = extract_features(burst_b, 320, 220);
        RansacTranslation tr_burst = estimate_translation(fa, fb, 6.0f);
        auto sim_no_kp = compare_signatures(compute_signature(burst_a), compute_signature(burst_b), Sensitivity::Balanced);
        auto sim_kp = compare_signatures(compute_signature(burst_a), compute_signature(burst_b), Sensitivity::Balanced, tr_burst.inliers);
        std::printf("  burst(moved):    inliers=%d shift=%.3f score_no_kp=%d score_kp=%d match_kp=%d\n",
                    tr_burst.inliers, tr_burst.shift_frac, sim_no_kp.score, sim_kp.score, sim_kp.is_match);
        assert(tr_burst.ok && tr_burst.inliers >= 20 && tr_burst.shift_frac < 0.05f);
        assert(sim_kp.is_match && sim_kp.score >= sim_no_kp.score);

        std::puts("[OK] Keypoint RANSAC panorama (true vs unrelated) + moved-subject burst similarity");
    }

    // 12. Test EXIF-aware HDR bracketing & macro 6-shot focus stack rules
    {
        bool used_exif = false;
        std::string detail;

        // A. Real EV bracket (-2, 0, +2) at matching 24mm f/8
        ExifInfo e0{false, 0, true, 1.0/400, true, 8.0, true, 100, true, -2.0, true, 24.0, true, false};
        ExifInfo e1{false, 0, true, 1.0/100, true, 8.0, true, 100, true,  0.0, true, 24.0, true, false};
        ExifInfo e2{false, 0, true, 1.0/25,  true, 8.0, true, 100, true, +2.0, true, 24.0, true, false};
        assert(is_hdr_bracket_series({80, 120, 160}, {e0, e1, e2}, &used_exif, &detail) && used_exif);

        // B. Manual shutter bracket (EV bias all 0, shutter ratio 4x)
        ExifInfo m0 = e0; m0.exposure_bias = 0.0;
        ExifInfo m1 = e1; m1.exposure_bias = 0.0;
        ExifInfo m2 = e2; m2.exposure_bias = 0.0;
        assert(is_hdr_bracket_series({80, 120, 160}, {m0, m1, m2}, &used_exif, &detail) && used_exif);

        // C. Focal length mismatch -> REJECT
        ExifInfo fl_bad = e2; fl_bad.focal_length = 50.0;
        assert(!is_hdr_bracket_series({80, 120, 160}, {e0, e1, fl_bad}, &used_exif, &detail) && used_exif);

        // D. Aperture mismatch -> REJECT
        ExifInfo fn_bad = e2; fn_bad.fnumber = 2.8;
        assert(!is_hdr_bracket_series({80, 120, 160}, {e0, e1, fn_bad}, &used_exif, &detail) && used_exif);

        // E. Constant EXIF exposure despite brightness shift (passing cloud) -> REJECT
        assert(!is_hdr_bracket_series({70, 120, 175}, {e1, e1, e1}, &used_exif, &detail) && used_exif);

        // F. Tiny EV drift (-0.3, 0, +0.3) and small shutter ratio (1.25x) -> REJECT
        ExifInfo d0 = e1; d0.exposure_bias = -0.3; d0.exposure_time = 1.0/125;
        ExifInfo d2 = e1; d2.exposure_bias = +0.3; d2.exposure_time = 1.0/80;
        assert(!is_hdr_bracket_series({80, 120, 160}, {d0, e1, d2}, &used_exif, &detail) && used_exif);

        // G. Missing EXIF fallback: strict luminance spread >= 32 and step >= 14
        ExifInfo empty_exif;
        assert(is_hdr_bracket_series({60, 100, 145}, {empty_exif, empty_exif, empty_exif}, &used_exif, &detail) && !used_exif);
        assert(!is_hdr_bracket_series({90, 100, 130}, {empty_exif, empty_exif, empty_exif}, &used_exif, &detail) && !used_exif);

        // H. 6-shot macro focus-stack cluster with >= 2 distinct focus planes
        std::vector<std::array<double, 16>> stack6(6);
        for (int s = 0; s < 6; ++s) {
            stack6[s].fill(12.0);
            int row = s / 2; // 3 distinct focal planes across 6 shots
            for (int c = 0; c < 4; ++c) stack6[s][row * 4 + c] = 200.0;
        }
        int winners = 0;
        assert(is_focus_stack_cluster(stack6, Sensitivity::Balanced, nullptr, &winners) && winners >= 2);
        std::puts("[OK] EXIF-aware HDR bracketing + 6-shot macro cluster rules");
    }

    // 13. Test dual-crop English blur prompt + English/Czech reply parsing
    {
        std::string p_dual = make_blur_verify_prompt(31.5, true, true, true);
        assert(p_dual.find("Image 1") != std::string::npos);
        assert(p_dual.find("Image 2") != std::string::npos);
        assert(p_dual.find("512x512") != std::string::npos);
        assert(p_dual.find("motion_blur") != std::string::npos);
        assert(p_dual.find("EXIF indicates a slow shutter") != std::string::npos);

        auto br_en = parse_blur_reply(R"({"is_blurry": true, "kind": "motion_blur", "confidence": 93, "reason": "Horizontal camera shake on subject"})");
        assert(br_en.ok && br_en.is_blurry && br_en.kind == "motion_blur" && br_en.confidence == 93);
        auto er_en = parse_exposure_reply(R"({"is_bad": true, "kind": "underexposed", "confidence": 89, "reason": "Shadow detail crushed"})");
        assert(er_en.ok && er_en.is_bad && er_en.kind == "underexposed" && er_en.confidence == 89);
        std::puts("[OK] Dual-crop English blur prompt and parsers");
    }

    std::puts("\nALL TESTS PASSED!");
    return 0;
}

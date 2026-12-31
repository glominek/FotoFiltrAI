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

    std::puts("\nALL TESTS PASSED!");
    return 0;
}

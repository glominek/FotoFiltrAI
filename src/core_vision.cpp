#include "core_vision.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ff {

namespace {

inline float luma_px(const uint8_t* p) {
    // BGRA -> BT.601 luminance
    return 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
}

inline int popcnt64(uint64_t x) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcountll(x);
#else
    int c = 0;
    while (x) { x &= (x - 1); ++c; }
    return c;
#endif
}

// Compute box-averaged grayscale grid of size gw x gh over sub-rect [rx0..rx1, ry0..ry1).
void box_gray_rect(const Img& img, int rx0, int ry0, int rx1, int ry1, int gw, int gh, float* out) {
    int rw = rx1 - rx0;
    int rh = ry1 - ry0;
    if (rw <= 0 || rh <= 0) { std::fill(out, out + gw * gh, 0.0f); return; }
    for (int gy = 0; gy < gh; ++gy) {
        int y0 = ry0 + (gy * rh) / gh;
        int y1 = ry0 + ((gy + 1) * rh) / gh;
        if (y1 <= y0) y1 = std::min(ry1, y0 + 1);
        for (int gx = 0; gx < gw; ++gx) {
            int x0 = rx0 + (gx * rw) / gw;
            int x1 = rx0 + ((gx + 1) * rw) / gw;
            if (x1 <= x0) x1 = std::min(rx1, x0 + 1);
            double sum = 0.0;
            int cnt = 0;
            for (int y = y0; y < y1; ++y) {
                const uint8_t* row = img.bgra.data() + static_cast<size_t>(y) * img.w * 4;
                for (int x = x0; x < x1; ++x) {
                    sum += luma_px(row + x * 4);
                    ++cnt;
                }
            }
            out[gy * gw + gx] = cnt ? static_cast<float>(sum / cnt) : 0.0f;
        }
    }
}

uint64_t dhash_from_rect(const Img& img, int rx0, int ry0, int rx1, int ry1) {
    float g[8 * 9];
    box_gray_rect(img, rx0, ry0, rx1, ry1, 9, 8, g);
    uint64_t bits = 0;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            bits = (bits << 1) | (g[y * 9 + x] > g[y * 9 + x + 1] ? 1ULL : 0ULL);
        }
    }
    return bits;
}

uint64_t phash_32x32(const Img& img) {
    static const double kPi = 3.14159265358979323846;
    static bool init = false;
    static double cos_tab[8][32];
    if (!init) {
        for (int u = 0; u < 8; ++u) {
            for (int x = 0; x < 32; ++x) {
                cos_tab[u][x] = std::cos(((2.0 * x + 1.0) * u * kPi) / 64.0);
            }
        }
        init = true;
    }

    float g[32 * 32];
    box_gray_rect(img, 0, 0, img.w, img.h, 32, 32, g);

    // Separable 2D DCT for top-left 8x8 block only (very fast!)
    double row_dct[32][8];
    for (int y = 0; y < 32; ++y) {
        for (int u = 0; u < 8; ++u) {
            double s = 0.0;
            for (int x = 0; x < 32; ++x) s += g[y * 32 + x] * cos_tab[u][x];
            row_dct[y][u] = s;
        }
    }
    double ac[63];
    double all[64];
    int ac_idx = 0;
    for (int v = 0; v < 8; ++v) {
        for (int u = 0; u < 8; ++u) {
            double s = 0.0;
            for (int y = 0; y < 32; ++y) s += row_dct[y][u] * cos_tab[v][y];
            all[v * 8 + u] = s;
            if (u != 0 || v != 0) ac[ac_idx++] = s;
        }
    }
    double tmp[63];
    std::copy(ac, ac + 63, tmp);
    std::nth_element(tmp, tmp + 31, tmp + 63);
    double med = tmp[31];

    uint64_t bits = 0;
    for (int i = 0; i < 64; ++i) {
        // bit 0 (DC) always 0 for brightness invariance
        bits = (bits << 1) | ((i > 0 && all[i] > med) ? 1ULL : 0ULL);
    }
    return bits;
}

double percentile_from_sorted(const std::vector<double>& v, double p) {
    if (v.empty()) return 0.0;
    double idx = p * (v.size() - 1);
    size_t i0 = static_cast<size_t>(std::floor(idx));
    size_t i1 = std::min(i0 + 1, v.size() - 1);
    double frac = idx - i0;
    return v[i0] * (1.0 - frac) + v[i1] * frac;
}

// Compute 32x32 downsampled grid from 64x64 grid
void downsample_64_to_32(const float* in64, float* out32) {
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            out32[y * 32 + x] = 0.25f * (
                in64[(y * 2) * 64 + (x * 2)] +
                in64[(y * 2) * 64 + (x * 2 + 1)] +
                in64[(y * 2 + 1) * 64 + (x * 2)] +
                in64[(y * 2 + 1) * 64 + (x * 2 + 1)]);
        }
    }
}

double ncc_at(const float* a, const float* b, int size, int dx, int dy) {
    int y0 = dy > 0 ? dy : 0;
    int y1 = size + (dy < 0 ? dy : 0);
    int x0 = dx > 0 ? dx : 0;
    int x1 = size + (dx < 0 ? dx : 0);
    int c = 0;
    double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
    for (int y = y0; y < y1; ++y) {
        const float* ra = a + y * size;
        const float* rb = b + (y - dy) * size;
        for (int x = x0; x < x1; ++x) {
            double p = ra[x];
            double q = rb[x - dx];
            sa += p; sb += q;
            aa += p * p; bb += q * q; ab += p * q;
            ++c;
        }
    }
    if (c < 16) return -1.0;
    double va = aa - (sa * sa) / c;
    double vb = bb - (sb * sb) / c;
    if (va < 20.0 * c || vb < 20.0 * c) return -1.0;
    return (ab - (sa * sb) / c) / std::sqrt(va * vb);
}

// Downsample image into grayscale float buffer with long side <= target_max
void build_gray_work(const Img& img, int target_max, int& gw, int& gh, std::vector<float>& gray) {
    int mx = std::max(img.w, img.h);
    double scale = (mx > target_max) ? (static_cast<double>(target_max) / mx) : 1.0;
    gw = std::max(1, static_cast<int>(std::round(img.w * scale)));
    gh = std::max(1, static_cast<int>(std::round(img.h * scale)));
    gray.resize(static_cast<size_t>(gw) * gh);
    if (gw == img.w && gh == img.h) {
        for (int y = 0; y < gh; ++y) {
            const uint8_t* row = img.bgra.data() + static_cast<size_t>(y) * img.w * 4;
            for (int x = 0; x < gw; ++x) gray[static_cast<size_t>(y) * gw + x] = luma_px(row + x * 4);
        }
    } else {
        box_gray_rect(img, 0, 0, img.w, img.h, gw, gh, gray.data());
    }
}

} // namespace

void build_gray64(const Img& img, std::array<float, 64 * 64>& out) {
    if (!img.valid()) { out.fill(0.0f); return; }
    box_gray_rect(img, 0, 0, img.w, img.h, 64, 64, out.data());
}

ImageSig compute_signature(const Img& img) {
    ImageSig s;
    if (!img.valid() || img.w < 16 || img.h < 16) return s;

    s.dhash = dhash_from_rect(img, 0, 0, img.w, img.h);
    s.phash = phash_32x32(img);

    int mx = img.w / 10;
    int my = img.h / 10;
    s.crop_dhash = dhash_from_rect(img, mx, my, img.w - mx, img.h - my);
    s.aspect = static_cast<double>(img.w) / static_cast<double>(img.h);

    // 4x4 color grid + global mean & luma std
    double sum_r = 0, sum_g = 0, sum_b = 0, sum_l = 0, sum_l2 = 0;
    long total_px = 0;
    for (int gy = 0; gy < 4; ++gy) {
        int y0 = (gy * img.h) / 4;
        int y1 = ((gy + 1) * img.h) / 4;
        for (int gx = 0; gx < 4; ++gx) {
            int x0 = (gx * img.w) / 4;
            int x1 = ((gx + 1) * img.w) / 4;
            double b = 0, g = 0, r = 0;
            long c = 0;
            for (int y = y0; y < y1; ++y) {
                const uint8_t* row = img.bgra.data() + static_cast<size_t>(y) * img.w * 4;
                for (int x = x0; x < x1; ++x) {
                    const uint8_t* q = row + x * 4;
                    b += q[0]; g += q[1]; r += q[2];
                    float lum = luma_px(q);
                    sum_l += lum;
                    sum_l2 += lum * lum;
                    ++c;
                }
            }
            int idx = (gy * 4 + gx) * 3;
            if (c > 0) {
                s.color4x4[idx + 0] = static_cast<float>(b / c);
                s.color4x4[idx + 1] = static_cast<float>(g / c);
                s.color4x4[idx + 2] = static_cast<float>(r / c);
                sum_b += b; sum_g += g; sum_r += r; total_px += c;
            }
        }
    }
    if (total_px > 0) {
        s.mean_b = static_cast<float>(sum_b / total_px);
        s.mean_g = static_cast<float>(sum_g / total_px);
        s.mean_r = static_cast<float>(sum_r / total_px);
        double ml = sum_l / total_px;
        double var = std::max(0.0, sum_l2 / total_px - ml * ml);
        s.luma_std = static_cast<float>(std::sqrt(var));
    }
    s.is_flat = (s.luma_std < 8.5f);
    s.valid = true;
    return s;
}

SimilarityResult compare_signatures(const ImageSig& a, const ImageSig& b, Sensitivity sens) {
    SimilarityResult res;
    if (!a.valid || !b.valid || a.is_flat || b.is_flat) return res;

    double aspect_ratio = std::max(a.aspect / b.aspect, b.aspect / a.aspect);
    if (aspect_ratio > 1.25) return res; // clearly different framing/orientation

    res.phash_dist = popcnt64(a.phash ^ b.phash);
    res.dhash_dist = popcnt64(a.dhash ^ b.dhash);
    res.crop_dist  = popcnt64(a.crop_dhash ^ b.crop_dhash);

    // 4x4 color layout MAE (mean absolute difference per channel, 0..255)
    double cdiff = 0.0;
    for (int i = 0; i < 48; ++i) cdiff += std::fabs(a.color4x4[i] - b.color4x4[i]);
    res.color_diff = static_cast<float>(cdiff / 48.0);

    // Global RGB shift (brightness/white-balance robust)
    double gmean = (std::fabs(a.mean_r - b.mean_r) + std::fabs(a.mean_g - b.mean_g) + std::fabs(a.mean_b - b.mean_b)) / 3.0;

    // Composite similarity score (0..100)
    double ph_s = std::max(0.0, 1.0 - res.phash_dist / 24.0);
    double dh_s = std::max(0.0, 1.0 - std::min(res.dhash_dist, res.crop_dist) / 24.0);
    double cl_s = std::max(0.0, 1.0 - res.color_diff / 60.0);
    double score_d = (ph_s * 0.45 + dh_s * 0.35 + cl_s * 0.20) * 100.0;
    if (aspect_ratio > 1.08) score_d *= 0.90;
    if (gmean > 45.0) score_d *= 0.85;
    res.score = static_cast<int>(std::round(std::clamp(score_d, 0.0, 100.0)));

    // Thresholds tuned by sensitivity
    int max_ph = 12, max_dh = 13, min_score = 68, border_score = 52;
    float max_col = 34.0f;
    if (sens == Sensitivity::Strict) {
        max_ph = 8; max_dh = 8; max_col = 22.0f; min_score = 78; border_score = 64;
    } else if (sens == Sensitivity::Aggressive) {
        max_ph = 16; max_dh = 16; max_col = 42.0f; min_score = 60; border_score = 46;
    }

    bool strong_same = (res.phash_dist <= max_ph && res.dhash_dist <= max_dh && res.color_diff <= max_col && aspect_ratio <= 1.08);
    bool crop_same   = (res.phash_dist <= max_ph + 2 && res.crop_dist <= max_dh - 1 && res.color_diff <= max_col + 6.0f && aspect_ratio <= 1.18);
    bool score_match = (res.score >= min_score && res.phash_dist <= max_ph + 3 && res.color_diff <= max_col + 8.0f);

    if (strong_same || crop_same || score_match) {
        res.is_match = true;
    } else if (res.score >= border_score && res.phash_dist <= max_ph + 6 && res.color_diff <= 48.0f) {
        res.borderline = true;
    }
    return res;
}

SharpnessResult analyze_sharpness(const Img& img, Sensitivity sens) {
    SharpnessResult out;
    if (!img.valid() || img.w < 48 || img.h < 48) return out;

    // Standardize to <= 960px long side so scores are comparable across camera resolutions
    int gw = 0, gh = 0;
    std::vector<float> g;
    build_gray_work(img, 960, gw, gh, g);
    if (gw < 48 || gh < 48) return out;

    // Check overall dynamic range (flat solid image cannot be judged sharp/blurry)
    float lo = 255.0f, hi = 0.0f;
    for (float v : g) { if (v < lo) lo = v; if (v > hi) hi = v; }
    if (hi - lo < 22.0f) {
        out.reason = "Nízký kontrast (jednolitá plocha)";
        return out;
    }

    // Step 1: Immerkaer noise estimate using 3x3 high-pass mask per tile; take 15th percentile
    // Mask: [ 1 -2  1; -2  4 -2;  1 -2  1 ] -> sigma ~ (sqrt(pi/2) / (6*N)) * sum(|conv|)
    const int kGrid = 12;
    std::vector<double> tile_noise;
    tile_noise.reserve(kGrid * kGrid);
    for (int ty = 0; ty < kGrid; ++ty) {
        int y0 = 1 + (ty * (gh - 2)) / kGrid;
        int y1 = 1 + ((ty + 1) * (gh - 2)) / kGrid;
        for (int tx = 0; tx < kGrid; ++tx) {
            int x0 = 1 + (tx * (gw - 2)) / kGrid;
            int x1 = 1 + ((tx + 1) * (gw - 2)) / kGrid;
            double sum = 0.0;
            int cnt = 0;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const float* c = &g[static_cast<size_t>(y) * gw + x];
                    double r = c[-gw - 1] - 2.0 * c[-gw] + c[-gw + 1]
                             - 2.0 * c[-1] + 4.0 * c[0] - 2.0 * c[1]
                             + c[gw - 1] - 2.0 * c[gw] + c[gw + 1];
                    sum += std::fabs(r);
                    ++cnt;
                }
            }
            if (cnt > 0) tile_noise.push_back((sum * 0.20888568955) / cnt); // sqrt(pi/2)/6
        }
    }
    std::sort(tile_noise.begin(), tile_noise.end());
    double noise_est = percentile_from_sorted(tile_noise, 0.15);
    out.noise_est = noise_est;

    // Step 2: Tile-wise Modified Laplacian (|dxx| + |dyy|), Tenengrad (Sobel), and Structure Tensor
    std::vector<double> all_scores;
    std::vector<double> center_scores;
    std::vector<double> cohs;
    double sum_cos2 = 0.0, sum_sin2 = 0.0, angle_w_sum = 0.0;

    // Suppress pure sensor noise contribution (heuristic scaling)
    double noise_ml_floor = noise_est * 3.8;
    double noise_ten_floor = noise_est * noise_est * 24.0;

    for (int ty = 0; ty < kGrid; ++ty) {
        int y0 = 1 + (ty * (gh - 2)) / kGrid;
        int y1 = 1 + ((ty + 1) * (gh - 2)) / kGrid;
        for (int tx = 0; tx < kGrid; ++tx) {
            int x0 = 1 + (tx * (gw - 2)) / kGrid;
            int x1 = 1 + ((tx + 1) * (gw - 2)) / kGrid;
            double sum_ml = 0.0, sum_ten = 0.0;
            double jxx = 0.0, jyy = 0.0, jxy = 0.0;
            double sum_g = 0.0, sum_g2 = 0.0;
            int cnt = 0;

            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const float* c = &g[static_cast<size_t>(y) * gw + x];
                    // Modified Laplacian (never cancels diagonal edges!)
                    double dxx = std::fabs(2.0 * c[0] - c[-1] - c[1]);
                    double dyy = std::fabs(2.0 * c[0] - c[-gw] - c[gw]);
                    double ml = dxx + dyy;

                    // Sobel gradients
                    double gx = (c[-gw + 1] + 2.0 * c[1] + c[gw + 1]) - (c[-gw - 1] + 2.0 * c[-1] + c[gw - 1]);
                    double gy = (c[gw - 1] + 2.0 * c[gw] + c[gw + 1]) - (c[-gw - 1] + 2.0 * c[-gw] + c[-gw + 1]);
                    gx *= 0.25; gy *= 0.25;
                    double ten = gx * gx + gy * gy;

                    sum_ml += ml;
                    sum_ten += ten;
                    jxx += gx * gx;
                    jyy += gy * gy;
                    jxy += gx * gy;
                    sum_g += c[0];
                    sum_g2 += c[0] * c[0];
                    ++cnt;
                }
            }
            if (cnt == 0) continue;

            double mean_g = sum_g / cnt;
            double tile_std = std::sqrt(std::max(0.0, sum_g2 / cnt - mean_g * mean_g));
            double mean_ml = std::max(0.0, sum_ml / cnt - noise_ml_floor);
            double mean_ten = std::max(0.0, sum_ten / cnt - noise_ten_floor);

            // Combined score: balances fine crisp edges (ML) with gradient strength (sqrt(Ten)),
            // mildly normalized against extreme contrast spikes while still rewarding real crispness.
            double tscore = mean_ml * 1.8 + std::sqrt(mean_ten) * 1.4;
            if (tile_std < 3.0) tscore = 0.0; // flat background tile

            all_scores.push_back(tscore);
            bool in_center = (tx >= 2 && tx < kGrid - 2 && ty >= 2 && ty < kGrid - 2);
            if (in_center) center_scores.push_back(tscore);

            // Structure tensor coherence for motion blur detection on textured tiles
            if (tile_std > 7.0 && mean_ten > 18.0) {
                double diff = jxx - jyy;
                double root = std::sqrt(diff * diff + 4.0 * jxy * jxy);
                double lam1 = 0.5 * (jxx + jyy + root);
                double lam2 = 0.5 * (jxx + jyy - root);
                double coh = (lam1 + lam2 > 1e-6) ? (lam1 - lam2) / (lam1 + lam2) : 0.0;
                cohs.push_back(coh);
                // Double-angle orientation vector for checking if ALL tiles smear in ONE direction
                double w = mean_ten * coh;
                double denom = root + 1e-9;
                sum_cos2 += w * (diff / denom);
                sum_sin2 += w * ((2.0 * jxy) / denom);
                angle_w_sum += w;
            }
        }
    }

    if (all_scores.empty()) return out;
    std::sort(all_scores.begin(), all_scores.end());
    std::sort(center_scores.begin(), center_scores.end());
    std::sort(cohs.begin(), cohs.end());

    // Use 92nd percentile (NOT single hottest tile) so dust/watermarks/noise can't fake sharpness!
    out.top_score = percentile_from_sorted(all_scores, 0.92);
    out.subject_score = center_scores.empty() ? out.top_score : percentile_from_sorted(center_scores, 0.90);
    // Bokeh-friendly: if subject (center) is crisp, background blur is fine!
    double blended = std::max(out.subject_score, out.top_score * 0.88);
    out.score = blended;

    out.motion_coherence = cohs.empty() ? 0.0 : percentile_from_sorted(cohs, 0.65);
    out.angle_conc = (angle_w_sum > 1e-6) ? std::sqrt(sum_cos2 * sum_cos2 + sum_sin2 * sum_sin2) / angle_w_sum : 0.0;

    // Thresholds tuned against Modified Laplacian + Tenengrad scale at 960px normalized size.
    // Borderline items are always sent to local AI when "AI ověření" / "AI verification" is enabled.
    double blur_thr = 28.0, border_thr = 45.0;
    double motion_score_cap = 115.0;
    if (sens == Sensitivity::Strict) {
        blur_thr = 20.0; border_thr = 34.0; motion_score_cap = 85.0;
    } else if (sens == Sensitivity::Aggressive) {
        blur_thr = 34.0; border_thr = 55.0; motion_score_cap = 135.0;
    }

    // Real camera-shake motion blur smears detail along ONE axis across the frame while leaving
    // orthogonal edges softer than razor-sharp architecture (like blinds at score 150-250+).
    bool motion_hit = (cohs.size() >= 8 && out.motion_coherence > 0.72 && out.angle_conc > 0.62 && out.score < motion_score_cap);

    out.valid = true;
    if (motion_hit) {
        out.is_motion_blur = true;
        if (out.score < blur_thr * 1.4) {
            out.is_blurry = true;
            out.reason = "Pohybové rozmazání (jednosměrná neostrost)";
        } else {
            out.is_borderline = true;
            out.reason = "Možné pohybové rozmazání (doporučeno AI ověření)";
        }
    } else if (out.score < blur_thr) {
        out.is_blurry = true;
        out.reason = "Nízká ostrost (pravděpodobně rozmazaná)";
    } else if (out.score < border_thr) {
        out.is_borderline = true;
        out.reason = "Hraniční ostrost (bokeh / měkké světlo / mírná neostrost)";
    } else {
        out.reason = "Ostrá";
    }
    return out;
}

ExposureResult analyze_exposure(const Img& img, const SharpnessResult* sharp, Sensitivity sens) {
    ExposureResult out;
    if (!img.valid()) return out;

    uint64_t hist[256] = {0};
    uint64_t r_hi = 0, g_hi = 0, b_hi = 0;
    uint64_t r_lo = 0, g_lo = 0, b_lo = 0;
    uint64_t over_cnt = 0, under_cnt = 0;
    double sum = 0.0;
    uint64_t total = static_cast<uint64_t>(img.w) * img.h;

    for (size_t i = 0; i < total; ++i) {
        const uint8_t* p = img.bgra.data() + i * 4;
        uint8_t b = p[0], g = p[1], r = p[2];
        int lum = static_cast<int>(0.114f * b + 0.587f * g + 0.299f * r + 0.5f);
        lum = std::clamp(lum, 0, 255);
        hist[lum]++;
        sum += lum;
        if (lum >= 250) ++over_cnt;
        if (lum <= 6)   ++under_cnt;
        if (r >= 253) ++r_hi;
        if (g >= 253) ++g_hi;
        if (b >= 253) ++b_hi;
        if (r <= 2)   ++r_lo;
        if (g <= 2)   ++g_lo;
        if (b <= 2)   ++b_lo;
    }

    auto pct_val = [&](double frac) -> double {
        uint64_t target = static_cast<uint64_t>(frac * total);
        uint64_t acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[i];
            if (acc >= target) return i;
        }
        return 255.0;
    };

    out.mean = sum / total;
    out.p02 = pct_val(0.02);
    out.p10 = pct_val(0.10);
    out.p50 = pct_val(0.50);
    out.p90 = pct_val(0.90);
    out.p98 = pct_val(0.98);
    out.dynamic_range = out.p98 - out.p02;
    out.over_pct = 100.0 * over_cnt / total;
    out.under_pct = 100.0 * under_cnt / total;
    out.rgb_clip_hi = 100.0 * std::max({r_hi, g_hi, b_hi}) / total;
    out.rgb_clip_lo = 100.0 * std::max({r_lo, g_lo, b_lo}) / total;
    out.valid = true;

    double over_mean = 212.0, over_clip = 32.0, under_mean = 38.0, under_clip = 48.0;
    if (sens == Sensitivity::Strict) {
        over_mean = 225.0; over_clip = 45.0; under_mean = 28.0; under_clip = 62.0;
    } else if (sens == Sensitivity::Aggressive) {
        over_mean = 198.0; over_clip = 22.0; under_mean = 48.0; under_clip = 36.0;
    }

    bool is_sharp_subject = (sharp && sharp->valid && !sharp->is_blurry && !sharp->is_motion_blur);

    bool over_flag = (out.p50 > over_mean) || (out.over_pct > over_clip && out.p90 >= 248.0) || (out.rgb_clip_hi > over_clip + 18.0 && out.p50 > 180.0);
    bool under_flag = (out.p50 < under_mean && out.p90 < 120.0) || (out.under_pct > under_clip && out.p90 < 140.0);

    if (over_flag) {
        if (is_sharp_subject && out.dynamic_range > 90.0 && out.over_pct < 60.0) {
            out.kind = ExposureKind::HighKeyCheck;
            out.reason = "Hodně světlý snímek s ostrým motivem (sníh/obloha/studio?)";
        } else {
            out.kind = ExposureKind::Overexposed;
            out.reason = "Přeexponováno (přepálené jasy)";
        }
    } else if (under_flag) {
        if (is_sharp_subject && out.p98 > 140.0 && out.under_pct < 82.0) {
            out.kind = ExposureKind::LowKeyCheck;
            out.reason = "Tmavý snímek s ostrým motivem (noc/silueta/koncert?)";
        } else {
            out.kind = ExposureKind::Underexposed;
            out.reason = "Podexponováno (ztracená kresba ve stínech)";
        }
    } else {
        out.kind = ExposureKind::Ok;
        out.reason = "OK";
    }
    return out;
}

double compute_local_quality(const Img& img, const SharpnessResult& sharp, const ExposureResult& exp) {
    if (!img.valid()) return 0.0;
    double s_part = sharp.valid ? std::clamp(sharp.score / 55.0, 0.0, 1.0) * 60.0 : 25.0;
    if (sharp.is_motion_blur) s_part *= 0.35;
    else if (sharp.is_blurry) s_part *= 0.55;

    // Penalize excessive highlight/shadow clipping
    double clip_pen = 0.0;
    if (exp.valid) {
        clip_pen = std::clamp((exp.over_pct + exp.under_pct * 0.6) / 60.0, 0.0, 1.0) * 20.0;
    }
    double e_part = std::max(0.0, 25.0 - clip_pen);
    if (exp.kind == ExposureKind::Overexposed || exp.kind == ExposureKind::Underexposed) e_part *= 0.5;

    double dr_part = exp.valid ? std::clamp(exp.dynamic_range / 210.0, 0.0, 1.0) * 15.0 : 7.5;
    return std::clamp(s_part + e_part + dr_part, 0.0, 100.0);
}

double match_gray64(const float* a, const float* b, int rx, int ry, int* shift_out) {
    // Coarse-to-fine: fast search on 32x32, refine top candidates on 64x64
    float a32[32 * 32], b32[32 * 32];
    downsample_64_to_32(a, a32);
    downsample_64_to_32(b, b32);

    int crx = (rx + 1) / 2;
    int cry = (ry + 1) / 2;

    struct Cand { int dx, dy; double r; };
    std::vector<Cand> top;
    top.reserve(8);
    double worst = -2.0;

    for (int dy = -cry; dy <= cry; ++dy) {
        for (int dx = -crx; dx <= crx; ++dx) {
            double r = ncc_at(a32, b32, 32, dx, dy);
            if (top.size() < 6 || r > worst) {
                if (top.size() == 6) {
                    auto it = std::min_element(top.begin(), top.end(), [](const Cand& x, const Cand& y){ return x.r < y.r; });
                    *it = {dx, dy, r};
                } else {
                    top.push_back({dx, dy, r});
                }
                worst = std::min_element(top.begin(), top.end(), [](const Cand& x, const Cand& y){ return x.r < y.r; })->r;
            }
        }
    }

    double best = -1.0;
    int best_sh = 0;
    for (const auto& c : top) {
        for (int dy = c.dy * 2 - 1; dy <= c.dy * 2 + 1; ++dy) {
            if (std::abs(dy) > ry) continue;
            for (int dx = c.dx * 2 - 1; dx <= c.dx * 2 + 1; ++dx) {
                if (std::abs(dx) > rx) continue;
                double r = ncc_at(a, b, 64, dx, dy);
                if (r > best) {
                    best = r;
                    best_sh = std::max(std::abs(dx), std::abs(dy));
                }
            }
        }
    }
    if (shift_out) *shift_out = best_sh;
    return best;
}

double match_gray64_exact(const float* a, const float* b, int max_shift, int* shift_out) {
    double best = -1.0;
    int best_sh = 0;
    for (int dy = -max_shift; dy <= max_shift; ++dy) {
        for (int dx = -max_shift; dx <= max_shift; ++dx) {
            double r = ncc_at(a, b, 64, dx, dy);
            if (r > best) {
                best = r;
                best_sh = std::max(std::abs(dx), std::abs(dy));
            }
        }
    }
    if (shift_out) *shift_out = best_sh;
    return best;
}

bool is_macro_same_framing(
    const float* a, const float* b,
    double mean_luma_a, double mean_luma_b,
    double aspect_a, double aspect_b,
    Sensitivity sens,
    double* ncc_out,
    int* shift_out)
{
    if (std::fabs(aspect_a - aspect_b) > 0.04) return false;
    if (std::fabs(mean_luma_a - mean_luma_b) > 22.0) return false;

    int max_shift = 3;      // <= 4.7% of frame (focus breathing / tiny handheld jitter only)
    double min_ncc = 0.85;
    double min_zero = 0.72;
    if (sens == Sensitivity::Strict) {
        max_shift = 2;
        min_ncc = 0.90;
        min_zero = 0.80;
    } else if (sens == Sensitivity::Aggressive) {
        max_shift = 4;
        min_ncc = 0.80;
        min_zero = 0.65;
    }

    int sh = 0;
    double best_small = match_gray64_exact(a, b, max_shift, &sh);
    if (ncc_out) *ncc_out = best_small;
    if (shift_out) *shift_out = sh;
    if (best_small < min_ncc) return false;

    double zero_ncc = ncc_at(a, b, 64, 0, 0);
    if (zero_ncc < min_zero) return false;

    // Anti-panorama guard: only needed when near-zero alignment isn't already locked down.
    // Restrict pan search to shifts <= 24 so overlap remains substantial (>= 60% of frame).
    if (best_small < 0.94) {
        int pan_sh = 0;
        double pan_ncc = match_gray64(a, b, 24, 6, &pan_sh);
        if (pan_sh >= 6 && pan_ncc > best_small + 0.04) return false;
        int vpan_sh = 0;
        double vpan_ncc = match_gray64(a, b, 6, 24, &vpan_sh);
        if (vpan_sh >= 6 && vpan_ncc > best_small + 0.04) return false;
    }

    return true;
}

void compute_focus_map16(const Img& img, std::array<double, 16>& out16) {
    out16.fill(0.0);
    if (!img.valid() || img.w < 16 || img.h < 16) return;
    int gw = 0, gh = 0;
    std::vector<float> g;
    build_gray_work(img, 512, gw, gh, g);
    if (gw < 16 || gh < 16) return;

    double sum[16] = {0}, sum2[16] = {0};
    long cnt[16] = {0};
    for (int y = 1; y < gh - 1; ++y) {
        int ty = (y * 4) / gh;
        for (int x = 1; x < gw - 1; ++x) {
            int tx = (x * 4) / gw;
            int idx = ty * 4 + tx;
            const float* c = &g[static_cast<size_t>(y) * gw + x];
            double lap = 4.0 * c[0] - c[-1] - c[1] - c[-gw] - c[gw];
            sum[idx] += lap;
            sum2[idx] += lap * lap;
            cnt[idx]++;
        }
    }
    for (int i = 0; i < 16; ++i) {
        if (cnt[i] > 0) {
            double m = sum[i] / cnt[i];
            out16[i] = std::max(0.0, sum2[i] / cnt[i] - m * m);
        }
    }
}

bool is_refocused_pair(const std::array<double, 16>& a, const std::array<double, 16>& b) {
    int up = 0, down = 0;
    double sa = 0, sb = 0;
    for (int i = 0; i < 16; ++i) { sa += a[i]; sb += b[i]; }
    if (sa < 120.0 || sb < 120.0) return false;
    for (int i = 0; i < 16; ++i) {
        double na = a[i] / sa;
        double nb = b[i] / sb;
        if (na < 0.025 && nb < 0.025) continue;
        if (nb > na * 2.2 && b[i] > 20.0) ++up;
        if (na > nb * 2.2 && a[i] > 20.0) ++down;
    }
    return up >= 1 && down >= 1;
}

bool is_focus_stack_cluster(
    const std::vector<std::array<double, 16>>& focus_maps,
    Sensitivity sens,
    double* max_ratio_out,
    int* distinct_winners_out)
{
    const size_t m = focus_maps.size();
    if (m < 2) return false;

    double ratio_thr = 1.85;
    double min_tile_raw = 18.0;
    if (sens == Sensitivity::Strict) {
        ratio_thr = 2.2;
        min_tile_raw = 24.0;
    } else if (sens == Sensitivity::Aggressive) {
        ratio_thr = 1.55;
        min_tile_raw = 14.0;
    }

    // Normalize each shot's total Laplacian energy so exposure/contrast changes cannot fake focus shifts.
    std::vector<double> sums(m, 0.0);
    std::vector<bool> valid(m, false);
    for (size_t k = 0; k < m; ++k) {
        double s = 0.0;
        for (int t = 0; t < 16; ++t) s += focus_maps[k][t];
        sums[k] = s;
        valid[k] = (s >= 120.0);
    }

    std::vector<int> wins(m, 0);
    double max_ratio = 1.0;

    for (int t = 0; t < 16; ++t) {
        double hi_norm = -1.0, lo_norm = 1e9;
        double hi_raw = 0.0, lo_raw = 1e9;
        size_t hi_idx = 0;
        int cnt = 0;
        for (size_t k = 0; k < m; ++k) {
            if (!valid[k]) continue;
            double rval = focus_maps[k][t];
            double nval = rval / sums[k];
            if (nval > hi_norm) { hi_norm = nval; hi_raw = rval; hi_idx = k; }
            if (nval < lo_norm) { lo_norm = nval; lo_raw = rval; }
            ++cnt;
        }
        if (cnt < 2) continue;
        if (hi_raw < min_tile_raw || hi_norm < 0.03) continue;

        double norm_ratio = hi_norm / std::max(lo_norm, 1e-6);
        double raw_ratio = hi_raw / std::max(lo_raw, 1e-6);
        if (norm_ratio > max_ratio) max_ratio = norm_ratio;

        if (norm_ratio >= ratio_thr && raw_ratio >= ratio_thr * 0.85) {
            wins[hi_idx]++;
        }
    }

    int distinct_winners = 0;
    for (int w : wins) {
        if (w >= 1) ++distinct_winners;
    }
    if (max_ratio_out) *max_ratio_out = max_ratio;
    if (distinct_winners_out) *distinct_winners_out = distinct_winners;
    return distinct_winners >= 2;
}

bool is_panorama_pair(const float* a, const float* b, int* shift_out) {
    int s = 0, s2 = 0;
    double r = match_gray64(a, b, 8, 8, &s);
    if (r >= 0.90 && s < 6) return false; // virtually identical framing, not a pano
    double rh = match_gray64(a, b, 45, 5, &s);
    double rv = match_gray64(a, b, 5, 45, &s2);
    if (rv > rh) { rh = rv; s = s2; }
    if (shift_out) *shift_out = s;
    // Require strong overlap correlation (>= 0.86) and substantial pan (10..45 cells = 15..70% shift)
    return rh >= 0.86 && s >= 10 && s <= 45;
}

} // namespace ff

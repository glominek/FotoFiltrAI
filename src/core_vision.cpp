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

SimilarityResult compare_signatures(const ImageSig& a, const ImageSig& b, Sensitivity sens, int kp_inliers) {
    SimilarityResult res;
    res.kp_inliers = kp_inliers;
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
    if (kp_inliers >= 12) {
        score_d += std::min(22.0, (kp_inliers - 10) * 1.1);
    }
    res.score = static_cast<int>(std::round(std::clamp(score_d, 0.0, 100.0)));

    // Thresholds tuned by sensitivity
    int max_ph = 12, max_dh = 13, min_score = 68, border_score = 52;
    float max_col = 34.0f;
    int min_kp_match = 18, min_kp_border = 10;
    if (sens == Sensitivity::Strict) {
        max_ph = 8; max_dh = 8; max_col = 22.0f; min_score = 78; border_score = 64;
        min_kp_match = 26; min_kp_border = 14;
    } else if (sens == Sensitivity::Aggressive) {
        max_ph = 16; max_dh = 16; max_col = 42.0f; min_score = 60; border_score = 46;
        min_kp_match = 12; min_kp_border = 7;
    }

    bool strong_same = (res.phash_dist <= max_ph && res.dhash_dist <= max_dh && res.color_diff <= max_col && aspect_ratio <= 1.08);
    bool crop_same   = (res.phash_dist <= max_ph + 2 && res.crop_dist <= max_dh - 1 && res.color_diff <= max_col + 6.0f && aspect_ratio <= 1.18);
    bool score_match = (res.score >= min_score && res.phash_dist <= max_ph + 3 && res.color_diff <= max_col + 8.0f);
    // Moved subject on identical background (e.g. caterpillar burst): strong keypoint consensus rescues higher hash distance.
    bool kp_match    = (kp_inliers >= min_kp_match && res.phash_dist <= max_ph + 14 && res.color_diff <= max_col + 16.0f && aspect_ratio <= 1.15);

    if (strong_same || crop_same || score_match || kp_match) {
        res.is_match = true;
    } else if ((res.score >= border_score && res.phash_dist <= max_ph + 6 && res.color_diff <= 48.0f) ||
               (kp_inliers >= min_kp_border && res.phash_dist <= max_ph + 16 && res.color_diff <= 50.0f)) {
        res.borderline = true;
    }
    return res;
}

namespace {

struct ScaleMetrics {
    double score = 0.0;
    double subject_score = 0.0;
    double top_score = 0.0;
    double noise_est = 0.0;
    double motion_coherence = 0.0;
    double angle_conc = 0.0;
    double best_cx = 0.5;
    double best_cy = 0.5;
    size_t textured_tiles = 0;
    bool valid = false;
};

void downsample_gray_half(const std::vector<float>& src, int sw, int sh, int& dw, int& dh, std::vector<float>& dst) {
    dw = std::max(1, sw / 2);
    dh = std::max(1, sh / 2);
    dst.resize(static_cast<size_t>(dw) * dh);
    for (int y = 0; y < dh; ++y) {
        int y0 = y * 2;
        int y1 = std::min(sh - 1, y0 + 1);
        for (int x = 0; x < dw; ++x) {
            int x0 = x * 2;
            int x1 = std::min(sw - 1, x0 + 1);
            dst[static_cast<size_t>(y) * dw + x] = 0.25f * (
                src[static_cast<size_t>(y0) * sw + x0] +
                src[static_cast<size_t>(y0) * sw + x1] +
                src[static_cast<size_t>(y1) * sw + x0] +
                src[static_cast<size_t>(y1) * sw + x1]);
        }
    }
}

ScaleMetrics compute_scale_metrics(const std::vector<float>& g, int gw, int gh, int kGrid = 12) {
    ScaleMetrics m;
    if (gw < 24 || gh < 24) return m;

    // Step 1: Immerkaer noise estimate using 3x3 high-pass mask per tile; take 15th percentile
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
    m.noise_est = noise_est;

    // Step 2: Tile-wise Modified Laplacian (|dxx| + |dyy|), Tenengrad (Sobel), and Structure Tensor
    std::vector<double> all_scores;
    std::vector<double> center_scores;
    std::vector<double> cohs;
    all_scores.reserve(kGrid * kGrid);
    center_scores.reserve(kGrid * kGrid);
    double sum_cos2 = 0.0, sum_sin2 = 0.0, angle_w_sum = 0.0;
    double best_weighted = -1.0;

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
                    double dxx = std::fabs(2.0 * c[0] - c[-1] - c[1]);
                    double dyy = std::fabs(2.0 * c[0] - c[-gw] - c[gw]);
                    double ml = dxx + dyy;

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

            double tscore = mean_ml * 1.8 + std::sqrt(mean_ten) * 1.4;
            if (tile_std < 3.0) tscore = 0.0;

            all_scores.push_back(tscore);
            bool in_center = (tx >= 2 && tx < kGrid - 2 && ty >= 2 && ty < kGrid - 2);
            if (in_center) center_scores.push_back(tscore);

            // Track sharpest tile center with mild center preference for 1:1 AI crops
            double cx = (x0 + x1) * 0.5 / gw;
            double cy = (y0 + y1) * 0.5 / gh;
            double center_dist2 = (cx - 0.5) * (cx - 0.5) + (cy - 0.5) * (cy - 0.5);
            double center_w = 1.0 - 0.45 * std::min(1.0, center_dist2 * 3.0);
            if (tile_std >= 5.0 && tscore * center_w > best_weighted) {
                best_weighted = tscore * center_w;
                m.best_cx = cx;
                m.best_cy = cy;
            }

            // Structure tensor coherence for motion blur detection on textured tiles
            if (tile_std > 7.0 && mean_ten > 18.0) {
                double diff = jxx - jyy;
                double root = std::sqrt(diff * diff + 4.0 * jxy * jxy);
                double lam1 = 0.5 * (jxx + jyy + root);
                double lam2 = 0.5 * (jxx + jyy - root);
                double coh = (lam1 + lam2 > 1e-6) ? (lam1 - lam2) / (lam1 + lam2) : 0.0;
                cohs.push_back(coh);
                double w = mean_ten * coh;
                double denom = root + 1e-9;
                sum_cos2 += w * (diff / denom);
                sum_sin2 += w * ((2.0 * jxy) / denom);
                angle_w_sum += w;
            }
        }
    }

    if (all_scores.empty()) return m;
    std::sort(all_scores.begin(), all_scores.end());
    std::sort(center_scores.begin(), center_scores.end());
    std::sort(cohs.begin(), cohs.end());

    m.top_score = percentile_from_sorted(all_scores, 0.92);
    m.subject_score = center_scores.empty() ? m.top_score : percentile_from_sorted(center_scores, 0.90);
    m.score = std::max(m.subject_score, m.top_score * 0.88);
    m.motion_coherence = cohs.empty() ? 0.0 : percentile_from_sorted(cohs, 0.65);
    m.angle_conc = (angle_w_sum > 1e-6) ? std::sqrt(sum_cos2 * sum_cos2 + sum_sin2 * sum_sin2) / angle_w_sum : 0.0;
    m.textured_tiles = cohs.size();
    m.valid = true;
    return m;
}

} // namespace

SharpnessResult analyze_sharpness(const Img& img, Sensitivity sens, const ExifInfo* exif) {
    SharpnessResult out;
    if (!img.valid() || img.w < 48 || img.h < 48) return out;

    // Scale 1: <= 960px long side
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

    ScaleMetrics m960 = compute_scale_metrics(g, gw, gh, 12);
    if (!m960.valid) return out;

    // Scale 2: 2x pyramid half-scale (480px when long side == 960px)
    int gw2 = 0, gh2 = 0;
    std::vector<float> g2;
    downsample_gray_half(g, gw, gh, gw2, gh2, g2);
    ScaleMetrics m480 = compute_scale_metrics(g2, gw2, gh2, 12);

    out.score = m960.score;
    out.score_half = m480.valid ? m480.score : m960.score;
    out.scale_ratio = (m480.valid && m480.score > 1e-3) ? (m960.score / m480.score) : 1.0;
    out.subject_score = m960.subject_score;
    out.top_score = m960.top_score;
    out.noise_est = m960.noise_est;
    out.motion_coherence = m960.motion_coherence;
    out.angle_conc = m960.angle_conc;

    // EXIF slow-shutter soft prior: t > 1 / (focal * 1.5) without flash
    if (exif && exif->has_exposure_time && exif->has_focal_length &&
        exif->exposure_time > 0.0 && exif->focal_length > 1.0 &&
        !(exif->has_flash && exif->flash_fired))
    {
        double safe_shutter = 1.0 / (exif->focal_length * 1.5);
        if (exif->exposure_time > safe_shutter) {
            out.slow_shutter_risk = true;
        }
    }

    // Thresholds tuned against Modified Laplacian + Tenengrad scale at 960px normalized size.
    double blur_thr = 28.0, border_thr = 45.0;
    double motion_score_cap = 125.0;
    double motion_coh_thr = 0.72, motion_ang_thr = 0.62;
    double smeared_ratio_thr = 0.56;
    if (sens == Sensitivity::Strict) {
        blur_thr = 20.0; border_thr = 34.0; motion_score_cap = 95.0;
        motion_coh_thr = 0.78; motion_ang_thr = 0.68; smeared_ratio_thr = 0.48;
    } else if (sens == Sensitivity::Aggressive) {
        blur_thr = 34.0; border_thr = 55.0; motion_score_cap = 145.0;
        motion_coh_thr = 0.66; motion_ang_thr = 0.56; smeared_ratio_thr = 0.64;
    }

    // Slow-shutter soft prior widens the AI-verification band without blindly marking sharp photos blurry.
    double ai_border_thr = out.slow_shutter_risk ? (border_thr * 1.40) : border_thr;
    double ai_coh_thr = out.slow_shutter_risk ? (motion_coh_thr - 0.06) : motion_coh_thr;
    double ai_ang_thr = out.slow_shutter_risk ? (motion_ang_thr - 0.06) : motion_ang_thr;

    // 1. Classic directional motion blur: high coherence + aligned angles across frame below sharp-line cap.
    bool classic_motion = (m960.textured_tiles >= 8 &&
                           out.motion_coherence > motion_coh_thr &&
                           out.angle_conc > motion_ang_thr &&
                           out.score < motion_score_cap);

    // 2. Multi-scale smeared grass / high-contrast motion blur:
    //    Smearing drops fine-scale (960px) energy relative to half-scale (480px) while keeping
    //    strong anisotropic coherence across textured tiles. Razor-sharp straight architecture/blinds
    //    keep a higher 960/480 ratio (or score above architectural protection cap) and stay protected.
    bool is_razor_arch = (out.score >= 165.0 && out.scale_ratio >= 0.50);
    bool smeared_motion = (!is_razor_arch &&
                           m480.valid &&
                           m960.textured_tiles >= 6 &&
                           out.motion_coherence > ai_coh_thr &&
                           out.angle_conc > ai_ang_thr &&
                           out.scale_ratio < smeared_ratio_thr &&
                           out.score < motion_score_cap * 1.35);

    // 2b. Perpendicular motion-smeared texture (e.g. vertical grass smeared horizontally):
    //     Per-tile coherence can drop toward isotropic while global angle concentration stays very high,
    //     fine-scale (960px) sharpness drops below half-scale (480px), and overall score falls into soft band.
    bool perp_smear = (!is_razor_arch &&
                       m480.valid &&
                       m960.textured_tiles >= 8 &&
                       out.angle_conc > 0.82 &&
                       out.scale_ratio < 0.90 &&
                       out.score < border_thr * 1.15);

    // 3. Soft-prior mild shake check: slow shutter + moderate directional alignment -> send to AI.
    bool exif_shake_borderline = (out.slow_shutter_risk && !is_razor_arch &&
                                  m960.textured_tiles >= 6 &&
                                  out.motion_coherence > ai_coh_thr &&
                                  out.angle_conc > ai_ang_thr &&
                                  out.score < motion_score_cap * 1.25);

    bool motion_hit = classic_motion || smeared_motion || perp_smear;

    out.valid = true;
    if (motion_hit) {
        out.is_motion_blur = true;
        if (out.score < blur_thr * 1.4 || (smeared_motion && out.scale_ratio < smeared_ratio_thr * 0.78)) {
            out.is_blurry = true;
            out.reason = "Pohybové rozmazání (jednosměrná neostrost)";
        } else {
            out.is_borderline = true;
            out.reason = "Možné pohybové rozmazání (doporučeno AI ověření)";
        }
    } else if (out.score < blur_thr) {
        out.is_blurry = true;
        out.reason = "Nízká ostrost (pravděpodobně rozmazaná)";
    } else if (exif_shake_borderline) {
        out.is_borderline = true;
        out.reason = "Delší závěrka + směrová struktura (doporučeno AI ověření)";
    } else if (out.score < ai_border_thr) {
        out.is_borderline = true;
        out.reason = out.slow_shutter_risk
            ? "Delší závěrka bez blesku (doporučeno AI ověření)"
            : "Hraniční ostrost (bokeh / měkké světlo / mírná neostrost)";
    } else {
        out.reason = "Ostrá";
    }
    return out;
}

void find_focus_crop_center(const Img& img, double& out_cx, double& out_cy) {
    out_cx = 0.5;
    out_cy = 0.5;
    if (!img.valid() || img.w < 48 || img.h < 48) return;
    int gw = 0, gh = 0;
    std::vector<float> g;
    build_gray_work(img, 960, gw, gh, g);
    ScaleMetrics m = compute_scale_metrics(g, gw, gh, 12);
    if (m.valid) {
        out_cx = std::clamp(m.best_cx, 0.0, 1.0);
        out_cy = std::clamp(m.best_cy, 0.0, 1.0);
    }
}

Img extract_focus_crop(const Img& img, int crop_side) {
    Img out;
    if (!img.valid() || crop_side < 16) return out;
    double cx = 0.5, cy = 0.5;
    find_focus_crop_center(img, cx, cy);
    int cw = std::min(img.w, crop_side);
    int ch = std::min(img.h, crop_side);
    int x0 = std::clamp(static_cast<int>(std::round(cx * img.w)) - cw / 2, 0, img.w - cw);
    int y0 = std::clamp(static_cast<int>(std::round(cy * img.h)) - ch / 2, 0, img.h - ch);
    out.w = cw;
    out.h = ch;
    out.bgra.resize(static_cast<size_t>(cw) * ch * 4);
    for (int y = 0; y < ch; ++y) {
        const uint8_t* src = img.bgra.data() + (static_cast<size_t>(y0 + y) * img.w + x0) * 4;
        uint8_t* dst = out.bgra.data() + static_cast<size_t>(y) * cw * 4;
        std::copy(src, src + static_cast<size_t>(cw) * 4, dst);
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

bool is_hdr_bracket_series(
    const std::vector<double>& mean_lumas,
    const std::vector<ExifInfo>& exifs,
    bool* used_exif_out,
    std::string* detail_out)
{
    const size_t n = mean_lumas.size();
    if (n < 3 || exifs.size() != n) return false;

    bool all_bias = true;
    bool all_time = true;
    for (size_t i = 0; i < n; ++i) {
        if (!exifs[i].has_exposure_bias) all_bias = false;
        if (!exifs[i].has_exposure_time || exifs[i].exposure_time <= 0.0) all_time = false;
    }

    if (all_bias || all_time) {
        if (used_exif_out) *used_exif_out = true;

        // Verify matching focal length across shots (when available on >= 2 shots)
        double min_fl = 1e9, max_fl = 0.0;
        int cnt_fl = 0;
        for (const auto& e : exifs) {
            if (e.has_focal_length && e.focal_length > 0.0) {
                min_fl = std::min(min_fl, e.focal_length);
                max_fl = std::max(max_fl, e.focal_length);
                ++cnt_fl;
            }
        }
        if (cnt_fl >= 2 && (max_fl / std::max(min_fl, 1e-6)) > 1.05) {
            if (detail_out) *detail_out = "focal length mismatch";
            return false;
        }

        // Verify matching aperture across shots (when available on >= 2 shots)
        double min_fn = 1e9, max_fn = 0.0;
        int cnt_fn = 0;
        for (const auto& e : exifs) {
            if (e.has_fnumber && e.fnumber > 0.0) {
                min_fn = std::min(min_fn, e.fnumber);
                max_fn = std::max(max_fn, e.fnumber);
                ++cnt_fn;
            }
        }
        if (cnt_fn >= 2 && (max_fn / std::max(min_fn, 1e-6)) > 1.08) {
            if (detail_out) *detail_out = "aperture mismatch";
            return false;
        }

        if (all_bias) {
            std::vector<double> evs;
            evs.reserve(n);
            for (const auto& e : exifs) evs.push_back(e.exposure_bias);
            std::sort(evs.begin(), evs.end());
            double ev_span = evs.back() - evs.front();
            if (ev_span >= 0.1) {
                bool ev_ok = true;
                double min_step = ev_span;
                for (size_t i = 1; i < evs.size(); ++i) {
                    double step = evs[i] - evs[i - 1];
                    min_step = std::min(min_step, step);
                    if (step < 0.6) { ev_ok = false; break; }
                }
                if (ev_ok) {
                    if (detail_out) {
                        char buf[64];
                        std::snprintf(buf, sizeof(buf), "EXIF EV span %.1f (step >= %.1f)", ev_span, min_step);
                        *detail_out = buf;
                    }
                    return true;
                }
                // If shutter times vary sharply (e.g. manual bracketing with slight EV noise), check time below
                if (!all_time) {
                    if (detail_out) *detail_out = "EXIF EV step < 0.6";
                    return false;
                }
            }
        }

        if (all_time) {
            std::vector<double> ts;
            ts.reserve(n);
            for (const auto& e : exifs) ts.push_back(e.exposure_time);
            std::sort(ts.begin(), ts.end());
            double min_ratio = 1e9;
            bool t_ok = true;
            for (size_t i = 1; i < ts.size(); ++i) {
                double r = ts[i] / std::max(ts[i - 1], 1e-9);
                min_ratio = std::min(min_ratio, r);
                if (r < 1.8) { t_ok = false; break; }
            }
            if (detail_out) {
                char buf[64];
                if (t_ok) std::snprintf(buf, sizeof(buf), "EXIF shutter ratio >= %.2fx", min_ratio);
                else std::snprintf(buf, sizeof(buf), "EXIF shutter ratio %.2fx < 1.8x", min_ratio);
                *detail_out = buf;
            }
            return t_ok;
        }

        if (detail_out) *detail_out = "EXIF shows constant exposure";
        return false;
    }

    // Fallback: EXIF missing -> require strict luminance spread (>= 32) and per-step gap (>= 14)
    if (used_exif_out) *used_exif_out = false;
    std::vector<double> lumas = mean_lumas;
    std::sort(lumas.begin(), lumas.end());
    double spread = lumas.back() - lumas.front();
    if (spread < 32.0) {
        if (detail_out) *detail_out = "luma spread < 32";
        return false;
    }
    for (size_t i = 1; i < lumas.size(); ++i) {
        if (lumas[i] - lumas[i - 1] < 14.0) {
            if (detail_out) *detail_out = "luma step < 14";
            return false;
        }
    }
    if (detail_out) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "luma fallback spread %.1f", spread);
        *detail_out = buf;
    }
    return true;
}

namespace {

struct BriefPair {
    int8_t x1, y1, x2, y2;
};

const std::array<BriefPair, 256>& get_brief_pairs() {
    static std::array<BriefPair, 256> pairs{};
    static bool init = false;
    if (!init) {
        // Deterministic xorshift32 + Box-Muller-free triangular distribution inside [-8..7]
        uint32_t st = 0x5F3759DFu;
        auto next_u = [&]() -> uint32_t {
            st ^= st << 13;
            st ^= st >> 17;
            st ^= st << 5;
            return st;
        };
        auto next_coord = [&]() -> int8_t {
            // Average of 2 uniforms gives nice center-weighted distribution inside [-8, 7]
            int a = static_cast<int>(next_u() % 16) - 8;
            int b = static_cast<int>(next_u() % 16) - 8;
            return static_cast<int8_t>((a + b) / 2);
        };
        for (size_t i = 0; i < 256; ++i) {
            int8_t x1 = next_coord(), y1 = next_coord();
            int8_t x2 = next_coord(), y2 = next_coord();
            if (x1 == x2 && y1 == y2) x2 = static_cast<int8_t>((x2 + 3 <= 7) ? x2 + 3 : x2 - 3);
            pairs[i] = { x1, y1, x2, y2 };
        }
        init = true;
    }
    return pairs;
}

void box_blur_3x3(const std::vector<float>& src, int w, int h, std::vector<float>& dst) {
    dst.resize(src.size());
    for (int y = 0; y < h; ++y) {
        int ym = std::max(0, y - 1);
        int yp = std::min(h - 1, y + 1);
        for (int x = 0; x < w; ++x) {
            int xm = std::max(0, x - 1);
            int xp = std::min(w - 1, x + 1);
            float s = src[static_cast<size_t>(ym) * w + xm] + src[static_cast<size_t>(ym) * w + x] + src[static_cast<size_t>(ym) * w + xp]
                    + src[static_cast<size_t>(y)  * w + xm] + src[static_cast<size_t>(y)  * w + x] + src[static_cast<size_t>(y)  * w + xp]
                    + src[static_cast<size_t>(yp) * w + xm] + src[static_cast<size_t>(yp) * w + x] + src[static_cast<size_t>(yp) * w + xp];
            dst[static_cast<size_t>(y) * w + x] = s * (1.0f / 9.0f);
        }
    }
}

inline int desc_hamming(const std::array<uint64_t, 4>& a, const std::array<uint64_t, 4>& b) {
    return popcnt64(a[0] ^ b[0]) + popcnt64(a[1] ^ b[1]) +
           popcnt64(a[2] ^ b[2]) + popcnt64(a[3] ^ b[3]);
}

void detect_fast_corners(const std::vector<float>& g, int w, int h, float thr, int max_kps, std::vector<Keypoint>& out) {
    static const int kOx[16] = { 0,  1,  2,  3,  3,  3,  2,  1,  0, -1, -2, -3, -3, -3, -2, -1 };
    static const int kOy[16] = {-3, -3, -2, -1,  0,  1,  2,  3,  3,  3,  2,  1,  0, -1, -2, -3 };
    const int margin = 9; // keeps 16x16 descriptor patch [-8..+7] strictly inside image
    out.clear();
    if (w <= margin * 2 + 4 || h <= margin * 2 + 4) return;

    std::vector<float> resp(static_cast<size_t>(w) * h, 0.0f);
    for (int y = margin; y < h - margin; ++y) {
        for (int x = margin; x < w - margin; ++x) {
            float p = g[static_cast<size_t>(y) * w + x];
            float hi = p + thr;
            float lo = p - thr;

            // Quick reject on 4 cardinal points (0, 4, 8, 12)
            float c0 = g[static_cast<size_t>(y + kOy[0])  * w + (x + kOx[0])];
            float c4 = g[static_cast<size_t>(y + kOy[4])  * w + (x + kOx[4])];
            float c8 = g[static_cast<size_t>(y + kOy[8])  * w + (x + kOx[8])];
            float c12= g[static_cast<size_t>(y + kOy[12]) * w + (x + kOx[12])];
            int n_hi = (c0 > hi) + (c4 > hi) + (c8 > hi) + (c12 > hi);
            int n_lo = (c0 < lo) + (c4 < lo) + (c8 < lo) + (c12 < lo);
            if (n_hi < 3 && n_lo < 3) continue;

            float ring[16];
            for (int k = 0; k < 16; ++k) {
                ring[k] = g[static_cast<size_t>(y + kOy[k]) * w + (x + kOx[k])];
            }

            // FAST-9 contiguous arc check (with wrap-around)
            bool is_corner = false;
            if (n_hi >= 3) {
                int run = 0;
                for (int k = 0; k < 25; ++k) {
                    if (ring[k & 15] > hi) { if (++run >= 9) { is_corner = true; break; } }
                    else run = 0;
                }
            }
            if (!is_corner && n_lo >= 3) {
                int run = 0;
                for (int k = 0; k < 25; ++k) {
                    if (ring[k & 15] < lo) { if (++run >= 9) { is_corner = true; break; } }
                    else run = 0;
                }
            }
            if (!is_corner) continue;

            float sc = 0.0f;
            for (int k = 0; k < 16; ++k) {
                float d = std::fabs(ring[k] - p) - thr;
                if (d > 0.0f) sc += d;
            }
            resp[static_cast<size_t>(y) * w + x] = sc;
        }
    }

    // 3x3 non-maximum suppression into spatial grid buckets for uniform coverage
    const int kBx = 8, kBy = 6;
    std::vector<std::vector<Keypoint>> buckets(kBx * kBy);
    for (int y = margin; y < h - margin; ++y) {
        int by = std::min(kBy - 1, (y * kBy) / h);
        for (int x = margin; x < w - margin; ++x) {
            float sc = resp[static_cast<size_t>(y) * w + x];
            if (sc <= 0.0f) continue;
            bool is_max = true;
            for (int dy = -1; dy <= 1 && is_max; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    if (resp[static_cast<size_t>(y + dy) * w + (x + dx)] > sc) { is_max = false; break; }
                }
            }
            if (!is_max) continue;
            int bx = std::min(kBx - 1, (x * kBx) / w);
            Keypoint kp;
            kp.x = x; kp.y = y; kp.score = sc;
            buckets[by * kBx + bx].push_back(kp);
        }
    }

    int per_bucket = std::max(3, (max_kps + kBx * kBy - 1) / (kBx * kBy));
    std::vector<Keypoint> overflow;
    for (auto& b : buckets) {
        std::sort(b.begin(), b.end(), [](const Keypoint& a, const Keypoint& c) { return a.score > c.score; });
        for (size_t i = 0; i < b.size(); ++i) {
            if (static_cast<int>(i) < per_bucket) out.push_back(b[i]);
            else overflow.push_back(b[i]);
        }
    }
    if (static_cast<int>(out.size()) < max_kps && !overflow.empty()) {
        std::sort(overflow.begin(), overflow.end(), [](const Keypoint& a, const Keypoint& c) { return a.score > c.score; });
        for (const auto& kp : overflow) {
            if (static_cast<int>(out.size()) >= max_kps) break;
            out.push_back(kp);
        }
    }
    if (static_cast<int>(out.size()) > max_kps) {
        std::sort(out.begin(), out.end(), [](const Keypoint& a, const Keypoint& c) { return a.score > c.score; });
        out.resize(static_cast<size_t>(max_kps));
    }
}

} // namespace

FeatureSet extract_features(const Img& img, int max_side, int max_kps) {
    FeatureSet fs;
    if (!img.valid() || img.w < 32 || img.h < 32 || max_kps <= 0) return fs;

    std::vector<float> gray;
    build_gray_work(img, max_side, fs.w, fs.h, gray);
    if (fs.w < 32 || fs.h < 32) { fs.w = fs.h = 0; return fs; }

    // Lightly smooth before corner/descriptor sampling to resist sensor/JPEG noise
    std::vector<float> smooth;
    box_blur_3x3(gray, fs.w, fs.h, smooth);

    detect_fast_corners(gray, fs.w, fs.h, 14.0f, max_kps, fs.kps);
    if (fs.kps.size() < 36) {
        detect_fast_corners(gray, fs.w, fs.h, 8.0f, max_kps, fs.kps);
    }

    const auto& pairs = get_brief_pairs();
    for (auto& kp : fs.kps) {
        kp.desc.fill(0ULL);
        for (size_t i = 0; i < 256; ++i) {
            const auto& bp = pairs[i];
            float p1 = smooth[static_cast<size_t>(kp.y + bp.y1) * fs.w + (kp.x + bp.x1)];
            float p2 = smooth[static_cast<size_t>(kp.y + bp.y2) * fs.w + (kp.x + bp.x2)];
            if (p1 < p2) {
                kp.desc[i >> 6] |= (1ULL << (i & 63));
            }
        }
    }
    return fs;
}

RansacTranslation estimate_translation(const FeatureSet& a, const FeatureSet& b, float inlier_px) {
    RansacTranslation tr;
    if (!a.valid() || !b.valid()) return tr;

    // 1. Descriptor matching with Lowe ratio test + unique best target in b
    struct Match {
        int ia, ib;
        int dist;
        float dx, dy;
    };
    std::vector<Match> raw_matches;
    raw_matches.reserve(a.kps.size());
    std::vector<int> best_for_b(b.kps.size(), -1);

    for (size_t i = 0; i < a.kps.size(); ++i) {
        int d1 = 257, d2 = 257, j1 = -1;
        for (size_t j = 0; j < b.kps.size(); ++j) {
            int d = desc_hamming(a.kps[i].desc, b.kps[j].desc);
            if (d < d1) { d2 = d1; d1 = d; j1 = static_cast<int>(j); }
            else if (d < d2) { d2 = d; }
        }
        if (j1 >= 0 && d1 <= 68 && (d2 == 257 || d1 < static_cast<int>(d2 * 0.80f))) {
            int prev = best_for_b[static_cast<size_t>(j1)];
            if (prev < 0 || d1 < raw_matches[static_cast<size_t>(prev)].dist) {
                Match m;
                m.ia = static_cast<int>(i);
                m.ib = j1;
                m.dist = d1;
                m.dx = static_cast<float>(b.kps[static_cast<size_t>(j1)].x - a.kps[i].x);
                m.dy = static_cast<float>(b.kps[static_cast<size_t>(j1)].y - a.kps[i].y);
                if (prev < 0) {
                    best_for_b[static_cast<size_t>(j1)] = static_cast<int>(raw_matches.size());
                    raw_matches.push_back(m);
                } else {
                    raw_matches[static_cast<size_t>(prev)] = m;
                }
            }
        }
    }

    tr.matches = static_cast<int>(raw_matches.size());
    if (tr.matches < 4) return tr;

    // 2. Exact deterministic RANSAC consensus for 2D translation (1 match per hypothesis)
    const float thr2 = inlier_px * inlier_px;
    const size_t m_cnt = raw_matches.size();
    const size_t step = (m_cnt > 160) ? (m_cnt / 160) : 1;

    int best_in = 0;
    float best_dx = 0.0f, best_dy = 0.0f;
    for (size_t h = 0; h < m_cnt; h += step) {
        float cdx = raw_matches[h].dx;
        float cdy = raw_matches[h].dy;
        int cnt = 0;
        for (size_t k = 0; k < m_cnt; ++k) {
            float ex = raw_matches[k].dx - cdx;
            float ey = raw_matches[k].dy - cdy;
            if (ex * ex + ey * ey <= thr2) ++cnt;
        }
        if (cnt > best_in) {
            best_in = cnt;
            best_dx = cdx;
            best_dy = cdy;
        }
    }

    if (best_in < 3) return tr;

    // Refine translation by averaging inliers
    double sx = 0.0, sy = 0.0;
    int ref_cnt = 0;
    for (size_t k = 0; k < m_cnt; ++k) {
        float ex = raw_matches[k].dx - best_dx;
        float ey = raw_matches[k].dy - best_dy;
        if (ex * ex + ey * ey <= thr2) {
            sx += raw_matches[k].dx;
            sy += raw_matches[k].dy;
            ++ref_cnt;
        }
    }
    if (ref_cnt > 0) {
        best_dx = static_cast<float>(sx / ref_cnt);
        best_dy = static_cast<float>(sy / ref_cnt);
    }

    // Re-count inliers with refined model
    int final_in = 0;
    for (size_t k = 0; k < m_cnt; ++k) {
        float ex = raw_matches[k].dx - best_dx;
        float ey = raw_matches[k].dy - best_dy;
        if (ex * ex + ey * ey <= thr2) ++final_in;
    }

    float max_dim = static_cast<float>(std::max({a.w, a.h, b.w, b.h, 1}));
    float mag = std::hypot(best_dx, best_dy);
    tr.ok = true;
    tr.inliers = final_in;
    tr.inlier_ratio = static_cast<float>(final_in) / static_cast<float>(tr.matches);
    tr.dx = best_dx;
    tr.dy = best_dy;
    tr.shift_frac = mag / max_dim;
    tr.axis_purity = (mag > 1e-3f) ? (std::max(std::fabs(best_dx), std::fabs(best_dy)) / mag) : 1.0f;
    return tr;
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

bool is_panorama_pair(
    const float* a, const float* b,
    const FeatureSet* fa, const FeatureSet* fb,
    int* shift_out,
    RansacTranslation* ransac_out)
{
    if (!fa || !fb || !fa->valid() || !fb->valid()) {
        return is_panorama_pair(a, b, shift_out);
    }

    int s0 = 0;
    double r0 = match_gray64(a, b, 8, 8, &s0);
    if (r0 >= 0.90 && s0 < 6) return false; // virtually identical framing

    RansacTranslation tr = estimate_translation(*fa, *fb, 6.0f);
    if (ransac_out) *ransac_out = tr;

    // Require strong geometric consensus moving consistently along one dominant axis
    if (!tr.ok || tr.inliers < 10 || tr.inlier_ratio < 0.40f) return false;
    if (tr.shift_frac < 0.12f || tr.shift_frac > 0.75f) return false;
    if (tr.axis_purity < 0.82f) return false;

    // Cross-check coarse NCC around the RANSAC-predicted overlap shift (note opposite sign convention)
    int dx64 = static_cast<int>(std::round(-tr.dx * 64.0f / std::max(1, fa->w)));
    int dy64 = static_cast<int>(std::round(-tr.dy * 64.0f / std::max(1, fa->h)));
    double best_ncc = -1.0;
    for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
            best_ncc = std::max(best_ncc, ncc_at(a, b, 64, dx64 + ox, dy64 + oy));
        }
    }
    if (best_ncc < 0.55) return false;

    if (shift_out) *shift_out = std::max(std::abs(dx64), std::abs(dy64));
    return true;
}

} // namespace ff

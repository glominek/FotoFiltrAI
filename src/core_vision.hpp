#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ff {

// Top-down 32-bit BGRA pixel buffer (matches Windows WIC/GDI layout).
struct Img {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> bgra;

    bool valid() const { return w > 0 && h > 0 && bgra.size() >= static_cast<size_t>(w) * h * 4; }
};

// Sensitivity presets controlled from GUI: 0 = strict (fewer flagged), 1 = balanced, 2 = aggressive.
enum class Sensitivity {
    Strict = 0,     // Přísná (méně vyřazených, vyšší jistota)
    Balanced = 1,   // Vyvážená
    Aggressive = 2  // Citlivější (zachytí i méně zjevné případy)
};

struct ImageSig {
    uint64_t dhash = 0;
    uint64_t phash = 0;
    uint64_t crop_dhash = 0;
    std::array<float, 48> color4x4{}; // 4x4 average B, G, R in 0..255
    float mean_r = 0, mean_g = 0, mean_b = 0;
    float luma_std = 0;
    double aspect = 1.0;
    bool is_flat = false;
    bool valid = false;
};

struct SimilarityResult {
    bool is_match = false;
    bool borderline = false;
    int score = 0;       // 0..100
    int phash_dist = 64;
    int dhash_dist = 64;
    int crop_dist = 64;
    float color_diff = 255.0f;
};

struct SharpnessResult {
    double score = 0.0;        // Normalized 0..100+ composite score (higher = sharper)
    double subject_score = 0.0;
    double top_score = 0.0;
    double noise_est = 0.0;
    double motion_coherence = 0.0; // 0..1 (higher = uniform parallel directional smear)
    double angle_conc = 0.0;       // 0..1 (higher = edges aligned in one angle)
    bool valid = false;
    bool is_blurry = false;
    bool is_borderline = false;
    bool is_motion_blur = false;
    std::string reason;
};

enum class ExposureKind {
    Ok = 0,
    Overexposed,
    Underexposed,
    HighKeyCheck,
    LowKeyCheck
};

struct ExposureResult {
    ExposureKind kind = ExposureKind::Ok;
    double mean = 0;
    double p02 = 0, p10 = 0, p50 = 0, p90 = 0, p98 = 0;
    double over_pct = 0;       // % pixels with luma >= 250
    double under_pct = 0;      // % pixels with luma <= 6
    double rgb_clip_hi = 0;    // max channel % >= 253
    double rgb_clip_lo = 0;    // max channel % <= 2
    double dynamic_range = 0;
    bool valid = false;
    std::string reason;
};

// Box-average resize into 64x64 grayscale floats (0..255).
void build_gray64(const Img& img, std::array<float, 64 * 64>& out);

// Compute perceptual hashes + color layout signature.
ImageSig compute_signature(const Img& img);

// Compare two image signatures with sensitivity setting.
SimilarityResult compare_signatures(const ImageSig& a, const ImageSig& b, Sensitivity sens);

// Analyze sharpness, noise floor, bokeh awareness, and directional motion blur.
SharpnessResult analyze_sharpness(const Img& img, Sensitivity sens);

// Analyze luminance histogram, RGB clipping, and intentional high/low-key scenes.
ExposureResult analyze_exposure(const Img& img, const SharpnessResult* sharp, Sensitivity sens);

// Fast local quality score (0..100) for burst / best-shot ranking.
double compute_local_quality(const Img& img, const SharpnessResult& sharp, const ExposureResult& exp);

// Fast coarse-to-fine normalized cross-correlation on 64x64 grayscale grids.
// Returns best NCC in [-1, 1] and writes shift magnitude (in 64x64 cells) to shift_out.
double match_gray64(const float* a, const float* b, int rx, int ry, int* shift_out);

// Exact full-resolution NCC on 64x64 grid over shifts [-max_shift..max_shift].
// Ideal for verifying near-identical framing (macro focus stacks, brackets).
double match_gray64_exact(const float* a, const float* b, int max_shift, int* shift_out = nullptr);

// Strict check that two frames have near-identical framing for macro focus-stacking
// (rejects panoramas, pans, shifted subjects, and large brightness differences).
bool is_macro_same_framing(
    const float* a, const float* b,
    double mean_luma_a, double mean_luma_b,
    double aspect_a, double aspect_b,
    Sensitivity sens,
    double* ncc_out = nullptr,
    int* shift_out = nullptr);

// Compute 4x4 Laplacian detail map (for macro focus-stacking detection).
void compute_focus_map16(const Img& img, std::array<double, 16>& out16);

// True if focus clearly shifted from one region to another (pairwise check).
bool is_refocused_pair(const std::array<double, 16>& a, const std::array<double, 16>& b);

// True if a burst cluster of >= 2 near-identical frames genuinely shifts focus across tiles
// (at least 2 distinct shots each win at least 1 textured tile).
bool is_focus_stack_cluster(
    const std::vector<std::array<double, 16>>& focus_maps,
    Sensitivity sens,
    double* max_ratio_out = nullptr,
    int* distinct_winners_out = nullptr);

// True if two frames look like overlapping panorama frames.
bool is_panorama_pair(const float* a, const float* b, int* shift_out = nullptr);

// Disjoint-set (Union-Find) for transitive grouping of similar photos.
struct DisjointSet {
    std::vector<size_t> parent;
    std::vector<uint8_t> rank;
    explicit DisjointSet(size_t n) : parent(n), rank(n, 0) {
        for (size_t i = 0; i < n; ++i) parent[i] = i;
    }
    size_t find(size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(size_t a, size_t b) {
        a = find(a); b = find(b);
        if (a == b) return;
        if (rank[a] < rank[b]) std::swap(a, b);
        parent[b] = a;
        if (rank[a] == rank[b]) ++rank[a];
    }
};

} // namespace ff

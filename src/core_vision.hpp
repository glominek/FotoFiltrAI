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

// Compact EXIF metadata extracted from WIC (platform-independent).
struct ExifInfo {
    bool has_subsec = false;
    int subsec_ms = 0;           // 0..999 ms from SubSecTimeOriginal
    bool has_exposure_time = false;
    double exposure_time = 0.0;  // seconds (e.g. 0.01 = 1/100 s)
    bool has_fnumber = false;
    double fnumber = 0.0;        // f-stop (e.g. 2.8)
    bool has_iso = false;
    int iso = 0;
    bool has_exposure_bias = false;
    double exposure_bias = 0.0;  // EV (e.g. -2.0, 0.0, +2.0)
    bool has_focal_length = false;
    double focal_length = 0.0;   // mm
    bool has_flash = false;
    bool flash_fired = false;    // bit 0 of EXIF Flash tag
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
    int kp_inliers = -1; // -1 if keypoint verification was not run
};

struct SharpnessResult {
    double score = 0.0;            // Normalized 0..100+ composite score at 960px (higher = sharper)
    double score_half = 0.0;       // Composite score at 480px scale
    double scale_ratio = 1.0;      // score_960 / max(score_480, eps)
    double subject_score = 0.0;
    double top_score = 0.0;
    double noise_est = 0.0;
    double motion_coherence = 0.0; // 0..1 (higher = uniform parallel directional smear)
    double angle_conc = 0.0;       // 0..1 (higher = edges aligned in one angle)
    bool slow_shutter_risk = false;// true if EXIF shutter > 1/(focal*1.5) without flash
    bool valid = false;
    bool is_blurry = false;
    bool is_borderline = false;
    bool is_motion_blur = false;
    std::string reason;
};

struct Keypoint {
    int x = 0;
    int y = 0;
    float score = 0.0f;
    std::array<uint64_t, 4> desc{}; // 256-bit BRIEF-like binary descriptor on 16x16 smoothed patch
};

struct FeatureSet {
    int w = 0;
    int h = 0;
    std::vector<Keypoint> kps;
    bool valid() const { return w > 0 && h > 0 && !kps.empty(); }
};

struct RansacTranslation {
    bool ok = false;
    int matches = 0;          // Lowe ratio-test passing unique descriptor matches
    int inliers = 0;          // geometrically consistent inliers under (dx, dy)
    float inlier_ratio = 0.0f;
    float dx = 0.0f;          // b.x - a.x in FeatureSet coordinates
    float dy = 0.0f;          // b.y - a.y in FeatureSet coordinates
    float shift_frac = 0.0f;  // hypot(dx, dy) / max(w, h)
    float axis_purity = 0.0f; // max(|dx|, |dy|) / hypot(dx, dy)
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

// Compare two image signatures with sensitivity setting and optional keypoint inlier count.
// When kp_inliers >= 0 (from a small-shift match, NOT a panorama), it helps keep burst shots
// with slightly moved subjects on the same background grouped together.
SimilarityResult compare_signatures(const ImageSig& a, const ImageSig& b, Sensitivity sens, int kp_inliers = -1);

// Analyze multi-scale sharpness (960px & 480px), noise floor, bokeh awareness,
// anisotropic motion blur, and optional EXIF slow-shutter soft prior.
SharpnessResult analyze_sharpness(const Img& img, Sensitivity sens, const ExifInfo* exif = nullptr);

// Find normalized center (0..1, 0..1) of the sharpest/subject textured tile for 1:1 AI crops.
void find_focus_crop_center(const Img& img, double& out_cx, double& out_cy);

// Extract a square crop (up to crop_side x crop_side) centered on the sharpest/subject region.
Img extract_focus_crop(const Img& img, int crop_side = 512);

// Extract FAST-style corners + 256-bit BRIEF-like descriptors on a max_side (320px) grayscale copy.
FeatureSet extract_features(const Img& img, int max_side = 320, int max_kps = 220);

// Match features and estimate dominant translation (dx, dy) via deterministic RANSAC.
RansacTranslation estimate_translation(const FeatureSet& a, const FeatureSet& b, float inlier_px = 6.0f);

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

// True if a candidate series represents genuine HDR exposure bracketing.
// Uses EXIF EV bias / exposure time (at matching focal length/aperture) when available;
// falls back to strict luminance spread (>= 32, step >= 14) only when EXIF is missing.
bool is_hdr_bracket_series(
    const std::vector<double>& mean_lumas,
    const std::vector<ExifInfo>& exifs,
    bool* used_exif_out = nullptr,
    std::string* detail_out = nullptr);

// True if two frames look like overlapping panorama frames (NCC-only legacy overload).
bool is_panorama_pair(const float* a, const float* b, int* shift_out = nullptr);

// True if two frames are geometrically consistent overlapping panorama frames moving in one direction.
bool is_panorama_pair(
    const float* a, const float* b,
    const FeatureSet* fa, const FeatureSet* fb,
    int* shift_out = nullptr,
    RansacTranslation* ransac_out = nullptr);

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

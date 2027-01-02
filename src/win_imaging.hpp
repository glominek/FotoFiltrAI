#pragma once
#include "core_vision.hpp"
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace ff {

// Convert normal Windows path to \\?\ extended-length path when >= 248 chars.
std::wstring win_long_path(const std::wstring& path);

// Check supported media extension (photos & videos).
bool is_supported_media(const std::wstring& path);
bool is_video_file(const std::wstring& path);

// Decode photo via WIC with automatic EXIF orientation rotation, scaled so long side <= max_side.
// Falls back to Windows Shell thumbnail for videos / HEIC / RAW if WIC cannot decode directly.
Img load_image_bgra(const std::wstring& path, int max_side, bool allow_shell_fallback = true);

// Fast in-memory JPEG encoder via WIC (scales down if long side > max_side).
// Returns JPEG bytes (empty on failure).
std::vector<uint8_t> encode_jpeg(const Img& img, int quality = 85, int max_side = 1024);

// Read EXIF metadata (SubSecTimeOriginal, ExposureTime, FNumber, ISO, ExposureBiasValue, FocalLength, Flash) via WIC.
ExifInfo read_exif_info(const std::wstring& path);

// Extract a true 1:1 pixel crop of crop_side x crop_side centered at normalized (norm_cx, norm_cy)
// in EXIF-oriented image coordinates, without loading/scaling the whole full-res image.
Img load_image_crop_1to1(const std::wstring& path, double norm_cx, double norm_cy, int crop_side = 512);

// Read EXIF capture timestamp (FILETIME 100ns ticks, with millisecond precision when exif->has_subsec);
// falls back to last_write_time.
ULONGLONG get_capture_time(const std::wstring& path, ULONGLONG fallback_write_time, const ExifInfo* exif = nullptr);

// Compute SHA-256 hash using Windows BCrypt.
bool compute_sha256(const std::wstring& path, ULONGLONG expected_size, uint8_t out_hash[32]);

} // namespace ff

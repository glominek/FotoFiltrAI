#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "win_imaging.hpp"
#include <algorithm>
#include <bcrypt.h>
#include <cmath>
#include <cwchar>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>

namespace ff {

namespace {

bool has_ext_in(const std::wstring& path, const wchar_t* const* list) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring e = path.substr(dot + 1);
    for (size_t i = 0; list[i]; ++i) {
        if (_wcsicmp(e.c_str(), list[i]) == 0) return true;
    }
    return false;
}

static const wchar_t* const kPhotoExts[] = {
    L"jpg", L"jpeg", L"png", L"gif", L"bmp", L"tif", L"tiff", L"webp",
    L"heic", L"heif", L"avif", L"dng", L"cr2", L"cr3", L"nef", L"arw",
    L"orf", L"rw2", L"raf", L"jfif", nullptr
};

static const wchar_t* const kVideoExts[] = {
    L"mp4", L"m4v", L"mov", L"avi", L"mkv", L"wmv", L"flv", L"webm",
    L"3gp", L"mpg", L"mpeg", L"mts", L"m2ts", L"vob", nullptr
};

// Map EXIF Orientation tag (1..8) to WICBitmapTransformOptions.
WICBitmapTransformOptions exif_to_wic_transform(USHORT ori) {
    switch (ori) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

USHORT read_exif_orientation(IWICBitmapFrameDecode* frame) {
    USHORT ori = 1;
    IWICMetadataQueryReader* qr = nullptr;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&qr)) && qr) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        static const wchar_t* kQueries[] = {
            L"/app1/ifd/{ushort=274}",
            L"/ifd/{ushort=274}"
        };
        for (const wchar_t* q : kQueries) {
            if (SUCCEEDED(qr->GetMetadataByName(q, &pv))) {
                if (pv.vt == VT_UI2) { ori = pv.uiVal; }
                else if (pv.vt == VT_UI4) { ori = static_cast<USHORT>(pv.ulVal); }
                PropVariantClear(&pv);
                if (ori >= 1 && ori <= 8) break;
            }
        }
        qr->Release();
    }
    return ori;
}

bool query_meta_any(IWICMetadataQueryReader* qr, USHORT tag, bool in_exif_subifd, PROPVARIANT& out_pv) {
    wchar_t q1[64], q2[64];
    if (in_exif_subifd) {
        swprintf(q1, 64, L"/app1/ifd/exif/{ushort=%u}", static_cast<unsigned>(tag));
        swprintf(q2, 64, L"/ifd/exif/{ushort=%u}", static_cast<unsigned>(tag));
    } else {
        swprintf(q1, 64, L"/app1/ifd/{ushort=%u}", static_cast<unsigned>(tag));
        swprintf(q2, 64, L"/ifd/{ushort=%u}", static_cast<unsigned>(tag));
    }
    const wchar_t* queries[2] = { q1, q2 };
    for (const wchar_t* q : queries) {
        PropVariantInit(&out_pv);
        if (SUCCEEDED(qr->GetMetadataByName(q, &out_pv)) && out_pv.vt != VT_EMPTY) {
            return true;
        }
        PropVariantClear(&out_pv);
    }
    return false;
}

bool read_exif_urational(IWICMetadataQueryReader* qr, USHORT tag, double& out_val) {
    PROPVARIANT pv;
    if (!query_meta_any(qr, tag, true, pv)) return false;
    bool ok = false;
    if (pv.vt == VT_UI8) {
        ULONG num = pv.uhVal.LowPart;
        ULONG den = pv.uhVal.HighPart;
        if (den > 0) {
            out_val = static_cast<double>(num) / static_cast<double>(den);
            ok = true;
        }
    } else if (pv.vt == VT_I8) {
        LONG num = static_cast<LONG>(pv.hVal.LowPart);
        LONG den = static_cast<LONG>(pv.hVal.HighPart);
        if (den > 0 && num >= 0) {
            out_val = static_cast<double>(num) / static_cast<double>(den);
            ok = true;
        }
    } else if (pv.vt == VT_R8) {
        out_val = pv.dblVal;
        ok = true;
    } else if (pv.vt == VT_R4) {
        out_val = pv.fltVal;
        ok = true;
    } else if (pv.vt == VT_UI4) {
        out_val = static_cast<double>(pv.ulVal);
        ok = true;
    } else if (pv.vt == VT_UI2) {
        out_val = static_cast<double>(pv.uiVal);
        ok = true;
    }
    PropVariantClear(&pv);
    return ok && std::isfinite(out_val);
}

bool read_exif_srational(IWICMetadataQueryReader* qr, USHORT tag, double& out_val) {
    PROPVARIANT pv;
    if (!query_meta_any(qr, tag, true, pv)) return false;
    bool ok = false;
    if (pv.vt == VT_I8) {
        LONG num = static_cast<LONG>(pv.hVal.LowPart);
        LONG den = static_cast<LONG>(pv.hVal.HighPart);
        if (den != 0) {
            out_val = static_cast<double>(num) / static_cast<double>(den);
            ok = true;
        }
    } else if (pv.vt == VT_UI8) {
        // Some decoders store SRATIONAL as VT_UI8 with two's-complement 32-bit halves
        LONG num = static_cast<LONG>(pv.uhVal.LowPart);
        LONG den = static_cast<LONG>(pv.uhVal.HighPart);
        if (den != 0) {
            out_val = static_cast<double>(num) / static_cast<double>(den);
            ok = true;
        }
    } else if (pv.vt == VT_R8) {
        out_val = pv.dblVal;
        ok = true;
    } else if (pv.vt == VT_R4) {
        out_val = pv.fltVal;
        ok = true;
    } else if (pv.vt == VT_I4) {
        out_val = static_cast<double>(pv.lVal);
        ok = true;
    } else if (pv.vt == VT_I2) {
        out_val = static_cast<double>(pv.iVal);
        ok = true;
    }
    PropVariantClear(&pv);
    return ok && std::isfinite(out_val);
}

bool read_exif_ushort(IWICMetadataQueryReader* qr, USHORT tag, USHORT& out_val) {
    PROPVARIANT pv;
    if (!query_meta_any(qr, tag, true, pv)) return false;
    bool ok = false;
    if (pv.vt == VT_UI2) {
        out_val = pv.uiVal;
        ok = true;
    } else if (pv.vt == VT_UI4) {
        out_val = static_cast<USHORT>(pv.ulVal);
        ok = true;
    } else if (pv.vt == (VT_UI2 | VT_VECTOR) && pv.caui.cElems > 0 && pv.caui.pElems) {
        out_val = pv.caui.pElems[0];
        ok = true;
    } else if (pv.vt == (VT_UI4 | VT_VECTOR) && pv.caul.cElems > 0 && pv.caul.pElems) {
        out_val = static_cast<USHORT>(pv.caul.pElems[0]);
        ok = true;
    } else if (pv.vt == VT_I2 && pv.iVal >= 0) {
        out_val = static_cast<USHORT>(pv.iVal);
        ok = true;
    } else if (pv.vt == VT_I4 && pv.lVal >= 0) {
        out_val = static_cast<USHORT>(pv.lVal);
        ok = true;
    }
    PropVariantClear(&pv);
    return ok;
}

bool parse_subsec_ms(const wchar_t* s, int& out_ms) {
    if (!s) return false;
    while (*s == L' ' || *s == L'\t') ++s;
    int digits = 0;
    int val = 0;
    while (*s >= L'0' && *s <= L'9' && digits < 3) {
        val = val * 10 + (*s - L'0');
        ++digits;
        ++s;
    }
    if (digits == 0) return false;
    while (digits < 3) { val *= 10; ++digits; }
    out_ms = val;
    return true;
}

bool read_exif_subsec_ms(IWICMetadataQueryReader* qr, int& out_ms) {
    PROPVARIANT pv;
    // Tag 37521 = SubSecTimeOriginal
    if (!query_meta_any(qr, 37521, true, pv)) return false;
    bool ok = false;
    if (pv.vt == VT_LPSTR && pv.pszVal) {
        wchar_t buf[32] = {0};
        for (int i = 0; i < 31 && pv.pszVal[i]; ++i) buf[i] = static_cast<unsigned char>(pv.pszVal[i]);
        ok = parse_subsec_ms(buf, out_ms);
    } else if (pv.vt == VT_LPWSTR && pv.pwszVal) {
        ok = parse_subsec_ms(pv.pwszVal, out_ms);
    }
    PropVariantClear(&pv);
    return ok;
}

// Map normalized center (cx, cy) from EXIF-oriented output coordinates back to raw WIC frame coordinates.
void map_oriented_to_raw(USHORT ori, double cx, double cy, double& rx, double& ry) {
    switch (ori) {
        case 2: rx = 1.0 - cx; ry = cy;       break; // FlipH
        case 3: rx = 1.0 - cx; ry = 1.0 - cy; break; // Rot180
        case 4: rx = cx;       ry = 1.0 - cy; break; // FlipV
        case 5: rx = cy;       ry = cx;       break; // Rot90 + FlipH (transpose)
        case 6: rx = cy;       ry = 1.0 - cx; break; // Rot90 CW
        case 7: rx = 1.0 - cy; ry = 1.0 - cx; break; // Rot270 + FlipH
        case 8: rx = 1.0 - cy; ry = cx;       break; // Rot270 CW (90 CCW)
        default: rx = cx;      ry = cy;       break;
    }
    rx = std::clamp(rx, 0.0, 1.0);
    ry = std::clamp(ry, 0.0, 1.0);
}

Img load_shell_thumb(const std::wstring& path, int max_side) {
    Img out;
    IShellItemImageFactory* fac = nullptr;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&fac))) || !fac) return out;

    SIZE sz = { max_side, max_side };
    HBITMAP bm = nullptr;
    HRESULT hr = fac->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &bm);
    if (FAILED(hr) || !bm) {
        hr = fac->GetImage(sz, SIIGBF_THUMBNAILONLY, &bm);
    }
    fac->Release();
    if (FAILED(hr) || !bm) return out;

    BITMAP b{};
    if (!GetObjectW(bm, sizeof(b), &b) || b.bmWidth <= 0 || b.bmHeight == 0) {
        DeleteObject(bm);
        return out;
    }
    int w = b.bmWidth;
    int h = std::abs(b.bmHeight);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.bgra.resize(static_cast<size_t>(w) * h * 4);
    HDC dc = GetDC(nullptr);
    int ok = GetDIBits(dc, bm, 0, static_cast<UINT>(h), out.bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(bm);
    if (!ok) {
        out.bgra.clear();
        return out;
    }
    out.w = w;
    out.h = h;
    return out;
}

} // namespace

std::wstring win_long_path(const std::wstring& path) {
    if (path.size() < 248) return path;
    if (path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

bool is_video_file(const std::wstring& path) {
    return has_ext_in(path, kVideoExts);
}

bool is_supported_media(const std::wstring& path) {
    return has_ext_in(path, kPhotoExts) || has_ext_in(path, kVideoExts);
}

Img load_image_bgra(const std::wstring& path, int max_side, bool allow_shell_fallback) {
    Img out;
    if (max_side < 32) max_side = 32;

    if (!is_video_file(path)) {
        IWICImagingFactory* fa = nullptr;
        IWICBitmapDecoder* dec = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICBitmapSource* src = nullptr;
        IWICBitmapScaler* scaler = nullptr;
        IWICFormatConverter* conv = nullptr;
        IWICBitmapFlipRotator* rot = nullptr;

        std::wstring lp = win_long_path(path);
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fa))) && fa &&
            SUCCEEDED(fa->CreateDecoderFromFilename(lp.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && frame)
        {
            UINT W = 0, H = 0;
            if (SUCCEEDED(frame->GetSize(&W, &H)) && W > 0 && H > 0) {
                USHORT ori = read_exif_orientation(frame);
                WICBitmapTransformOptions xform = exif_to_wic_transform(ori);

                // First scale down (much faster before rotating/converting)
                double scale = static_cast<double>(max_side) / static_cast<double>(std::max(W, H));
                if (scale > 1.0) scale = 1.0;
                UINT sw = std::max<UINT>(1, static_cast<UINT>(std::round(W * scale)));
                UINT sh = std::max<UINT>(1, static_cast<UINT>(std::round(H * scale)));

                if (SUCCEEDED(fa->CreateBitmapScaler(&scaler)) &&
                    SUCCEEDED(scaler->Initialize(frame, sw, sh, WICBitmapInterpolationModeFant)))
                {
                    src = scaler;
                } else {
                    src = frame;
                }

                // Convert to 32bppBGRA
                if (SUCCEEDED(fa->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                {
                    IWICBitmapSource* final_src = conv;
                    if (xform != WICBitmapTransformRotate0 &&
                        SUCCEEDED(fa->CreateBitmapFlipRotator(&rot)) &&
                        SUCCEEDED(rot->Initialize(conv, xform)))
                    {
                        final_src = rot;
                    }
                    UINT FW = 0, FH = 0;
                    if (SUCCEEDED(final_src->GetSize(&FW, &FH)) && FW > 0 && FH > 0) {
                        size_t stride = static_cast<size_t>(FW) * 4;
                        size_t bytes = stride * FH;
                        out.bgra.resize(bytes);
                        if (SUCCEEDED(final_src->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(bytes), out.bgra.data()))) {
                            out.w = static_cast<int>(FW);
                            out.h = static_cast<int>(FH);
                        } else {
                            out.bgra.clear();
                        }
                    }
                }
            }
        }
        if (rot) rot->Release();
        if (conv) conv->Release();
        if (scaler) scaler->Release();
        if (frame) frame->Release();
        if (dec) dec->Release();
        if (fa) fa->Release();
    }

    if (!out.valid() && allow_shell_fallback) {
        out = load_shell_thumb(path, max_side);
    }
    return out;
}

std::vector<uint8_t> encode_jpeg(const Img& img, int quality, int max_side) {
    std::vector<uint8_t> jpeg;
    if (!img.valid()) return jpeg;
    quality = std::clamp(quality, 40, 96);

    IWICImagingFactory* fa = nullptr;
    IWICBitmap* bmp = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    IStream* mem = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fa))) || !fa) break;
        UINT stride = static_cast<UINT>(img.w * 4);
        UINT bytes = stride * static_cast<UINT>(img.h);
        if (FAILED(fa->CreateBitmapFromMemory(static_cast<UINT>(img.w), static_cast<UINT>(img.h),
            GUID_WICPixelFormat32bppBGRA, stride, bytes, const_cast<BYTE*>(img.bgra.data()), &bmp)) || !bmp) break;

        IWICBitmapSource* src = bmp;
        int mx = std::max(img.w, img.h);
        UINT out_w = static_cast<UINT>(img.w);
        UINT out_h = static_cast<UINT>(img.h);
        if (max_side > 0 && mx > max_side) {
            double k = static_cast<double>(max_side) / mx;
            out_w = std::max<UINT>(1, static_cast<UINT>(std::round(img.w * k)));
            out_h = std::max<UINT>(1, static_cast<UINT>(std::round(img.h * k)));
            if (SUCCEEDED(fa->CreateBitmapScaler(&scaler)) &&
                SUCCEEDED(scaler->Initialize(src, out_w, out_h, WICBitmapInterpolationModeFant))) {
                src = scaler;
            }
        }

        if (FAILED(fa->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(src, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) break;

        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)) || !mem) break;
        if (FAILED(fa->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) || !enc) break;
        if (FAILED(enc->Initialize(mem, WICBitmapEncoderNoCache))) break;
        if (FAILED(enc->CreateNewFrame(&frame, &props)) || !frame) break;

        if (props) {
            PROPBAG2 opt{};
            opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT var;
            VariantInit(&var);
            var.vt = VT_R4;
            var.fltVal = quality / 100.0f;
            props->Write(1, &opt, &var);
            VariantClear(&var);
        }
        if (FAILED(frame->Initialize(props))) break;
        if (FAILED(frame->SetSize(out_w, out_h))) break;
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        frame->SetPixelFormat(&pf);
        if (FAILED(frame->WriteSource(conv, nullptr))) break;
        if (FAILED(frame->Commit())) break;
        if (FAILED(enc->Commit())) break;

        HGLOBAL hg = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(mem, &hg)) && hg) {
            SIZE_T sz = GlobalSize(hg);
            void* ptr = GlobalLock(hg);
            if (ptr && sz > 0) {
                jpeg.assign(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + sz);
            }
            if (ptr) GlobalUnlock(hg);
        }
    } while (false);

    if (props) props->Release();
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (mem) mem->Release();
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (bmp) bmp->Release();
    if (fa) fa->Release();
    return jpeg;
}

ExifInfo read_exif_info(const std::wstring& path) {
    ExifInfo info;
    if (is_video_file(path)) return info;

    IWICImagingFactory* fa = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICMetadataQueryReader* qr = nullptr;

    std::wstring lp = win_long_path(path);
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fa))) && fa &&
        SUCCEEDED(fa->CreateDecoderFromFilename(lp.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && frame &&
        SUCCEEDED(frame->GetMetadataQueryReader(&qr)) && qr)
    {
        int subsec = 0;
        if (read_exif_subsec_ms(qr, subsec)) {
            info.has_subsec = true;
            info.subsec_ms = subsec;
        }
        double val = 0.0;
        if (read_exif_urational(qr, 33434, val) && val > 0.0) { // ExposureTime (s)
            info.has_exposure_time = true;
            info.exposure_time = val;
        }
        if (read_exif_urational(qr, 33437, val) && val > 0.0) { // FNumber
            info.has_fnumber = true;
            info.fnumber = val;
        }
        USHORT us = 0;
        if (read_exif_ushort(qr, 34855, us) && us > 0) { // ISOSpeedRatings
            info.has_iso = true;
            info.iso = static_cast<int>(us);
        }
        if (read_exif_srational(qr, 37380, val)) { // ExposureBiasValue (EV)
            info.has_exposure_bias = true;
            info.exposure_bias = val;
        }
        if (read_exif_urational(qr, 37386, val) && val > 0.0) { // FocalLength (mm)
            info.has_focal_length = true;
            info.focal_length = val;
        } else if (read_exif_ushort(qr, 41989, us) && us > 0) { // FocalLengthIn35mmFilm fallback
            info.has_focal_length = true;
            info.focal_length = static_cast<double>(us);
        }
        if (read_exif_ushort(qr, 37385, us)) { // Flash
            info.has_flash = true;
            info.flash_fired = ((us & 1u) != 0u);
        }
    }
    if (qr) qr->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (fa) fa->Release();
    return info;
}

Img load_image_crop_1to1(const std::wstring& path, double norm_cx, double norm_cy, int crop_side) {
    Img out;
    if (is_video_file(path) || crop_side < 32) return out;

    IWICImagingFactory* fa = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    IWICBitmap* crop_bmp = nullptr;
    IWICBitmapFlipRotator* rot = nullptr;

    std::wstring lp = win_long_path(path);
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fa))) && fa &&
        SUCCEEDED(fa->CreateDecoderFromFilename(lp.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && frame)
    {
        UINT W = 0, H = 0;
        if (SUCCEEDED(frame->GetSize(&W, &H)) && W > 0 && H > 0) {
            USHORT ori = read_exif_orientation(frame);
            WICBitmapTransformOptions xform = exif_to_wic_transform(ori);
            double rx = 0.5, ry = 0.5;
            map_oriented_to_raw(ori, norm_cx, norm_cy, rx, ry);

            UINT cw = std::min<UINT>(W, static_cast<UINT>(crop_side));
            UINT ch = std::min<UINT>(H, static_cast<UINT>(crop_side));
            INT x0 = static_cast<INT>(std::round(rx * W)) - static_cast<INT>(cw / 2);
            INT y0 = static_cast<INT>(std::round(ry * H)) - static_cast<INT>(ch / 2);
            x0 = std::clamp<INT>(x0, 0, static_cast<INT>(W - cw));
            y0 = std::clamp<INT>(y0, 0, static_cast<INT>(H - ch));

            if (SUCCEEDED(fa->CreateFormatConverter(&conv)) &&
                SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            {
                WICRect rc{ x0, y0, static_cast<INT>(cw), static_cast<INT>(ch) };
                size_t raw_stride = static_cast<size_t>(cw) * 4;
                size_t raw_bytes = raw_stride * ch;
                std::vector<uint8_t> raw(raw_bytes);
                if (SUCCEEDED(conv->CopyPixels(&rc, static_cast<UINT>(raw_stride), static_cast<UINT>(raw_bytes), raw.data()))) {
                    if (xform == WICBitmapTransformRotate0) {
                        out.w = static_cast<int>(cw);
                        out.h = static_cast<int>(ch);
                        out.bgra = std::move(raw);
                    } else if (SUCCEEDED(fa->CreateBitmapFromMemory(cw, ch, GUID_WICPixelFormat32bppBGRA,
                                    static_cast<UINT>(raw_stride), static_cast<UINT>(raw_bytes), raw.data(), &crop_bmp)) &&
                               SUCCEEDED(fa->CreateBitmapFlipRotator(&rot)) &&
                               SUCCEEDED(rot->Initialize(crop_bmp, xform)))
                    {
                        UINT FW = 0, FH = 0;
                        if (SUCCEEDED(rot->GetSize(&FW, &FH)) && FW > 0 && FH > 0) {
                            size_t stride = static_cast<size_t>(FW) * 4;
                            size_t bytes = stride * FH;
                            out.bgra.resize(bytes);
                            if (SUCCEEDED(rot->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(bytes), out.bgra.data()))) {
                                out.w = static_cast<int>(FW);
                                out.h = static_cast<int>(FH);
                            } else {
                                out.bgra.clear();
                            }
                        }
                    } else {
                        out.w = static_cast<int>(cw);
                        out.h = static_cast<int>(ch);
                        out.bgra = std::move(raw);
                    }
                }
            }
        }
    }
    if (rot) rot->Release();
    if (crop_bmp) crop_bmp->Release();
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (fa) fa->Release();
    return out;
}

ULONGLONG get_capture_time(const std::wstring& path, ULONGLONG fallback_write_time, const ExifInfo* exif) {
    static const PROPERTYKEY kDateTaken = {
        {0x14B81DA1, 0x0135, 0x4D31, {0x96, 0xD9, 0x6C, 0xBF, 0xC9, 0x67, 0x1A, 0x99}}, 36867
    };
    ULONGLONG t = fallback_write_time;
    bool got_exif_time = false;
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps))) && ps) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(ps->GetValue(kDateTaken, &pv)) && pv.vt == VT_FILETIME) {
            t = (static_cast<ULONGLONG>(pv.filetime.dwHighDateTime) << 32) | pv.filetime.dwLowDateTime;
            got_exif_time = true;
        }
        PropVariantClear(&pv);
        ps->Release();
    }
    if (got_exif_time && exif && exif->has_subsec && (t % 10000000ULL) == 0) {
        t += static_cast<ULONGLONG>(std::clamp(exif->subsec_ms, 0, 999)) * 10000ULL;
    }
    return t;
}

bool compute_sha256(const std::wstring& path, ULONGLONG expected_size, uint8_t out_hash[32]) {
    std::wstring lp = win_long_path(path);
    HANDLE h = CreateFileW(lp.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hsh = nullptr;
    std::vector<uint8_t> buf(1 << 20);
    DWORD got = 0;
    ULONGLONG total = 0;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hsh, nullptr, 0, nullptr, 0, 0) == 0)
    {
        for (;;) {
            if (!ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) break;
            if (got == 0) {
                ok = (total == expected_size) && (BCryptFinishHash(hsh, out_hash, 32, 0) == 0);
                break;
            }
            if (BCryptHashData(hsh, buf.data(), got, 0) != 0) break;
            total += got;
        }
    }
    if (hsh) BCryptDestroyHash(hsh);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(h);
    return ok;
}

} // namespace ff

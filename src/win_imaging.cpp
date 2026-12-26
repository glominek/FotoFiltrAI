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

ULONGLONG get_capture_time(const std::wstring& path, ULONGLONG fallback_write_time) {
    static const PROPERTYKEY kDateTaken = {
        {0x14B81DA1, 0x0135, 0x4D31, {0x96, 0xD9, 0x6C, 0xBF, 0xC9, 0x67, 0x1A, 0x99}}, 36867
    };
    ULONGLONG t = fallback_write_time;
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps))) && ps) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(ps->GetValue(kDateTaken, &pv)) && pv.vt == VT_FILETIME) {
            t = (static_cast<ULONGLONG>(pv.filetime.dwHighDateTime) << 32) | pv.filetime.dwLowDateTime;
        }
        PropVariantClear(&pv);
        ps->Release();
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

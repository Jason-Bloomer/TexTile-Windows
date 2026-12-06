// Tiling Seam Inspector - Windows Imaging Component loading/saving (TIFF, WebP, JPEG XR, DDS).
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincodec.h>
#include <objbase.h>

#include <cstring>
#include <vector>

#include "../core/image_io.h"

namespace tsi {

namespace {

std::wstring widen(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

template <class T> struct Com {
    T *p = nullptr;
    ~Com() { if (p) p->Release(); }
    T **operator&() { return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};

struct ComInit {
    HRESULT hr;
    ComInit() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComInit() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

bool factory(Com<IWICImagingFactory> &f)
{
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void **)&f));
}

bool is_gray(const GUID &g)
{
    return g == GUID_WICPixelFormatBlackWhite || g == GUID_WICPixelFormat2bppGray || g == GUID_WICPixelFormat4bppGray ||
           g == GUID_WICPixelFormat8bppGray || g == GUID_WICPixelFormat16bppGray || g == GUID_WICPixelFormat16bppGrayFixedPoint ||
           g == GUID_WICPixelFormat16bppGrayHalf || g == GUID_WICPixelFormat32bppGrayFloat || g == GUID_WICPixelFormat32bppGrayFixedPoint;
}

std::string hr_text(const char *what, HRESULT hr)
{
    char b[96];
    snprintf(b, sizeof b, "%s failed (0x%08lX)", what, (unsigned long)hr);
    return b;
}

} // namespace

bool wic_load(const std::string &path, Image &out, std::string &error)
{
    ComInit com;
    Com<IWICImagingFactory> f;
    if (!factory(f)) { error = "Windows Imaging Component is not available"; return false; }
    Com<IWICBitmapDecoder> dec;
    HRESULT hr = f->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    if (FAILED(hr)) { error = "no Windows codec can read this file"; return false; }
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(hr = dec->GetFrame(0, &frame))) { error = hr_text("GetFrame", hr); return false; }
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (!w || !h) { error = "empty image"; return false; }
    WICPixelFormatGUID fmt;
    frame->GetPixelFormat(&fmt);

    // what the file holds: channels, bits per channel, float or not, transparency
    UINT channels = 4, bpp = 32;
    BOOL alpha = TRUE;
    bool is_float = false;
    {
        Com<IWICComponentInfo> ci;
        if (SUCCEEDED(f->CreateComponentInfo(fmt, &ci))) {
            Com<IWICPixelFormatInfo> pi;
            if (SUCCEEDED(ci->QueryInterface(IID_IWICPixelFormatInfo, (void **)&pi))) {
                pi->GetChannelCount(&channels);
                pi->GetBitsPerPixel(&bpp);
            }
            Com<IWICPixelFormatInfo2> pi2;
            if (SUCCEEDED(ci->QueryInterface(IID_IWICPixelFormatInfo2, (void **)&pi2))) {
                pi2->SupportsTransparency(&alpha);
                WICPixelFormatNumericRepresentation rep;
                if (SUCCEEDED(pi2->GetNumericRepresentation(&rep))) is_float = rep == WICPixelFormatNumericRepresentationFloat;
            }
        }
    }
    const bool gray = is_gray(fmt);
    int file_ch;
    if (gray) file_ch = 1;
    else if (channels <= 1) file_ch = alpha ? 4 : 3;   // palette formats
    else file_ch = (int)std::min<UINT>(4, channels);
    if (!gray && file_ch == 4 && !alpha) file_ch = 3;
    const UINT bpc = channels ? bpp / channels : 8;

    const WICPixelFormatGUID want = is_float ? GUID_WICPixelFormat128bppRGBAFloat
                                    : (bpc > 8 ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat32bppRGBA);
    Com<IWICBitmapSource> conv;
    if (FAILED(hr = WICConvertBitmapSource(want, frame, &conv))) { error = hr_text("pixel conversion", hr); return false; }
    out = Image();
    out.alloc((int)w, (int)h);
    out.channels = file_ch;
    if (is_float) {
        out.kind = PixelKind::F32;
        hr = conv->CopyPixels(nullptr, w * 16, (UINT)(out.px.size() * 4), (BYTE *)out.px.data());
    } else if (bpc > 8) {
        out.kind = PixelKind::U16;
        std::vector<unsigned short> buf((size_t)w * h * 4);
        hr = conv->CopyPixels(nullptr, w * 8, (UINT)(buf.size() * 2), (BYTE *)buf.data());
        for (size_t i = 0; i < buf.size(); i++) out.px[i] = buf[i] / 65535.0f;
    } else {
        out.kind = PixelKind::U8;
        std::vector<unsigned char> buf((size_t)w * h * 4);
        hr = conv->CopyPixels(nullptr, w * 4, (UINT)buf.size(), buf.data());
        for (size_t i = 0; i < buf.size(); i++) out.px[i] = buf[i] / 255.0f;
    }
    if (FAILED(hr)) { error = hr_text("CopyPixels", hr); out = Image(); return false; }
    return true;
}

bool wic_save(const std::string &path, const Image &img, std::string &error)
{
    ComInit com;
    Com<IWICImagingFactory> f;
    if (!factory(f)) { error = "Windows Imaging Component is not available"; return false; }
    std::string e = ext_of(path);
    GUID container;
    if (e == "tif" || e == "tiff") container = GUID_ContainerFormatTiff;
    else if (e == "png") container = GUID_ContainerFormatPng;
    else { error = "unsupported format"; return false; }

    // pixels in a WIC-friendly source format matching the image's channels and depth
    const bool g = img.is_gray() && !img.has_alpha();
    const size_t n = img.count();
    WICPixelFormatGUID src_fmt;
    UINT stride;
    std::vector<unsigned char> bytes;
    auto clamp01 = [](float v) { return v < 0 ? 0.0f : (v > 1 ? 1.0f : v); };
    if (img.kind == PixelKind::F32) {
        src_fmt = GUID_WICPixelFormat128bppRGBAFloat;
        stride = img.w * 16;
        bytes.resize(n * 16);
        memcpy(bytes.data(), img.px.data(), n * 16);
    } else if (img.kind == PixelKind::U16) {
        if (g) {
            src_fmt = GUID_WICPixelFormat16bppGray; stride = img.w * 2; bytes.resize(n * 2);
            auto *d = (unsigned short *)bytes.data();
            for (size_t i = 0; i < n; i++) d[i] = (unsigned short)(clamp01(img.px[i * 4]) * 65535.0f + 0.5f);
        } else {
            src_fmt = img.has_alpha() ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat48bppRGB;
            int c = img.has_alpha() ? 4 : 3;
            stride = img.w * 2 * c; bytes.resize(n * 2 * c);
            auto *d = (unsigned short *)bytes.data();
            for (size_t i = 0; i < n; i++)
                for (int k = 0; k < c; k++) {
                    float v = img.is_gray() ? img.px[i * 4 + (k == 3 ? 3 : 0)] : img.px[i * 4 + k];
                    d[i * c + k] = (unsigned short)(clamp01(v) * 65535.0f + 0.5f);
                }
        }
    } else {
        if (g) {
            src_fmt = GUID_WICPixelFormat8bppGray; stride = img.w; bytes.resize(n);
            for (size_t i = 0; i < n; i++) bytes[i] = (unsigned char)(clamp01(img.px[i * 4]) * 255.0f + 0.5f);
        } else {
            src_fmt = img.has_alpha() ? GUID_WICPixelFormat32bppRGBA : GUID_WICPixelFormat24bppRGB;
            int c = img.has_alpha() ? 4 : 3;
            stride = img.w * c; bytes.resize(n * c);
            for (size_t i = 0; i < n; i++)
                for (int k = 0; k < c; k++) {
                    float v = img.is_gray() ? img.px[i * 4 + (k == 3 ? 3 : 0)] : img.px[i * 4 + k];
                    bytes[i * c + k] = (unsigned char)(clamp01(v) * 255.0f + 0.5f);
                }
        }
    }

    HRESULT hr;
    Com<IWICBitmap> bmp;
    if (FAILED(hr = f->CreateBitmapFromMemory(img.w, img.h, src_fmt, stride, (UINT)bytes.size(), bytes.data(), &bmp))) {
        error = hr_text("CreateBitmapFromMemory", hr); return false;
    }
    Com<IWICStream> stream;
    if (FAILED(hr = f->CreateStream(&stream)) || FAILED(hr = stream->InitializeFromFilename(widen(path).c_str(), GENERIC_WRITE))) {
        error = "cannot write the file (is it read-only or open elsewhere?)"; return false;
    }
    Com<IWICBitmapEncoder> enc;
    if (FAILED(hr = f->CreateEncoder(container, nullptr, &enc)) || FAILED(hr = enc->Initialize(stream, WICBitmapEncoderNoCache))) {
        error = hr_text("encoder", hr); return false;
    }
    Com<IWICBitmapFrameEncode> frame;
    Com<IPropertyBag2> props;
    if (FAILED(hr = enc->CreateNewFrame(&frame, &props))) { error = hr_text("CreateNewFrame", hr); return false; }
    if (container == GUID_ContainerFormatTiff && props) {
        PROPBAG2 opt = {};
        opt.pstrName = (LPOLESTR)L"TiffCompressionMethod";
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_UI1;
        v.bVal = WICTiffCompressionZIP;
        props->Write(1, &opt, &v);   // best effort
    }
    if (FAILED(hr = frame->Initialize(props))) { error = hr_text("frame Initialize", hr); return false; }
    frame->SetSize(img.w, img.h);
    WICPixelFormatGUID fmt = src_fmt;
    frame->SetPixelFormat(&fmt);   // the encoder may pick the closest format it supports
    Com<IWICBitmapSource> src;
    if (fmt == src_fmt) {
        bmp->QueryInterface(IID_IWICBitmapSource, (void **)&src);
    } else if (FAILED(hr = WICConvertBitmapSource(fmt, bmp, &src))) {
        error = hr_text("pixel conversion", hr); return false;
    }
    if (FAILED(hr = frame->WriteSource(src, nullptr))) { error = hr_text("WriteSource", hr); return false; }
    if (FAILED(hr = frame->Commit()) || FAILED(hr = enc->Commit())) { error = hr_text("Commit", hr); return false; }
    return true;
}

} // namespace tsi
#endif

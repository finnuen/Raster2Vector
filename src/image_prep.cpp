// Turns whatever the user dropped into exactly what the model's projector was
// built for: a 2048x2048 RGB view, aspect preserved, letterboxed on gray, with
// transparency flattened onto white. This mirrors the prep script the model
// card ships, because a different prep changes what the model sees.
//
// Decoding uses WIC, the system imaging pipeline: no third-party decoder is
// linked into the app, and EXIF orientation comes from the file's own metadata.
#include "image_prep.h"
#include "common.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace r2v {

namespace {

template <class T>
struct Com {
    T * p = nullptr;
    ~Com() { if (p) p->Release(); }
    T ** put() { return &p; }
    T *  get() const { return p; }
    T *  operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
    void reset() { if (p) { p->Release(); p = nullptr; } }
};

// Catmull-Rom, the same family as the pillow BICUBIC the model card uses.
float cubic(float v) {
    v = fabsf(v);
    if (v <= 1.0f) return 1.5f * v * v * v - 2.5f * v * v + 1.0f;
    if (v < 2.0f) return -0.5f * v * v * v + 2.5f * v * v - 4.0f * v + 2.0f;
    return 0.0f;
}

void apply_orientation(std::vector<uint8_t> & pix, int & w, int & h, int orientation) {
    if (orientation <= 1 || orientation > 8) return;

    const int C = 4; // RGBA
    std::vector<uint8_t> src = pix;
    const bool swap = orientation >= 5;
    const int nw = swap ? h : w;
    const int nh = swap ? w : h;
    pix.assign((size_t)nw * nh * C, 0);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int dx = x, dy = y;
            switch (orientation) {
                case 2: dx = w - 1 - x; dy = y; break;
                case 3: dx = w - 1 - x; dy = h - 1 - y; break;
                case 4: dx = x;         dy = h - 1 - y; break;
                case 5: dx = y;         dy = x; break;
                case 6: dx = h - 1 - y; dy = x; break;
                case 7: dx = h - 1 - y; dy = w - 1 - x; break;
                case 8: dx = y;         dy = w - 1 - x; break;
                default: break;
            }
            memcpy(&pix[((size_t)dy * nw + dx) * C], &src[((size_t)y * w + x) * C], C);
        }
    }
    w = nw;
    h = nh;
}

void resize_rgb(const uint8_t * src, int sw, int sh, uint8_t * dst, int dw, int dh) {
    std::vector<float> tmp((size_t)dw * sh * 3);
    const float sx = (float)sw / dw;
    const float sy = (float)sh / dh;

    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < dw; ++x) {
            float acc[3]{};
            float wsum = 0;
            const float fx = (x + 0.5f) * sx - 0.5f;
            const int i0 = (int)floorf(fx);
            for (int k = -1; k <= 2; ++k) {
                int idx = std::clamp(i0 + k, 0, sw - 1);
                float w = cubic(fx - (i0 + k));
                wsum += w;
                for (int c = 0; c < 3; ++c) acc[c] += w * src[((size_t)y * sw + idx) * 3 + c];
            }
            for (int c = 0; c < 3; ++c) tmp[((size_t)y * dw + x) * 3 + c] = acc[c] / wsum;
        }
    }

    for (int y = 0; y < dh; ++y) {
        const float fy = (y + 0.5f) * sy - 0.5f;
        const int j0 = (int)floorf(fy);
        for (int x = 0; x < dw; ++x) {
            float acc[3]{};
            float wsum = 0;
            for (int k = -1; k <= 2; ++k) {
                int idx = std::clamp(j0 + k, 0, sh - 1);
                float w = cubic(fy - (j0 + k));
                wsum += w;
                for (int c = 0; c < 3; ++c) acc[c] += w * tmp[((size_t)idx * dw + x) * 3 + c];
            }
            for (int c = 0; c < 3; ++c) {
                dst[((size_t)y * dw + x) * 3 + c] = (uint8_t)std::clamp(acc[c] / wsum + 0.5f, 0.0f, 255.0f);
            }
        }
    }
}

int read_orientation(IWICBitmapFrameDecode * frame) {
    int orientation = 1;
    Com<IWICMetadataQueryReader> query;
    if (!frame || FAILED(frame->GetMetadataQueryReader(query.put())) || !query) return 1;

    PROPVARIANT v;
    PropVariantInit(&v);
    // The EXIF orientation tag, as WIC names it for JPEG and TIFF frames.
    if (SUCCEEDED(query->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2) {
        orientation = (int)v.uiVal;
    }
    PropVariantClear(&v);
    return orientation;
}

} // namespace

bool prepare_image(const std::string & path, PreparedImage & out, std::string & err) {
    Com<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.put())))) {
        err = "The Windows imaging component is not available.";
        return false;
    }

    Com<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(hr) || !decoder) {
        err = "This image format cannot be decoded by Windows.";
        return false;
    }

    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put())) || !frame) {
        err = "The image has no readable frame.";
        return false;
    }

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        err = "The image has no size.";
        return false;
    }

    Com<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(conv.put())) || !conv) {
        err = "Cannot prepare the image for conversion.";
        return false;
    }
    if (FAILED(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        err = "The image cannot be converted to RGBA.";
        return false;
    }

    std::vector<uint8_t> rgba((size_t)w * h * 4);
    const UINT stride = w * 4;
    if (FAILED(conv->CopyPixels(nullptr, stride, (UINT)rgba.size(), rgba.data()))) {
        err = "The image pixels could not be read.";
        return false;
    }

    const int orientation = read_orientation(frame.get());
    if (orientation > 1) {
        int ow = (int)w, oh = (int)h;
        apply_orientation(rgba, ow, oh, orientation);
        w = (UINT)ow;
        h = (UINT)oh;
    }

    // Flatten onto white, the way the model card's prep does.
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (size_t i = 0, n = (size_t)w * h; i < n; ++i) {
        const float a = rgba[i * 4 + 3] / 255.0f;
        for (int c = 0; c < 3; ++c) {
            const float v = rgba[i * 4 + c] * a + 255.0f * (1.0f - a);
            rgb[i * 3 + c] = (uint8_t)std::clamp(v + 0.5f, 0.0f, 255.0f);
        }
    }

    // Fit inside 2048x2048 preserving aspect, then centre on gray.
    const int S = kModelImageSize;
    const float scale = std::min((float)S / (float)w, (float)S / (float)h);
    const int rw = std::max(1, (int)lroundf(w * scale));
    const int rh = std::max(1, (int)lroundf(h * scale));

    std::vector<uint8_t> scaled((size_t)rw * rh * 3);
    resize_rgb(rgb.data(), (int)w, (int)h, scaled.data(), rw, rh);

    out.width  = S;
    out.height = S;
    out.rgb.assign((size_t)S * S * 3, 127);
    const int ox = (S - rw) / 2;
    const int oy = (S - rh) / 2;
    for (int y = 0; y < rh; ++y) {
        memcpy(&out.rgb[((size_t)(oy + y) * S + ox) * 3], &scaled[(size_t)y * rw * 3], (size_t)rw * 3);
    }
    return true;
}

} // namespace r2v

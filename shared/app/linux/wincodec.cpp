// The picture decoder and scaler declared in shared/app/linux/compat/wincodec.h.

#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include <stb_image.h>

namespace {

using Pixels = IWICBitmapSource::Pixels;

uint8_t Byte(float v) { return uint8_t(std::clamp(v + 0.5f, 0.f, 255.f)); }

// The weights of the source pixels one target pixel is made of.
struct Weights {
  int first = 0;
  std::vector<float> w;
};
// Fant: the average of the source under the target pixel, or linear between pixels to enlarge.
// Cubic: Catmull-Rom, as wide as the target pixel when shrinking.
std::vector<Weights> Filter(unsigned from, unsigned to, bool cubic) {
  std::vector<Weights> out(to);
  const double ratio = double(from) / to, stretch = std::max(1.0, ratio);
  for (unsigned i = 0; i < to; ++i) {
    const double center = (i + 0.5) * ratio;
    const bool box = !cubic && ratio > 1;
    const double reach = box ? ratio / 2 : (cubic ? 2 : 1) * stretch;
    const int a = int(std::floor(center - reach)), b = int(std::ceil(center + reach));
    std::vector<double> sums(from, 0.0);
    double total = 0;
    for (int s = a; s < b; ++s) {
      double w;
      if (box) {
        w = std::max(0.0, std::min(s + 1.0, center + reach) - std::max(double(s), center - reach));
      } else {
        const double x = std::abs(s + 0.5 - center) / stretch;
        if (!cubic) w = std::max(0.0, 1 - x);
        else w = x < 1 ? 1.5 * x * x * x - 2.5 * x * x + 1 : x < 2 ? -0.5 * x * x * x + 2.5 * x * x - 4 * x + 2 : 0;
      }
      sums[size_t(std::clamp(s, 0, int(from) - 1))] += w;
      total += w;
    }
    const int first = std::clamp(a, 0, int(from) - 1), last = std::clamp(b - 1, 0, int(from) - 1);
    out[i].first = first;
    for (int s = first; s <= last; ++s) out[i].w.push_back(float(sums[size_t(s)] / total));
  }
  return out;
}

std::shared_ptr<const Pixels> Convert(const std::shared_ptr<const Pixels>& in, GUID_ format) {
  if (in->format == format) return in;
  auto out = std::make_shared<Pixels>(*in);
  out->format = format;
  for (size_t i = 0; i < out->data.size(); i += 4) {
    uint8_t* p = &out->data[i];
    for (int c = 0; c < 3; ++c)
      p[c] = format == GUID_::kPRGBA ? uint8_t((p[c] * p[3] + 127) / 255)
             : p[3]                  ? uint8_t(std::min(255, (p[c] * 255 + p[3] / 2) / p[3]))
                                     : 0;
  }
  return out;
}

template <typename T>
HRESULT Make(T** out) {
  *out = new T;
  return S_OK;
}

}  // namespace

HRESULT IWICBitmapSource::GetSize(UINT* w, UINT* h) const {
  if (!pixels) return E_FAIL;
  *w = pixels->w;
  *h = pixels->h;
  return S_OK;
}

HRESULT IWICBitmapSource::CopyPixels(const WICRect* rect, UINT stride, UINT size, BYTE* out) const {
  if (!pixels) return E_FAIL;
  const WICRect r = rect ? *rect : WICRect{0, 0, INT(pixels->w), INT(pixels->h)};
  if (r.X < 0 || r.Y < 0 || r.Width <= 0 || r.Height <= 0 || UINT(r.X + r.Width) > pixels->w ||
      UINT(r.Y + r.Height) > pixels->h || stride < UINT(r.Width) * 4 ||
      size_t(stride) * (r.Height - 1) + size_t(r.Width) * 4 > size)
    return E_INVALIDARG;
  for (INT y = 0; y < r.Height; ++y)
    std::memcpy(out + size_t(y) * stride, &pixels->data[(size_t(r.Y + y) * pixels->w + r.X) * 4], size_t(r.Width) * 4);
  return S_OK;
}

HRESULT IWICStream::InitializeFromMemory(BYTE* bytes, DWORD count) {
  data = bytes;
  size = count;
  return S_OK;
}

HRESULT IWICBitmapDecoder::GetFrame(UINT index, IWICBitmapFrameDecode** out) {
  if (index || !pixels) return E_INVALIDARG;
  *out = new IWICBitmapFrameDecode;
  (*out)->pixels = pixels;
  return S_OK;
}

HRESULT IWICFormatConverter::Initialize(IWICBitmapSource* source, GUID_ format, int, void*, double, int) {
  if (!source || !source->pixels) return E_INVALIDARG;
  pixels = Convert(source->pixels, format);
  return S_OK;
}

HRESULT IWICBitmapClipper::Initialize(IWICBitmapSource* source, const WICRect* rect) {
  if (!source || !source->pixels || !rect || rect->Width <= 0 || rect->Height <= 0) return E_INVALIDARG;
  auto out = std::make_shared<Pixels>();
  out->w = UINT(rect->Width);
  out->h = UINT(rect->Height);
  out->format = source->pixels->format;
  out->data.resize(size_t(out->w) * out->h * 4);
  const HRESULT hr = source->CopyPixels(rect, out->w * 4, UINT(out->data.size()), out->data.data());
  if (SUCCEEDED(hr)) pixels = std::move(out);
  return hr;
}

HRESULT IWICBitmapScaler::Initialize(IWICBitmapSource* source, UINT w, UINT h, WICBitmapInterpolationMode mode) {
  if (!source || !source->pixels || !w || !h) return E_INVALIDARG;
  // Premultiplied while scaling, so transparent pixels' colours don't bleed in.
  const auto in = Convert(source->pixels, GUID_::kPRGBA);
  const bool cubic = mode == WICBitmapInterpolationModeHighQualityCubic;
  const auto across = Filter(in->w, w, cubic), down = Filter(in->h, h, cubic);
  std::vector<float> rows(size_t(w) * in->h * 4);
  for (UINT y = 0; y < in->h; ++y)
    for (UINT x = 0; x < w; ++x)
      for (size_t k = 0; k < across[x].w.size(); ++k)
        for (int c = 0; c < 4; ++c)
          rows[(size_t(y) * w + x) * 4 + c] +=
              across[x].w[k] * in->data[(size_t(y) * in->w + across[x].first + k) * 4 + c];
  auto out = std::make_shared<Pixels>();
  out->w = w;
  out->h = h;
  out->format = GUID_::kPRGBA;
  out->data.resize(size_t(w) * h * 4);
  for (UINT y = 0; y < h; ++y)
    for (UINT x = 0; x < w; ++x) {
      float sum[4] = {};
      for (size_t k = 0; k < down[y].w.size(); ++k)
        for (int c = 0; c < 4; ++c) sum[c] += down[y].w[k] * rows[((down[y].first + k) * w + x) * 4 + c];
      uint8_t* p = &out->data[(size_t(y) * w + x) * 4];
      p[3] = Byte(sum[3]);
      for (int c = 0; c < 3; ++c) p[c] = std::min(Byte(sum[c]), p[3]);
    }
  pixels = Convert(out, source->pixels->format);
  return S_OK;
}

HRESULT IWICImagingFactory::CreateStream(IWICStream** out) { return Make(out); }
HRESULT IWICImagingFactory::CreateFormatConverter(IWICFormatConverter** out) { return Make(out); }
HRESULT IWICImagingFactory::CreateBitmapClipper(IWICBitmapClipper** out) { return Make(out); }
HRESULT IWICImagingFactory::CreateBitmapScaler(IWICBitmapScaler** out) { return Make(out); }

HRESULT IWICImagingFactory::CreateDecoderFromStream(IWICStream* stream, const void*, int, IWICBitmapDecoder** out) {
  if (!stream || !stream->data) return E_INVALIDARG;
  int w = 0, h = 0, channels = 0;
  stbi_uc* rgba = stbi_load_from_memory(stream->data, int(stream->size), &w, &h, &channels, 4);
  if (!rgba) return E_FAIL;
  auto pixels = std::make_shared<Pixels>();
  pixels->w = UINT(w);
  pixels->h = UINT(h);
  pixels->data.assign(rgba, rgba + size_t(w) * size_t(h) * 4);
  stbi_image_free(rgba);
  *out = new IWICBitmapDecoder;
  (*out)->pixels = std::move(pixels);
  return S_OK;
}

HRESULT IWICImagingFactory::CreateBitmapFromMemory(UINT w, UINT h, GUID_ format, UINT stride, UINT size, BYTE* data,
                                                   IWICBitmap** out) {
  if (!w || !h || stride != w * 4 || size < size_t(stride) * h) return E_INVALIDARG;
  auto pixels = std::make_shared<Pixels>();
  pixels->w = w;
  pixels->h = h;
  pixels->format = format;
  pixels->data.assign(data, data + size_t(stride) * h);
  *out = new IWICBitmap;
  (*out)->pixels = std::move(pixels);
  return S_OK;
}

HRESULT CoCreateInstance(const CLSID_&, void*, DWORD, IWICImagingFactory** out) { return Make(out); }

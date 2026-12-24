// The part of the Windows Imaging Component the game uses, over stb_image, for the native Linux
// build (see windows.h): PNG and JPEG from memory, straight or premultiplied RGBA, clip, scale.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include <windows.h>

enum class GUID_ { kRGBA, kPRGBA };
inline constexpr GUID_ GUID_WICPixelFormat32bppRGBA = GUID_::kRGBA;
inline constexpr GUID_ GUID_WICPixelFormat32bppPRGBA = GUID_::kPRGBA;
struct CLSID_ {};
inline constexpr CLSID_ CLSID_WICImagingFactory{};
enum { WICDecodeMetadataCacheOnDemand, WICDecodeMetadataCacheOnLoad };
enum { WICBitmapDitherTypeNone };
enum { WICBitmapPaletteTypeCustom };
enum WICBitmapInterpolationMode { WICBitmapInterpolationModeFant, WICBitmapInterpolationModeHighQualityCubic };
struct WICRect {
  INT X, Y, Width, Height;
};

class IUnknown {
 public:
  virtual ~IUnknown() = default;
  void AddRef() { refs_.fetch_add(1, std::memory_order_relaxed); }
  void Release() {
    if (refs_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
  }

 private:
  std::atomic<int> refs_{1};
};

class IWICBitmapSource : public IUnknown {
 public:
  HRESULT GetSize(UINT* w, UINT* h) const;
  HRESULT CopyPixels(const WICRect* rect, UINT stride, UINT size, BYTE* out) const;

  // Every source holds finished pixels: 4 bytes each, rows without padding.
  struct Pixels {
    UINT w = 0, h = 0;
    GUID_ format = GUID_::kRGBA;
    std::vector<uint8_t> data;
  };
  std::shared_ptr<const Pixels> pixels;
};

class IWICStream : public IUnknown {
 public:
  HRESULT InitializeFromMemory(BYTE* data, DWORD size);
  const BYTE* data = nullptr;
  DWORD size = 0;
};
class IWICBitmapFrameDecode : public IWICBitmapSource {};
class IWICBitmap : public IWICBitmapSource {};
class IWICBitmapDecoder : public IUnknown {
 public:
  HRESULT GetFrame(UINT index, IWICBitmapFrameDecode** out);
  std::shared_ptr<const IWICBitmapSource::Pixels> pixels;
};
class IWICFormatConverter : public IWICBitmapSource {
 public:
  HRESULT Initialize(IWICBitmapSource* source, GUID_ format, int dither, void* palette, double threshold, int type);
};
class IWICBitmapClipper : public IWICBitmapSource {
 public:
  HRESULT Initialize(IWICBitmapSource* source, const WICRect* rect);
};
class IWICBitmapScaler : public IWICBitmapSource {
 public:
  HRESULT Initialize(IWICBitmapSource* source, UINT w, UINT h, WICBitmapInterpolationMode mode);
};

class IWICImagingFactory : public IUnknown {
 public:
  HRESULT CreateStream(IWICStream** out);
  HRESULT CreateDecoderFromStream(IWICStream* stream, const void* vendor, int options, IWICBitmapDecoder** out);
  HRESULT CreateFormatConverter(IWICFormatConverter** out);
  HRESULT CreateBitmapFromMemory(UINT w, UINT h, GUID_ format, UINT stride, UINT size, BYTE* data, IWICBitmap** out);
  HRESULT CreateBitmapClipper(IWICBitmapClipper** out);
  HRESULT CreateBitmapScaler(IWICBitmapScaler** out);
};

#define IID_PPV_ARGS(p) (p)
HRESULT CoCreateInstance(const CLSID_&, void*, DWORD, IWICImagingFactory** out);

// Microsoft::WRL::ComPtr for the interfaces of wincodec.h (see ../windows.h).
#pragma once

#include <utility>

namespace Microsoft::WRL {

template <typename T>
class ComPtr {
 public:
  ComPtr() = default;
  ComPtr(const ComPtr& other) : p_(other.p_) { if (p_) p_->AddRef(); }
  ComPtr(ComPtr&& other) noexcept : p_(std::exchange(other.p_, nullptr)) {}
  template <typename U>
  ComPtr(const ComPtr<U>& other) : p_(other.Get()) { if (p_) p_->AddRef(); }
  ~ComPtr() { Reset(); }
  ComPtr& operator=(ComPtr other) noexcept {
    std::swap(p_, other.p_);
    return *this;
  }
  void Reset() {
    if (T* p = std::exchange(p_, nullptr)) p->Release();
  }
  T* Get() const { return p_; }
  T* operator->() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }
  T** operator&() {
    Reset();
    return &p_;
  }
  T** GetAddressOf() { return &p_; }

 private:
  T* p_ = nullptr;
};

}  // namespace Microsoft::WRL

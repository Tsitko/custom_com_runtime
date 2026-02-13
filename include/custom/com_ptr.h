#pragma once

#include <Unknwn.h>
#include <utility>
#include <cassert>

namespace custom {

/// Шаблонный smart pointer для COM-объектов (аналог Microsoft::WRL::ComPtr)
template <typename T>
class ComPtr {
public:
    ComPtr() noexcept : ptr_(nullptr) {}

    explicit ComPtr(T* p) noexcept : ptr_(p) {
        if (ptr_) ptr_->AddRef();
    }

    ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
        if (ptr_) ptr_->AddRef();
    }

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) {
        other.ptr_ = nullptr;
    }

    ~ComPtr() { Reset(); }

    ComPtr& operator=(const ComPtr& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            if (ptr_) ptr_->AddRef();
        }
        return *this;
    }

    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    ComPtr& operator=(std::nullptr_t) noexcept {
        Reset();
        return *this;
    }

    /// Освобождает текущий указатель
    void Reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    /// Присоединяет указатель без AddRef (принимает ownership)
    void Attach(T* p) noexcept {
        Reset();
        ptr_ = p;
    }

    /// Отсоединяет указатель без Release (передаёт ownership)
    T* Detach() noexcept {
        T* p = ptr_;
        ptr_ = nullptr;
        return p;
    }

    /// Возвращает адрес указателя для out-параметров COM
    T** GetAddressOf() noexcept {
        assert(ptr_ == nullptr && "GetAddressOf вызван на непустом ComPtr");
        return &ptr_;
    }

    /// Возвращает адрес указателя (для уже инициализированных)
    T** ReleaseAndGetAddressOf() noexcept {
        Reset();
        return &ptr_;
    }

    /// QueryInterface
    template <typename U>
    HRESULT As(ComPtr<U>& other) const noexcept {
        return ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void**>(other.ReleaseAndGetAddressOf()));
    }

    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    T& operator*() const noexcept { return *ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    T* ptr_;
};

} // namespace custom

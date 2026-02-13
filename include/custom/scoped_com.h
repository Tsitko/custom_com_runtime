#pragma once

#include <objbase.h>
#include <stdexcept>

namespace custom {

/// RAII-обёртка для CoInitializeEx / CoUninitialize
class ScopedCom {
public:
    /// Инициализирует COM в текущем потоке
    /// @param coinit — COINIT_MULTITHREADED (MTA) или COINIT_APARTMENTTHREADED (STA)
    explicit ScopedCom(DWORD coinit = COINIT_MULTITHREADED) : initialized_(false) {
        HRESULT hr = CoInitializeEx(nullptr, coinit);
        // S_OK — успешно инициализировали
        // S_FALSE — уже был инициализирован (тоже ок, но нужен CoUninitialize)
        if (hr == S_OK || hr == S_FALSE) {
            initialized_ = true;
        }
        // RPC_E_CHANGED_MODE — другой apartment mode, не вызываем CoUninitialize
    }

    ~ScopedCom() {
        if (initialized_) {
            CoUninitialize();
        }
    }

    ScopedCom(const ScopedCom&) = delete;
    ScopedCom& operator=(const ScopedCom&) = delete;

    /// Был ли COM успешно инициализирован
    bool IsInitialized() const noexcept { return initialized_; }

private:
    bool initialized_;
};

} // namespace custom

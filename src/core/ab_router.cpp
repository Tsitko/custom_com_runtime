#include <custom/ab_router.h>

namespace custom {

AbRouter::AbRouter(std::shared_ptr<IObjectPool> custom,
                   std::shared_ptr<IObjectPool> complus,
                   double customRatio)
    : custom_(std::move(custom))
    , complus_(std::move(complus)) {
    SetCustomRatio(customRatio);
}

HRESULT AbRouter::Initialize(const PoolConfig& config) {
    HRESULT hr1 = custom_->Initialize(config);
    HRESULT hr2 = complus_->Initialize(config);
    if (FAILED(hr1)) return hr1;
    if (FAILED(hr2)) return hr2;
    return S_OK;
}

HRESULT AbRouter::Acquire(DWORD timeoutMs, IPoolSession** ppSession) {
    if (!ppSession) return E_POINTER;
    *ppSession = nullptr;

    auto* backend = SelectBackend();
    bool isCustom = (backend == custom_.get());

    BackendStats& stats = isCustom ? customStats_ : complusStats_;
    stats.requests.fetch_add(1, std::memory_order_relaxed);

    HRESULT hr = backend->Acquire(timeoutMs, ppSession);

    if (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) {
        stats.timeouts.fetch_add(1, std::memory_order_relaxed);
    } else if (FAILED(hr)) {
        stats.errors.fetch_add(1, std::memory_order_relaxed);
    }

    return hr;
}

HRESULT AbRouter::Acquire(DWORD timeoutMs, AcquirePriority priority,
                           IPoolSession** ppSession) {
    if (!ppSession) return E_POINTER;
    *ppSession = nullptr;

    auto* backend = SelectBackend();
    bool isCustom = (backend == custom_.get());

    BackendStats& stats = isCustom ? customStats_ : complusStats_;
    stats.requests.fetch_add(1, std::memory_order_relaxed);

    HRESULT hr = backend->Acquire(timeoutMs, priority, ppSession);

    if (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) {
        stats.timeouts.fetch_add(1, std::memory_order_relaxed);
    } else if (FAILED(hr)) {
        stats.errors.fetch_add(1, std::memory_order_relaxed);
    }

    return hr;
}

HRESULT AbRouter::UpdateConfig(const PoolConfig& newConfig) {
    HRESULT hr1 = custom_->UpdateConfig(newConfig);
    HRESULT hr2 = complus_->UpdateConfig(newConfig);
    if (FAILED(hr1)) return hr1;
    if (FAILED(hr2)) return hr2;
    return S_OK;
}

PoolStats AbRouter::GetStatistics() const {
    // Возвращаем combined stats от обоих backend-ов
    auto s1 = custom_->GetStatistics();
    auto s2 = complus_->GetStatistics();

    PoolStats combined;
    combined.totalCreated = s1.totalCreated + s2.totalCreated;
    combined.totalDestroyed = s1.totalDestroyed + s2.totalDestroyed;
    combined.totalAcquired = s1.totalAcquired + s2.totalAcquired;
    combined.totalReleased = s1.totalReleased + s2.totalReleased;
    combined.totalErrors = s1.totalErrors + s2.totalErrors;
    combined.totalTimeouts = s1.totalTimeouts + s2.totalTimeouts;
    combined.peakActive = s1.peakActive + s2.peakActive;
    combined.currentActive = s1.currentActive + s2.currentActive;
    combined.currentIdle = s1.currentIdle + s2.currentIdle;
    combined.totalRecycled = s1.totalRecycled + s2.totalRecycled;
    combined.totalJitaActivations = s1.totalJitaActivations + s2.totalJitaActivations;
    combined.totalCompensations = s1.totalCompensations + s2.totalCompensations;
    combined.totalOrphansDetected = s1.totalOrphansDetected + s2.totalOrphansDetected;
    combined.totalHungDetected = s1.totalHungDetected + s2.totalHungDetected;
    return combined;
}

void AbRouter::Shutdown() {
    custom_->Shutdown();
    complus_->Shutdown();
}

uint64_t AbRouter::Subscribe(EventCallback callback) {
    // Подписываем на оба backend-а (возвращаем ID от custom)
    complus_->Subscribe(callback);
    return custom_->Subscribe(std::move(callback));
}

void AbRouter::Unsubscribe(uint64_t subscriptionId) {
    custom_->Unsubscribe(subscriptionId);
    complus_->Unsubscribe(subscriptionId);
}

void AbRouter::SetCustomRatio(double ratio) {
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    ratioThreshold_.store(static_cast<uint32_t>(ratio * 1000),
                          std::memory_order_relaxed);
}

double AbRouter::GetCustomRatio() const {
    return ratioThreshold_.load(std::memory_order_relaxed) / 1000.0;
}

IObjectPool* AbRouter::SelectBackend() {
    uint64_t count = counter_.fetch_add(1, std::memory_order_relaxed);
    uint32_t threshold = ratioThreshold_.load(std::memory_order_relaxed);
    if ((count % 1000) < threshold) {
        return custom_.get();
    }
    return complus_.get();
}

} // namespace custom

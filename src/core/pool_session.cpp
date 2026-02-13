#include "pool_session.h"
#include "object_pool.h"
#include <monitoring/trace_collector.h>

namespace custom {

PoolSession::PoolSession(IUnknown* obj, ObjectPool* pool, uint64_t objectId,
                         TraceContext traceCtx)
    : obj_(obj), pool_(pool), objectId_(objectId),
      traceCtx_(traceCtx), released_(false) {
}

PoolSession::~PoolSession() {
    Release();
}

HRESULT PoolSession::GetInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;

    if (released_.load()) return CO_E_RELEASED;
    if (!obj_) return E_UNEXPECTED;

    return obj_->QueryInterface(riid, ppv);
}

HRESULT PoolSession::Execute(std::function<HRESULT(IUnknown*)> fn) {
    if (!fn) return E_INVALIDARG;
    if (released_.load()) return CO_E_RELEASED;
    if (!obj_) return E_UNEXPECTED;

    auto start = std::chrono::steady_clock::now();
    HRESULT hr = fn(obj_);
    auto end = std::chrono::steady_clock::now();

    // Записываем child span для Execute
    if (pool_ && traceCtx_.IsValid()) {
        auto childCtx = traceCtx_.CreateChild();
        auto durationUs = std::chrono::duration_cast<std::chrono::microseconds>(
            end - start).count();
        TraceRecord rec;
        rec.context = childCtx;
        rec.operation = "Execute";
        rec.startTime = start;
        rec.durationUs = static_cast<uint64_t>(durationUs);
        rec.result = hr;
        rec.objectId = objectId_;
        pool_->GetTraceCollector().AddRecord(std::move(rec));
    }

    if (FAILED(hr) && compensationHandler_) {
        compensationHandler_(hr);
        if (pool_) {
            pool_->IncrementCompensations();
            pool_->GetEventDispatcher().Fire(
                {PoolEvent::CompensationFired, objectId_, hr, "Compensation handler invoked"});
        }
    }

    return hr;
}

void PoolSession::Release() {
    bool expected = false;
    if (!released_.compare_exchange_strong(expected, true)) {
        return; // Уже освобождён (защита от double-release)
    }

    // Записываем child span для Release
    if (obj_ && pool_) {
        if (traceCtx_.IsValid()) {
            auto childCtx = traceCtx_.CreateChild();
            TraceRecord rec;
            rec.context = childCtx;
            rec.operation = "Release";
            rec.startTime = std::chrono::steady_clock::now();
            rec.durationUs = 0;
            rec.result = S_OK;
            rec.objectId = objectId_;
            pool_->GetTraceCollector().AddRecord(std::move(rec));
        }

        pool_->ReturnObject(obj_);
        obj_ = nullptr;
    }
}

void PoolSession::SetCompensationHandler(std::function<void(HRESULT)> handler) {
    compensationHandler_ = std::move(handler);
}

} // namespace custom

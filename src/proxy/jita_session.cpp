#include "jita_session.h"
#include <core/object_pool.h>
#include <monitoring/trace_collector.h>

namespace custom {

JitaSession::JitaSession(ObjectPool* pool, uint64_t sessionId)
    : pool_(pool), sessionId_(sessionId), released_(false) {
}

JitaSession::~JitaSession() {
    Release();
}

HRESULT JitaSession::GetInterface(REFIID /*riid*/, void** ppv) {
    if (ppv) *ppv = nullptr;
    // JITA: объект не доступен напрямую, только через Execute()
    return E_NOTIMPL;
}

HRESULT JitaSession::Execute(std::function<HRESULT(IUnknown*)> fn) {
    if (!fn) return E_INVALIDARG;
    if (released_.load()) return CO_E_RELEASED;
    if (!pool_) return E_UNEXPECTED;

    // Acquire объект из пула
    IUnknown* obj = nullptr;
    uint64_t objectId = 0;
    TraceContext acquireCtx;
    HRESULT hr = pool_->AcquireObject(0, &obj, &objectId, &acquireCtx);
    if (FAILED(hr)) return hr;

    // Fire Activate event
    pool_->GetEventDispatcher().Fire(
        {PoolEvent::ObjectActivated, objectId, S_OK, nullptr});

    // Выполняем пользовательскую функцию
    auto execStart = std::chrono::steady_clock::now();
    hr = fn(obj);
    auto execEnd = std::chrono::steady_clock::now();

    // Записываем child span для Execute
    if (acquireCtx.IsValid()) {
        auto childCtx = acquireCtx.CreateChild();
        auto durationUs = std::chrono::duration_cast<std::chrono::microseconds>(
            execEnd - execStart).count();
        TraceRecord rec;
        rec.context = childCtx;
        rec.operation = "Execute";
        rec.startTime = execStart;
        rec.durationUs = static_cast<uint64_t>(durationUs);
        rec.result = hr;
        rec.objectId = objectId;
        pool_->GetTraceCollector().AddRecord(std::move(rec));
    }

    // Fire Deactivate event
    pool_->GetEventDispatcher().Fire(
        {PoolEvent::ObjectDeactivated, objectId, S_OK, nullptr});

    // Если ошибка — вызываем compensation и уничтожаем объект
    if (FAILED(hr)) {
        if (compensationHandler_) {
            compensationHandler_(hr);
            pool_->IncrementCompensations();
            pool_->GetEventDispatcher().Fire(
                {PoolEvent::CompensationFired, objectId, hr, "JITA compensation"});
        }

        // Fire Error event
        pool_->GetEventDispatcher().Fire(
            {PoolEvent::Error, objectId, hr, "JITA Execute failed"});
    }

    // Записываем child span для Release
    if (acquireCtx.IsValid()) {
        auto releaseCtx = acquireCtx.CreateChild();
        TraceRecord rec;
        rec.context = releaseCtx;
        rec.operation = "Release";
        rec.startTime = std::chrono::steady_clock::now();
        rec.durationUs = 0;
        rec.result = S_OK;
        rec.objectId = objectId;
        pool_->GetTraceCollector().AddRecord(std::move(rec));
    }

    // Возвращаем объект в пул
    pool_->ReturnObject(obj);

    return hr;
}

void JitaSession::Release() {
    bool expected = false;
    if (!released_.compare_exchange_strong(expected, true)) {
        return;
    }
    // JITA-сессия не держит объект — ничего не нужно возвращать
}

void JitaSession::SetCompensationHandler(std::function<void(HRESULT)> handler) {
    compensationHandler_ = std::move(handler);
}

} // namespace custom

#pragma once

#include <custom/i_pool_session.h>
#include <custom/trace_context.h>
#include <atomic>
#include <cstdint>

namespace custom {

class ObjectPool;

/// RAII-обёртка над COM-объектом из пула
class PoolSession : public IPoolSession {
public:
    PoolSession(IUnknown* obj, ObjectPool* pool, uint64_t objectId = 0,
                TraceContext traceCtx = {});
    ~PoolSession() override;

    // IPoolSession
    HRESULT GetInterface(REFIID riid, void** ppv) override;
    HRESULT Execute(std::function<HRESULT(IUnknown*)> fn) override;
    void Release() override;
    void SetCompensationHandler(std::function<void(HRESULT)> handler) override;

private:
    IUnknown* obj_;
    ObjectPool* pool_;
    uint64_t objectId_;
    TraceContext traceCtx_;
    std::atomic<bool> released_;
    std::function<void(HRESULT)> compensationHandler_;
};

} // namespace custom

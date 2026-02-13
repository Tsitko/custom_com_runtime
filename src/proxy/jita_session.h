#pragma once

#include <custom/i_pool_session.h>
#include <atomic>
#include <cstdint>

namespace custom {

class ObjectPool;

/// JITA-сессия: объект выдаётся из пула только на время вызова Execute()
/// GetInterface() не поддерживается — объект живёт только внутри Execute
class JitaSession : public IPoolSession {
public:
    JitaSession(ObjectPool* pool, uint64_t sessionId);
    ~JitaSession() override;

    // IPoolSession
    HRESULT GetInterface(REFIID riid, void** ppv) override;
    HRESULT Execute(std::function<HRESULT(IUnknown*)> fn) override;
    void Release() override;
    void SetCompensationHandler(std::function<void(HRESULT)> handler) override;

private:
    ObjectPool* pool_;
    uint64_t sessionId_;
    std::atomic<bool> released_;
    std::function<void(HRESULT)> compensationHandler_;
};

} // namespace custom

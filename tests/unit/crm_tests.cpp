#include <gtest/gtest.h>
#include <core/object_pool.h>
#include <custom/compensation.h>
#include <custom/pool_events.h>

#include <atomic>
#include <vector>

using namespace custom;

// Mock COM-объект
class CrmMockObject : public IUnknown {
public:
    CrmMockObject() : refCount_(1) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = --refCount_;
        if (count == 0) delete this;
        return count;
    }

private:
    std::atomic<ULONG> refCount_;
};

static HRESULT CreateCrmMock(IUnknown** ppObj) {
    *ppObj = new CrmMockObject();
    return S_OK;
}

class CrmTest : public ::testing::Test {
protected:
    ObjectPool pool;

    void SetUp() override {
        pool.SetFactory(CreateCrmMock);
    }
};

// --- PoolSession compensation ---

TEST_F(CrmTest, CompensationNotCalledOnSuccess) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    bool compensated = false;
    session->SetCompensationHandler([&](HRESULT) { compensated = true; });

    session->Execute([](IUnknown*) -> HRESULT { return S_OK; });
    EXPECT_FALSE(compensated);

    session->Release();
    delete session;
}

TEST_F(CrmTest, CompensationCalledOnFailure) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    HRESULT receivedHr = S_OK;
    session->SetCompensationHandler([&](HRESULT hr) { receivedHr = hr; });

    session->Execute([](IUnknown*) -> HRESULT { return E_FAIL; });
    EXPECT_EQ(E_FAIL, receivedHr);

    session->Release();
    delete session;
}

TEST_F(CrmTest, CompensationFiresEvent) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    bool compensationEventFired = false;
    uint64_t subId = pool.Subscribe([&](const PoolEventData& data) {
        if (data.event == PoolEvent::CompensationFired) {
            compensationEventFired = true;
        }
    });

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->SetCompensationHandler([](HRESULT) {});

    session->Execute([](IUnknown*) -> HRESULT { return E_FAIL; });
    EXPECT_TRUE(compensationEventFired);

    session->Release();
    delete session;
    pool.Unsubscribe(subId);
}

// --- JITA compensation ---

TEST_F(CrmTest, JitaCompensationCalledOnFailure) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    cfg.enableJita = true;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    HRESULT receivedHr = S_OK;
    session->SetCompensationHandler([&](HRESULT hr) { receivedHr = hr; });

    session->Execute([](IUnknown*) -> HRESULT { return E_ACCESSDENIED; });
    EXPECT_EQ(E_ACCESSDENIED, receivedHr);

    session->Release();
    delete session;
}

TEST_F(CrmTest, NoCompensationWithoutHandler) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    // Не устанавливаем handler — не должно быть crash
    HRESULT hr = session->Execute([](IUnknown*) -> HRESULT { return E_FAIL; });
    EXPECT_EQ(E_FAIL, hr);

    session->Release();
    delete session;
}

TEST_F(CrmTest, CompensationStatisticsTracked) {
    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->SetCompensationHandler([](HRESULT) {});

    session->Execute([](IUnknown*) -> HRESULT { return E_FAIL; });
    session->Execute([](IUnknown*) -> HRESULT { return E_ABORT; });

    auto stats = pool.GetStatistics();
    EXPECT_EQ(2u, stats.totalCompensations);

    session->Release();
    delete session;
}

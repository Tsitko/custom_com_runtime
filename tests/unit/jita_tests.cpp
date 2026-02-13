#include <gtest/gtest.h>
#include <core/object_pool.h>
#include <custom/pool_events.h>

#include <vector>
#include <thread>
#include <atomic>

using namespace custom;

// Mock COM-объект
class JitaMockObject : public IUnknown {
public:
    JitaMockObject() : refCount_(1) {}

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

static HRESULT CreateJitaMock(IUnknown** ppObj) {
    *ppObj = new JitaMockObject();
    return S_OK;
}

class JitaTest : public ::testing::Test {
protected:
    ObjectPool pool;

    void SetUp() override {
        pool.SetFactory(CreateJitaMock);
    }

    PoolConfig JitaConfig(uint32_t minSize = 2, uint32_t maxSize = 5) {
        PoolConfig cfg;
        cfg.minSize = minSize;
        cfg.maxSize = maxSize;
        cfg.acquireTimeoutMs = 1000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = true;
        return cfg;
    }
};

// --- Базовые JITA тесты ---

TEST_F(JitaTest, AcquireReturnsJitaSession) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    ASSERT_NE(nullptr, session);

    session->Release();
    delete session;
}

TEST_F(JitaTest, GetInterfaceReturnsNotImpl) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    void* ppv = nullptr;
    EXPECT_EQ(E_NOTIMPL, session->GetInterface(IID_IUnknown, &ppv));
    EXPECT_EQ(nullptr, ppv);

    session->Release();
    delete session;
}

TEST_F(JitaTest, ExecuteCallsFunction) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    bool called = false;
    HRESULT hr = session->Execute([&](IUnknown* obj) -> HRESULT {
        called = true;
        EXPECT_NE(nullptr, obj);
        return S_OK;
    });
    EXPECT_EQ(S_OK, hr);
    EXPECT_TRUE(called);

    session->Release();
    delete session;
}

TEST_F(JitaTest, ExecuteReturnsObjectAfterCall) {
    auto cfg = JitaConfig(2, 2);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    // Вызываем Execute — объект берётся и возвращается
    session->Execute([](IUnknown*) -> HRESULT { return S_OK; });

    auto stats = pool.GetStatistics();
    // После Execute объект должен быть в idle (возвращён)
    EXPECT_EQ(2u, stats.currentIdle);
    EXPECT_EQ(0u, stats.currentActive);

    session->Release();
    delete session;
}

TEST_F(JitaTest, MultipleExecutesSameSession) {
    auto cfg = JitaConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    int callCount = 0;
    for (int i = 0; i < 10; ++i) {
        HRESULT hr = session->Execute([&](IUnknown* obj) -> HRESULT {
            callCount++;
            return S_OK;
        });
        EXPECT_EQ(S_OK, hr);
    }
    EXPECT_EQ(10, callCount);

    session->Release();
    delete session;
}

TEST_F(JitaTest, ExecuteAfterReleaseReturnsError) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->Release();

    HRESULT hr = session->Execute([](IUnknown*) -> HRESULT { return S_OK; });
    EXPECT_EQ(CO_E_RELEASED, hr);

    delete session;
}

TEST_F(JitaTest, DoubleReleaseIsSafe) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->Release();
    session->Release(); // Безопасно

    delete session;
}

TEST_F(JitaTest, ExecuteWithNullFunctionReturnsError) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    EXPECT_EQ(E_INVALIDARG, session->Execute(nullptr));

    session->Release();
    delete session;
}

// --- Eventing ---

TEST_F(JitaTest, ExecuteFiresActivateDeactivateEvents) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    std::vector<PoolEvent> events;
    uint64_t subId = pool.Subscribe([&](const PoolEventData& data) {
        events.push_back(data.event);
    });

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    events.clear(); // Очищаем события создания
    session->Execute([](IUnknown*) -> HRESULT { return S_OK; });

    // Ожидаем: Acquired, Activated, Deactivated, Released
    bool hasActivate = false, hasDeactivate = false;
    for (auto e : events) {
        if (e == PoolEvent::ObjectActivated) hasActivate = true;
        if (e == PoolEvent::ObjectDeactivated) hasDeactivate = true;
    }
    EXPECT_TRUE(hasActivate);
    EXPECT_TRUE(hasDeactivate);

    session->Release();
    delete session;
    pool.Unsubscribe(subId);
}

// --- Concurrency ---

TEST_F(JitaTest, ConcurrentJitaExecute) {
    auto cfg = JitaConfig(5, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    constexpr int kThreads = 10;
    constexpr int kIterations = 50;
    std::atomic<int> errors{0};
    std::atomic<int> successes{0};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            IPoolSession* session = nullptr;
            HRESULT hr = pool.Acquire(0, &session);
            if (FAILED(hr) || !session) {
                errors.fetch_add(1);
                return;
            }

            for (int i = 0; i < kIterations; ++i) {
                hr = session->Execute([](IUnknown* obj) -> HRESULT {
                    // Проверяем что объект валидный
                    IUnknown* unk = nullptr;
                    HRESULT r = obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (SUCCEEDED(r) && unk) unk->Release();
                    return r;
                });
                if (SUCCEEDED(hr)) {
                    successes.fetch_add(1);
                } else {
                    errors.fetch_add(1);
                }
            }

            session->Release();
            delete session;
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());
    EXPECT_EQ(kThreads * kIterations, successes.load());
}

// --- JITA statistics ---

TEST_F(JitaTest, JitaActivationsTracked) {
    auto cfg = JitaConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* s1 = nullptr;
    IPoolSession* s2 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &s1));
    ASSERT_EQ(S_OK, pool.Acquire(0, &s2));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(2u, stats.totalJitaActivations);

    s1->Release(); delete s1;
    s2->Release(); delete s2;
}

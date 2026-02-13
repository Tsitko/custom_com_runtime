#include <gtest/gtest.h>
#include <custom/ab_router.h>
#include <core/object_pool.h>

#include <thread>
#include <vector>
#include <atomic>
#include <cmath>

using namespace custom;

class MockComObject : public IUnknown {
public:
    MockComObject() : refCount_(1) {}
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
        ULONG c = --refCount_;
        if (c == 0) delete this;
        return c;
    }
private:
    std::atomic<ULONG> refCount_;
};

class AbRouterTest : public ::testing::Test {
protected:
    std::shared_ptr<ObjectPool> customPool;
    std::shared_ptr<ObjectPool> complusPool;

    void SetUp() override {
        customPool = std::make_shared<ObjectPool>();
        complusPool = std::make_shared<ObjectPool>();

        customPool->SetFactory([](IUnknown** ppObj) -> HRESULT {
            *ppObj = new MockComObject();
            return S_OK;
        });
        complusPool->SetFactory([](IUnknown** ppObj) -> HRESULT {
            *ppObj = new MockComObject();
            return S_OK;
        });
    }

    PoolConfig DefaultConfig() {
        PoolConfig cfg;
        cfg.minSize = 5;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 1000;
        cfg.healthCheckIntervalMs = 0;
        return cfg;
    }
};

TEST_F(AbRouterTest, Ratio0AllComplus) {
    AbRouter router(customPool, complusPool, 0.0);

    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    for (int i = 0; i < 100; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }

    EXPECT_EQ(0u, router.GetCustomStats().requests.load());
    EXPECT_EQ(100u, router.GetComplusStats().requests.load());

    router.Shutdown();
}

TEST_F(AbRouterTest, Ratio1AllCustom) {
    AbRouter router(customPool, complusPool, 1.0);

    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    for (int i = 0; i < 100; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }

    EXPECT_EQ(100u, router.GetCustomStats().requests.load());
    EXPECT_EQ(0u, router.GetComplusStats().requests.load());

    router.Shutdown();
}

TEST_F(AbRouterTest, Ratio50Split) {
    AbRouter router(customPool, complusPool, 0.5);

    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    constexpr int kRequests = 1000;
    for (int i = 0; i < kRequests; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }

    auto customReqs = router.GetCustomStats().requests.load();
    auto complusReqs = router.GetComplusStats().requests.load();
    EXPECT_EQ(static_cast<uint64_t>(kRequests), customReqs + complusReqs);

    // ~50/50 с tolerance 10%
    double ratio = static_cast<double>(customReqs) / kRequests;
    EXPECT_NEAR(0.5, ratio, 0.1);

    router.Shutdown();
}

TEST_F(AbRouterTest, SetCustomRatioHotUpdate) {
    AbRouter router(customPool, complusPool, 0.0);

    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    // Сначала всё идёт в complus
    for (int i = 0; i < 10; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }
    EXPECT_EQ(0u, router.GetCustomStats().requests.load());

    // Переключаем на custom
    router.SetCustomRatio(1.0);

    for (int i = 0; i < 10; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }
    EXPECT_EQ(10u, router.GetCustomStats().requests.load());

    router.Shutdown();
}

TEST_F(AbRouterTest, InitializeDelegation) {
    AbRouter router(customPool, complusPool, 0.5);

    auto cfg = DefaultConfig();
    cfg.minSize = 3;
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    auto customStats = customPool->GetStatistics();
    auto complusStats = complusPool->GetStatistics();
    EXPECT_EQ(3u, customStats.totalCreated);
    EXPECT_EQ(3u, complusStats.totalCreated);

    router.Shutdown();
}

TEST_F(AbRouterTest, ShutdownDelegation) {
    AbRouter router(customPool, complusPool, 0.5);

    auto cfg = DefaultConfig();
    cfg.minSize = 2;
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    router.Shutdown();

    // Оба пула должны быть выключены
    IPoolSession* s = nullptr;
    EXPECT_TRUE(FAILED(customPool->Acquire(0, &s)));
    EXPECT_TRUE(FAILED(complusPool->Acquire(0, &s)));
}

TEST_F(AbRouterTest, PerBackendStats) {
    AbRouter router(customPool, complusPool, 0.5);

    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    // Делаем достаточно запросов для обоих backend
    constexpr int kRequests = 1000;
    for (int i = 0; i < kRequests; ++i) {
        IPoolSession* s = nullptr;
        ASSERT_EQ(S_OK, router.Acquire(0, &s));
        s->Release();
        delete s;
    }

    auto& cs = router.GetCustomStats();
    auto& ps = router.GetComplusStats();

    EXPECT_EQ(static_cast<uint64_t>(kRequests), cs.requests.load() + ps.requests.load());
    EXPECT_GT(cs.requests.load(), 0u);
    EXPECT_GT(ps.requests.load(), 0u);

    router.Shutdown();
}

TEST_F(AbRouterTest, ConcurrentSafety) {
    AbRouter router(customPool, complusPool, 0.5);

    auto cfg = DefaultConfig();
    cfg.minSize = 5;
    cfg.maxSize = 20;
    ASSERT_EQ(S_OK, router.Initialize(cfg));

    constexpr int kThreads = 8;
    constexpr int kPerThread = 50;
    std::atomic<int> errors{0};

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, kPerThread]() {
            for (int i = 0; i < kPerThread; ++i) {
                IPoolSession* s = nullptr;
                HRESULT hr = router.Acquire(5000, &s);
                if (FAILED(hr) || !s) {
                    errors.fetch_add(1);
                    continue;
                }
                s->Release();
                delete s;
            }
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());

    auto& cs = router.GetCustomStats();
    auto& ps = router.GetComplusStats();
    EXPECT_EQ(static_cast<uint64_t>(kThreads * kPerThread),
              cs.requests.load() + ps.requests.load());

    router.Shutdown();
}

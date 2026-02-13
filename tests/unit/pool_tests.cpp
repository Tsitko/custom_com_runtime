#include <gtest/gtest.h>
#include <core/object_pool.h>
#include <custom/scoped_com.h>

#include <vector>
#include <thread>
#include <atomic>
#include <chrono>

using namespace custom;

// =============================================================================
// Mock COM-объект для unit-тестов (не требует COM runtime)
// =============================================================================

class MockComObject : public IUnknown {
public:
    MockComObject() : refCount_(1), healthy_(true) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (!healthy_) return E_FAIL;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = --refCount_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    /// Пометить объект как "битый" (для тестирования health check)
    void SetUnhealthy() { healthy_ = false; }

    ULONG GetRefCount() const { return refCount_.load(); }

private:
    std::atomic<ULONG> refCount_;
    std::atomic<bool> healthy_;
};

// Фабрика mock-объектов
static HRESULT CreateMockObject(IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    *ppObj = new MockComObject();
    return S_OK;
}

// Фабрика, которая всегда возвращает ошибку
static HRESULT CreateFailingObject(IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    *ppObj = nullptr;
    return E_OUTOFMEMORY;
}

// =============================================================================
// Тесты
// =============================================================================

class PoolTest : public ::testing::Test {
protected:
    ObjectPool pool;

    void SetUp() override {
        pool.SetFactory(CreateMockObject);
    }

    PoolConfig DefaultConfig(uint32_t minSize = 2, uint32_t maxSize = 5) {
        PoolConfig cfg;
        cfg.minSize = minSize;
        cfg.maxSize = maxSize;
        cfg.acquireTimeoutMs = 1000;
        cfg.healthCheckIntervalMs = 0; // Отключаем для unit-тестов
        return cfg;
    }
};

// --- Инициализация ---

TEST_F(PoolTest, InitializeCreatesMinSizeObjects) {
    auto cfg = DefaultConfig(3, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.totalCreated);
    EXPECT_EQ(3u, stats.currentIdle);
    EXPECT_EQ(0u, stats.currentActive);
}

TEST_F(PoolTest, InitializeWithZeroMinSize) {
    auto cfg = DefaultConfig(0, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(0u, stats.totalCreated);
    EXPECT_EQ(0u, stats.currentIdle);
}

TEST_F(PoolTest, InitializeFailsIfMinGreaterThanMax) {
    auto cfg = DefaultConfig(10, 5);
    EXPECT_EQ(E_INVALIDARG, pool.Initialize(cfg));
}

TEST_F(PoolTest, InitializeFailsIfFactoryFails) {
    pool.SetFactory(CreateFailingObject);
    auto cfg = DefaultConfig(3, 5);
    EXPECT_TRUE(FAILED(pool.Initialize(cfg)));
}

TEST_F(PoolTest, DoubleInitializeFails) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));
    EXPECT_EQ(E_UNEXPECTED, pool.Initialize(cfg));
}

// --- Acquire / Release ---

TEST_F(PoolTest, AcquireReturnsSession) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    ASSERT_NE(nullptr, session);

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.currentActive);
    EXPECT_EQ(1u, stats.currentIdle);
    EXPECT_EQ(1u, stats.totalAcquired);

    session->Release();
    delete session;
}

TEST_F(PoolTest, ReleaseReturnsObjectToPool) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->Release();
    delete session;

    auto stats = pool.GetStatistics();
    EXPECT_EQ(0u, stats.currentActive);
    EXPECT_EQ(2u, stats.currentIdle);
    EXPECT_EQ(1u, stats.totalReleased);
}

TEST_F(PoolTest, AcquireCreatesNewObjectWhenIdleEmpty) {
    auto cfg = DefaultConfig(0, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.totalCreated);
    EXPECT_EQ(1u, stats.currentActive);

    session->Release();
    delete session;
}

TEST_F(PoolTest, AcquireTimesOutWhenPoolExhausted) {
    auto cfg = DefaultConfig(2, 2);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Забираем все объекты
    IPoolSession* s1 = nullptr;
    IPoolSession* s2 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &s1));
    ASSERT_EQ(S_OK, pool.Acquire(0, &s2));

    // Третий запрос — таймаут
    IPoolSession* s3 = nullptr;
    auto start = std::chrono::steady_clock::now();
    HRESULT hr = pool.Acquire(100, &s3);
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), hr);
    EXPECT_EQ(nullptr, s3);
    EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 80);

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.totalTimeouts);

    s1->Release(); delete s1;
    s2->Release(); delete s2;
}

TEST_F(PoolTest, AcquireWaitsAndSucceedsWhenObjectReturned) {
    auto cfg = DefaultConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* s1 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &s1));

    // Второй поток ждёт объект, первый возвращает через 50мс
    std::thread releaser([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        s1->Release();
        delete s1;
    });

    IPoolSession* s2 = nullptr;
    HRESULT hr = pool.Acquire(2000, &s2);
    EXPECT_EQ(S_OK, hr);
    EXPECT_NE(nullptr, s2);

    releaser.join();
    if (s2) { s2->Release(); delete s2; }
}

TEST_F(PoolTest, AcquireOnUninitializedPoolFails) {
    IPoolSession* session = nullptr;
    EXPECT_TRUE(FAILED(pool.Acquire(0, &session)));
    EXPECT_EQ(nullptr, session);
}

// --- PoolSession ---

TEST_F(PoolTest, SessionGetInterfaceWorks) {
    auto cfg = DefaultConfig(1, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    IUnknown* unk = nullptr;
    HRESULT hr = session->GetInterface(IID_IUnknown, reinterpret_cast<void**>(&unk));
    EXPECT_EQ(S_OK, hr);
    if (unk) unk->Release();

    session->Release();
    delete session;
}

TEST_F(PoolTest, SessionExecuteWorks) {
    auto cfg = DefaultConfig(1, 5);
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

TEST_F(PoolTest, SessionDoubleReleaseIsSafe) {
    auto cfg = DefaultConfig(1, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    session->Release();
    session->Release(); // Должен быть безопасным
    delete session;

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.totalReleased); // Только один Release засчитан
}

TEST_F(PoolTest, SessionAfterReleaseReturnsError) {
    auto cfg = DefaultConfig(1, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    session->Release();

    // Вызовы после Release возвращают ошибку
    IUnknown* unk = nullptr;
    EXPECT_EQ(CO_E_RELEASED, session->GetInterface(IID_IUnknown, reinterpret_cast<void**>(&unk)));
    EXPECT_EQ(CO_E_RELEASED, session->Execute([](IUnknown*) { return S_OK; }));

    delete session;
}

// --- Статистика ---

TEST_F(PoolTest, StatisticsTrackPeakActive) {
    auto cfg = DefaultConfig(3, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* sessions[3] = {};
    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(S_OK, pool.Acquire(0, &sessions[i]));
    }

    auto stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.peakActive);

    for (auto* s : sessions) { s->Release(); delete s; }

    stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.peakActive); // Пик не сбрасывается
    EXPECT_EQ(0u, stats.currentActive);
}

// --- Shutdown ---

TEST_F(PoolTest, ShutdownReleasesIdleObjects) {
    auto cfg = DefaultConfig(3, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    pool.Shutdown();

    auto stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.totalDestroyed);
    EXPECT_EQ(0u, stats.currentIdle);
}

TEST_F(PoolTest, ShutdownTwiceIsSafe) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    pool.Shutdown();
    pool.Shutdown(); // Должен быть безопасным
}

// --- Health check ---

TEST_F(PoolTest, HealthCheckRemovesBrokenObjects) {
    // Собираем ссылки на mock-объекты чтобы сломать их
    std::vector<MockComObject*> mocks;
    pool.SetFactory([&](IUnknown** ppObj) -> HRESULT {
        auto* mock = new MockComObject();
        mocks.push_back(mock);
        *ppObj = mock;
        return S_OK;
    });

    auto cfg = DefaultConfig(3, 5);
    cfg.healthCheckIntervalMs = 100;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Ломаем один объект
    ASSERT_GE(mocks.size(), 3u);
    mocks[1]->SetUnhealthy();

    // Ждём health check
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    auto stats = pool.GetStatistics();
    // Битый объект удалён, один новый создан для восполнения до minSize
    EXPECT_EQ(3u, stats.currentIdle);
    EXPECT_GE(stats.totalCreated, 4u); // 3 начальных + минимум 1 замена
    EXPECT_GE(stats.totalDestroyed, 1u);

    pool.Shutdown();
}

// --- Многопоточность ---

TEST_F(PoolTest, ConcurrentAcquireRelease) {
    auto cfg = DefaultConfig(5, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    constexpr int kThreads = 20;
    constexpr int kIterations = 50;
    std::atomic<int> errors{0};
    std::atomic<int> timeouts{0};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kIterations; ++i) {
                IPoolSession* session = nullptr;
                HRESULT hr = pool.Acquire(5000, &session);
                if (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) {
                    timeouts.fetch_add(1);
                    continue;
                }
                if (FAILED(hr) || !session) {
                    errors.fetch_add(1);
                    continue;
                }

                // Симулируем работу
                session->Execute([](IUnknown* obj) -> HRESULT {
                    IUnknown* unk = nullptr;
                    HRESULT hr = obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (SUCCEEDED(hr) && unk) unk->Release();
                    return hr;
                });

                session->Release();
                delete session;
            }
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());

    auto stats = pool.GetStatistics();
    EXPECT_LE(stats.peakActive, 5u); // Никогда не превышает maxSize
    EXPECT_EQ(stats.totalAcquired, stats.totalReleased + stats.currentActive);
}

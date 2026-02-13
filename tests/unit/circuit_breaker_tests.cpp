#include <gtest/gtest.h>
#include <core/circuit_breaker.h>
#include <core/object_pool.h>
#include <monitoring/event_dispatcher.h>

#include <thread>
#include <vector>
#include <chrono>

using namespace custom;

// Mock COM-объект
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

// =============================================================================
// CircuitBreaker unit-тесты
// =============================================================================

TEST(CircuitBreakerTest, DisabledAlwaysAllows) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = false;
    cb.Configure(cfg);

    // Даже после ошибок — разрешает
    for (int i = 0; i < 100; ++i) {
        EXPECT_TRUE(cb.AllowRequest());
        cb.RecordFailure();
    }
    EXPECT_TRUE(cb.AllowRequest());
}

TEST(CircuitBreakerTest, ClosedAllowsRequests) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 5;
    cb.Configure(cfg);

    EXPECT_EQ(CircuitBreakerState::Closed, cb.GetState());
    EXPECT_TRUE(cb.AllowRequest());
}

TEST(CircuitBreakerTest, ThresholdOpensCircuit) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 3;
    cfg.cooldownMs = 60000; // Долгий cooldown чтобы не перейти в HalfOpen
    cb.Configure(cfg);

    cb.RecordFailure();
    cb.RecordFailure();
    EXPECT_EQ(CircuitBreakerState::Closed, cb.GetState());
    EXPECT_TRUE(cb.AllowRequest());

    cb.RecordFailure(); // Третья ошибка → Open
    EXPECT_EQ(CircuitBreakerState::Open, cb.GetState());
    EXPECT_FALSE(cb.AllowRequest());
    EXPECT_EQ(1u, cb.GetTotalTrips());
}

TEST(CircuitBreakerTest, OpenRejectsRequests) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 60000;
    cb.Configure(cfg);

    cb.RecordFailure(); // → Open
    EXPECT_EQ(CircuitBreakerState::Open, cb.GetState());

    for (int i = 0; i < 10; ++i) {
        EXPECT_FALSE(cb.AllowRequest());
    }
}

TEST(CircuitBreakerTest, CooldownTransitionsToHalfOpen) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 50; // Короткий cooldown
    cfg.halfOpenMaxProbes = 1;
    cb.Configure(cfg);

    cb.RecordFailure(); // → Open
    EXPECT_EQ(CircuitBreakerState::Open, cb.GetState());

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // После cooldown — AllowRequest переводит в HalfOpen и разрешает
    EXPECT_TRUE(cb.AllowRequest());
    EXPECT_EQ(CircuitBreakerState::HalfOpen, cb.GetState());
}

TEST(CircuitBreakerTest, ProbeSuccessCloses) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 10;
    cfg.halfOpenMaxProbes = 1;
    cb.Configure(cfg);

    cb.RecordFailure(); // → Open
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cb.AllowRequest(); // → HalfOpen
    EXPECT_EQ(CircuitBreakerState::HalfOpen, cb.GetState());

    cb.RecordSuccess(); // → Closed
    EXPECT_EQ(CircuitBreakerState::Closed, cb.GetState());
    EXPECT_TRUE(cb.AllowRequest());
}

TEST(CircuitBreakerTest, ProbeFailureReopens) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 10;
    cfg.halfOpenMaxProbes = 1;
    cb.Configure(cfg);

    cb.RecordFailure(); // → Open
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cb.AllowRequest(); // → HalfOpen

    cb.RecordFailure(); // → Open (снова)
    EXPECT_EQ(CircuitBreakerState::Open, cb.GetState());
    EXPECT_EQ(2u, cb.GetTotalTrips());
}

TEST(CircuitBreakerTest, ResetToClosed) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 60000;
    cb.Configure(cfg);

    cb.RecordFailure(); // → Open
    EXPECT_EQ(CircuitBreakerState::Open, cb.GetState());

    cb.Reset();
    EXPECT_EQ(CircuitBreakerState::Closed, cb.GetState());
    EXPECT_TRUE(cb.AllowRequest());
}

TEST(CircuitBreakerTest, SuccessResetsConsecutiveErrors) {
    CircuitBreaker cb;
    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 3;
    cb.Configure(cfg);

    cb.RecordFailure();
    cb.RecordFailure();
    cb.RecordSuccess(); // Сбрасывает counter
    cb.RecordFailure();
    cb.RecordFailure();
    // 2 ошибки (не 3+2=5), circuit всё ещё Closed
    EXPECT_EQ(CircuitBreakerState::Closed, cb.GetState());
}

TEST(CircuitBreakerTest, EventsFiredOnTransitions) {
    CircuitBreaker cb;
    EventDispatcher dispatcher;

    std::vector<PoolEvent> events;
    dispatcher.Subscribe([&](const PoolEventData& evt) {
        events.push_back(evt.event);
    });

    CircuitBreakerConfig cfg;
    cfg.enabled = true;
    cfg.errorThreshold = 1;
    cfg.cooldownMs = 10;
    cfg.halfOpenMaxProbes = 1;
    cb.Configure(cfg, &dispatcher);

    cb.RecordFailure(); // → Open
    EXPECT_EQ(1u, events.size());
    EXPECT_EQ(PoolEvent::CircuitBreakerOpened, events[0]);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cb.AllowRequest(); // → HalfOpen
    EXPECT_EQ(2u, events.size());
    EXPECT_EQ(PoolEvent::CircuitBreakerHalfOpen, events[1]);

    cb.RecordSuccess(); // → Closed
    EXPECT_EQ(3u, events.size());
    EXPECT_EQ(PoolEvent::CircuitBreakerClosed, events[2]);
}

// =============================================================================
// Интеграция с ObjectPool
// =============================================================================

TEST(CircuitBreakerIntegrationTest, PoolRejectsWhenOpen) {
    ObjectPool pool;
    pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        *ppObj = new MockComObject();
        return S_OK;
    });

    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 2;
    cfg.acquireTimeoutMs = 50;
    cfg.healthCheckIntervalMs = 0;
    cfg.circuitBreakerEnabled = true;
    cfg.circuitBreakerErrorThreshold = 2;
    cfg.circuitBreakerCooldownMs = 60000;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Провоцируем таймауты чтобы CB сработал
    // Забираем все объекты
    IPoolSession* s1 = nullptr;
    IPoolSession* s2 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &s1));
    ASSERT_EQ(S_OK, pool.Acquire(0, &s2));

    // Таймауты → RecordFailure
    IPoolSession* s3 = nullptr;
    pool.Acquire(10, &s3); // timeout → failure #1
    pool.Acquire(10, &s3); // timeout → failure #2 → Open

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.circuitBreakerState); // Open

    // Теперь Acquire должен вернуть CO_E_SERVER_EXEC_FAILURE
    HRESULT hr = pool.Acquire(0, &s3);
    EXPECT_EQ(CO_E_SERVER_EXEC_FAILURE, hr);

    s1->Release(); delete s1;
    s2->Release(); delete s2;
    pool.Shutdown();
}

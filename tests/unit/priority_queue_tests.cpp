#include <gtest/gtest.h>
#include <core/object_pool.h>
#include <custom/acquire_priority.h>

#include <thread>
#include <vector>
#include <atomic>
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

class PriorityQueueTest : public ::testing::Test {
protected:
    ObjectPool pool;

    void SetUp() override {
        pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            *ppObj = new MockComObject();
            return S_OK;
        });
    }

    PoolConfig DefaultConfig(uint32_t minSize = 1, uint32_t maxSize = 1) {
        PoolConfig cfg;
        cfg.minSize = minSize;
        cfg.maxSize = maxSize;
        cfg.acquireTimeoutMs = 2000;
        cfg.healthCheckIntervalMs = 0;
        return cfg;
    }
};

TEST_F(PriorityQueueTest, HighBeforeNormal) {
    auto cfg = DefaultConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Забираем единственный объект
    IPoolSession* holder = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &holder));

    // Запускаем 2 потока: Normal и High
    std::atomic<int> normalOrder{0}, highOrder{0};
    std::atomic<int> nextOrder{1};

    std::thread normalThread([&]() {
        IPoolSession* s = nullptr;
        pool.Acquire(3000, AcquirePriority::Normal, &s);
        if (s) {
            normalOrder.store(nextOrder.fetch_add(1));
            s->Release();
            delete s;
        }
    });

    std::thread highThread([&]() {
        // Даём Normal потоку время зарегистрироваться как waiter
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        IPoolSession* s = nullptr;
        pool.Acquire(3000, AcquirePriority::High, &s);
        if (s) {
            highOrder.store(nextOrder.fetch_add(1));
            s->Release();
            delete s;
        }
    });

    // Ждём чтобы оба потока стали waiters
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // Возвращаем объект — High должен получить первым
    holder->Release();
    delete holder;

    // Ждём ещё один Return (от High waiter)
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    highThread.join();
    normalThread.join();

    // High должен получить объект раньше Normal
    EXPECT_LT(highOrder.load(), normalOrder.load());
}

TEST_F(PriorityQueueTest, NormalBeforeLow) {
    auto cfg = DefaultConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* holder = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &holder));

    std::atomic<int> normalOrder{0}, lowOrder{0};
    std::atomic<int> nextOrder{1};

    std::thread lowThread([&]() {
        IPoolSession* s = nullptr;
        pool.Acquire(3000, AcquirePriority::Low, &s);
        if (s) {
            lowOrder.store(nextOrder.fetch_add(1));
            s->Release();
            delete s;
        }
    });

    std::thread normalThread([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        IPoolSession* s = nullptr;
        pool.Acquire(3000, AcquirePriority::Normal, &s);
        if (s) {
            normalOrder.store(nextOrder.fetch_add(1));
            s->Release();
            delete s;
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    holder->Release();
    delete holder;

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    normalThread.join();
    lowThread.join();

    EXPECT_LT(normalOrder.load(), lowOrder.load());
}

TEST_F(PriorityQueueTest, DefaultPriorityBackwardsCompatibility) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Обычный Acquire (без priority) должен работать как раньше
    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));
    ASSERT_NE(nullptr, session);

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.totalAcquired);

    session->Release();
    delete session;
}

TEST_F(PriorityQueueTest, TimeoutWithPriority) {
    auto cfg = DefaultConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* holder = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &holder));

    // Low priority с коротким таймаутом
    IPoolSession* s = nullptr;
    auto start = std::chrono::steady_clock::now();
    HRESULT hr = pool.Acquire(100, AcquirePriority::Low, &s);
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), hr);
    EXPECT_EQ(nullptr, s);
    EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 80);

    holder->Release();
    delete holder;
}

TEST_F(PriorityQueueTest, PriorityStatsTracking) {
    auto cfg = DefaultConfig(3, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* s1 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, AcquirePriority::High, &s1));

    IPoolSession* s2 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, AcquirePriority::Low, &s2));

    IPoolSession* s3 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, AcquirePriority::Normal, &s3));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.totalHighPriorityAcquires);
    EXPECT_EQ(1u, stats.totalLowPriorityAcquires);

    s1->Release(); delete s1;
    s2->Release(); delete s2;
    s3->Release(); delete s3;
}

TEST_F(PriorityQueueTest, ConcurrentMultiPriority) {
    auto cfg = DefaultConfig(2, 3);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    constexpr int kThreads = 10;
    constexpr int kIterations = 20;
    std::atomic<int> errors{0};

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        auto priority = static_cast<AcquirePriority>(t % 3);
        threads.emplace_back([&, priority, kIterations]() {
            for (int i = 0; i < kIterations; ++i) {
                IPoolSession* session = nullptr;
                HRESULT hr = pool.Acquire(5000, priority, &session);
                if (FAILED(hr) || !session) {
                    errors.fetch_add(1);
                    continue;
                }
                session->Execute([](IUnknown*) { return S_OK; });
                session->Release();
                delete session;
            }
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());
    auto stats = pool.GetStatistics();
    EXPECT_EQ(stats.totalAcquired, stats.totalReleased + stats.currentActive);
}

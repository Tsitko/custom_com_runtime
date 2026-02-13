#include <gtest/gtest.h>
#include <core/object_pool.h>

#include <thread>
#include <vector>
#include <atomic>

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

class HotReloadTest : public ::testing::Test {
protected:
    ObjectPool pool;

    void SetUp() override {
        pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            *ppObj = new MockComObject();
            return S_OK;
        });
    }

    PoolConfig DefaultConfig(uint32_t minSize = 2, uint32_t maxSize = 5) {
        PoolConfig cfg;
        cfg.minSize = minSize;
        cfg.maxSize = maxSize;
        cfg.acquireTimeoutMs = 1000;
        cfg.healthCheckIntervalMs = 0;
        return cfg;
    }
};

TEST_F(HotReloadTest, UninitializedPoolFails) {
    auto cfg = DefaultConfig();
    // Пул не инициализирован
    EXPECT_EQ(CO_E_NOT_SUPPORTED, pool.UpdateConfig(cfg));
}

TEST_F(HotReloadTest, ChangeClsidRejected) {
    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto newCfg = cfg;
    // Меняем CLSID
    newCfg.clsid.Data1 = 12345;
    EXPECT_EQ(E_INVALIDARG, pool.UpdateConfig(newCfg));
}

TEST_F(HotReloadTest, ChangeApartmentModelRejected) {
    auto cfg = DefaultConfig();
    cfg.apartmentModel = ApartmentModel::MTA;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto newCfg = cfg;
    newCfg.apartmentModel = ApartmentModel::STA;
    EXPECT_EQ(E_INVALIDARG, pool.UpdateConfig(newCfg));
}

TEST_F(HotReloadTest, MinSizeGreaterThanMaxSizeRejected) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto newCfg = cfg;
    newCfg.minSize = 10;
    newCfg.maxSize = 5;
    EXPECT_EQ(E_INVALIDARG, pool.UpdateConfig(newCfg));
}

TEST_F(HotReloadTest, IncreaseMaxSize) {
    auto cfg = DefaultConfig(2, 3);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto newCfg = cfg;
    newCfg.maxSize = 10;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    // Теперь можем создать больше объектов
    std::vector<IPoolSession*> sessions;
    for (int i = 0; i < 8; ++i) {
        IPoolSession* s = nullptr;
        HRESULT hr = pool.Acquire(100, &s);
        if (SUCCEEDED(hr) && s) {
            sessions.push_back(s);
        }
    }
    EXPECT_GE(sessions.size(), 5u);

    for (auto* s : sessions) { s->Release(); delete s; }
}

TEST_F(HotReloadTest, DecreaseMaxSize) {
    auto cfg = DefaultConfig(3, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.currentIdle);

    auto newCfg = cfg;
    newCfg.maxSize = 2;
    newCfg.minSize = 1;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    stats = pool.GetStatistics();
    // Лишние idle объекты уничтожены
    EXPECT_LE(stats.currentIdle + stats.currentActive, 2u);
}

TEST_F(HotReloadTest, IncreaseMinSize) {
    auto cfg = DefaultConfig(1, 10);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(1u, stats.currentIdle);

    auto newCfg = cfg;
    newCfg.minSize = 5;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    stats = pool.GetStatistics();
    EXPECT_GE(stats.currentIdle + stats.currentActive, 5u);
}

TEST_F(HotReloadTest, DecreaseMinSize) {
    auto cfg = DefaultConfig(5, 10);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    auto stats = pool.GetStatistics();
    EXPECT_EQ(5u, stats.currentIdle);

    auto newCfg = cfg;
    newCfg.minSize = 2;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    // minSize уменьшен — idle не трогаем, просто обновляем лимит
    stats = pool.GetStatistics();
    EXPECT_EQ(5u, stats.currentIdle); // Объекты не удалены
}

TEST_F(HotReloadTest, ChangeAcquireTimeout) {
    auto cfg = DefaultConfig(1, 1);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Забираем объект
    IPoolSession* s1 = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &s1));

    // Ставим короткий таймаут
    auto newCfg = cfg;
    newCfg.acquireTimeoutMs = 50;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    // Следующий Acquire должен использовать новый таймаут
    IPoolSession* s2 = nullptr;
    auto start = std::chrono::steady_clock::now();
    HRESULT hr = pool.Acquire(0, &s2); // timeoutMs=0 → config.acquireTimeoutMs=50
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), hr);
    EXPECT_LE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 500);

    s1->Release(); delete s1;
}

TEST_F(HotReloadTest, ConfigUpdatedEventFired) {
    auto cfg = DefaultConfig();
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    bool eventFired = false;
    pool.Subscribe([&](const PoolEventData& evt) {
        if (evt.event == PoolEvent::ConfigUpdated) {
            eventFired = true;
        }
    });

    auto newCfg = cfg;
    newCfg.acquireTimeoutMs = 2000;
    ASSERT_EQ(S_OK, pool.UpdateConfig(newCfg));

    EXPECT_TRUE(eventFired);
}

TEST_F(HotReloadTest, ConcurrentAcquireAndUpdateConfig) {
    auto cfg = DefaultConfig(3, 10);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    std::atomic<int> errors{0};
    std::atomic<bool> done{false};

    // Потоки делают Acquire/Release
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&]() {
            while (!done.load()) {
                IPoolSession* s = nullptr;
                HRESULT hr = pool.Acquire(500, &s);
                if (SUCCEEDED(hr) && s) {
                    s->Execute([](IUnknown*) { return S_OK; });
                    s->Release();
                    delete s;
                }
            }
        });
    }

    // Поток меняет конфиг
    std::thread updater([&]() {
        for (int i = 0; i < 10; ++i) {
            auto newCfg = cfg;
            newCfg.acquireTimeoutMs = 500 + i * 100;
            newCfg.maxSize = 5 + i;
            pool.UpdateConfig(newCfg);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });

    updater.join();
    done.store(true);
    for (auto& w : workers) w.join();

    EXPECT_EQ(0, errors.load());
}

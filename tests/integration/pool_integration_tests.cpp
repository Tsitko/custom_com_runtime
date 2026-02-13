#include <gtest/gtest.h>
#include <core/object_pool.h>
#include <custom/scoped_com.h>
#include <custom/com_ptr.h>

#include <vector>
#include <thread>
#include <atomic>
#include <chrono>

// MSXML2.DOMDocument.6.0 — всегда доступен на Windows
#include <msxml6.h>
#pragma comment(lib, "msxml6.lib")

using namespace custom;

// CLSID для MSXML2.DOMDocument.6.0
// {88d96a05-f192-11d4-a65f-0040963251e5}
static const CLSID CLSID_DOMDocument60 =
    {0x88d96a05, 0xf192, 0x11d4, {0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5}};

class PoolIntegrationTest : public ::testing::Test {
protected:
    ScopedCom com_{COINIT_MULTITHREADED};
    ObjectPool pool;

    PoolConfig DefaultConfig(uint32_t minSize = 2, uint32_t maxSize = 10) {
        PoolConfig cfg;
        cfg.clsid = CLSID_DOMDocument60;
        cfg.minSize = minSize;
        cfg.maxSize = maxSize;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        return cfg;
    }
};

TEST_F(PoolIntegrationTest, InitializeWithRealCOM) {
    auto cfg = DefaultConfig(3, 10);
    HRESULT hr = pool.Initialize(cfg);
    ASSERT_EQ(S_OK, hr) << "Не удалось создать MSXML2.DOMDocument.6.0 объекты";

    auto stats = pool.GetStatistics();
    EXPECT_EQ(3u, stats.totalCreated);
    EXPECT_EQ(3u, stats.currentIdle);
}

TEST_F(PoolIntegrationTest, AcquireAndCallMethod) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    // Вызываем метод через Execute
    HRESULT hr = session->Execute([](IUnknown* obj) -> HRESULT {
        IXMLDOMDocument* doc = nullptr;
        HRESULT hr = obj->QueryInterface(__uuidof(IXMLDOMDocument),
                                         reinterpret_cast<void**>(&doc));
        if (FAILED(hr)) return hr;

        // Загружаем простой XML
        VARIANT_BOOL success = VARIANT_FALSE;
        BSTR xml = SysAllocString(L"<root><item>test</item></root>");
        hr = doc->loadXML(xml, &success);
        SysFreeString(xml);

        EXPECT_EQ(VARIANT_TRUE, success);
        doc->Release();
        return hr;
    });

    EXPECT_EQ(S_OK, hr);
    session->Release();
    delete session;
}

TEST_F(PoolIntegrationTest, AcquireReleaseCycle) {
    auto cfg = DefaultConfig(2, 5);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Повторяем acquire-release 100 раз
    for (int i = 0; i < 100; ++i) {
        IPoolSession* session = nullptr;
        ASSERT_EQ(S_OK, pool.Acquire(0, &session)) << "Итерация " << i;

        HRESULT hr = session->Execute([](IUnknown* obj) -> HRESULT {
            IUnknown* unk = nullptr;
            HRESULT hr = obj->QueryInterface(IID_IUnknown, (void**)&unk);
            if (SUCCEEDED(hr)) unk->Release();
            return hr;
        });
        EXPECT_EQ(S_OK, hr);

        session->Release();
        delete session;
    }

    auto stats = pool.GetStatistics();
    EXPECT_EQ(100u, stats.totalAcquired);
    EXPECT_EQ(100u, stats.totalReleased);
    EXPECT_EQ(0u, stats.totalErrors);
}

TEST_F(PoolIntegrationTest, ConcurrentLoad) {
    auto cfg = DefaultConfig(5, 10);
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    constexpr int kThreads = 50;
    constexpr int kIterations = 20;
    std::atomic<int> errors{0};
    std::atomic<int> successes{0};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            // Каждый поток инициализирует COM для себя
            ScopedCom threadCom(COINIT_MULTITHREADED);

            for (int i = 0; i < kIterations; ++i) {
                IPoolSession* session = nullptr;
                HRESULT hr = pool.Acquire(10000, &session);
                if (FAILED(hr) || !session) {
                    errors.fetch_add(1);
                    continue;
                }

                hr = session->Execute([](IUnknown* obj) -> HRESULT {
                    IXMLDOMDocument* doc = nullptr;
                    HRESULT hr = obj->QueryInterface(__uuidof(IXMLDOMDocument),
                                                     reinterpret_cast<void**>(&doc));
                    if (FAILED(hr)) return hr;

                    VARIANT_BOOL success = VARIANT_FALSE;
                    BSTR xml = SysAllocString(L"<data>value</data>");
                    hr = doc->loadXML(xml, &success);
                    SysFreeString(xml);
                    doc->Release();
                    return hr;
                });

                if (SUCCEEDED(hr)) {
                    successes.fetch_add(1);
                } else {
                    errors.fetch_add(1);
                }

                session->Release();
                delete session;
            }
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());
    EXPECT_EQ(kThreads * kIterations, successes.load());

    auto stats = pool.GetStatistics();
    EXPECT_LE(stats.peakActive, 10u);
}

TEST_F(PoolIntegrationTest, HealthCheckWithRealObjects) {
    auto cfg = DefaultConfig(3, 5);
    cfg.healthCheckIntervalMs = 200;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Ждём несколько циклов health check
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    auto stats = pool.GetStatistics();
    // Все объекты здоровы — ничего не должно быть удалено
    EXPECT_EQ(3u, stats.currentIdle);
    EXPECT_EQ(0u, stats.currentActive);
    EXPECT_EQ(3u, stats.totalCreated); // Не было пересозданий

    pool.Shutdown();
}

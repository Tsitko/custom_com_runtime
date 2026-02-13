#include <core/object_pool.h>
#include <platform/apartment_manager.h>
#include <monitoring/event_dispatcher.h>
#include <custom/scoped_com.h>

#include <chrono>
#include <vector>
#include <thread>
#include <algorithm>
#include <numeric>
#include <cstdio>
#include <atomic>
#include <functional>

using namespace custom;

// =============================================================================
// Mock COM-объект для изолированных бенчмарков (без внешних зависимостей)
// =============================================================================
class BenchMockObject : public IUnknown {
public:
    BenchMockObject() : refCount_(1) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG rc = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (rc == 0) delete this;
        return rc;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

private:
    std::atomic<ULONG> refCount_;
};

static HRESULT CreateBenchMock(IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    *ppObj = new BenchMockObject();
    return S_OK;
}

// =============================================================================
// Вспомогательные функции для статистики (аналогично Phase 1)
// =============================================================================
struct LatencyStats {
    double avgUs;
    double p50Us;
    double p99Us;
    double minUs;
    double maxUs;
};

static LatencyStats CalcStats(std::vector<double>& samples) {
    if (samples.empty()) return {};
    std::sort(samples.begin(), samples.end());
    double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    size_t n = samples.size();
    return {
        sum / n,
        samples[n / 2],
        samples[static_cast<size_t>(n * 0.99)],
        samples.front(),
        samples.back()
    };
}

static void PrintStats(const char* label, const LatencyStats& s, int count) {
    printf("  %-40s | %6d ops | avg=%7.1f us | p50=%7.1f us "
           "| p99=%7.1f us | min=%7.1f us | max=%7.1f us\n",
           label, count, s.avgUs, s.p50Us, s.p99Us, s.minUs, s.maxUs);
}

static void PrintSeparator() {
    printf("  ----------------------------------------------------------"
           "------------------------------------------------------------\n");
}

// =============================================================================
// Бенчмарк 1: Direct pool access vs JITA overhead
// Сравнение: обычная сессия (объект удерживается) vs JITA (acquire/release на каждый Execute)
// =============================================================================
static void BenchmarkDirectVsJita(int iterations) {
    printf("\n=== Бенчмарк 1: Direct Pool Access vs JITA (iterations=%d) ===\n\n",
           iterations);

    // --- Direct (enableJita=false) ---
    {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = false;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация direct-пула (hr=0x%08lx)\n", hr);
            return;
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            IPoolSession* s = nullptr;
            pool.Acquire(0, &s);
            if (s) {
                s->Execute([](IUnknown*) { return S_OK; });
                s->Release();
                delete s;
            }
        }

        // Замер: Acquire + Execute + Release
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IPoolSession* session = nullptr;
            hr = pool.Acquire(0, &session);
            if (SUCCEEDED(hr) && session) {
                session->Execute([](IUnknown* obj) -> HRESULT {
                    IUnknown* unk = nullptr;
                    obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (unk) unk->Release();
                    return S_OK;
                });
                session->Release();
                delete session;
            }

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats("Direct: Acquire+Execute+Release", stats, iterations);

        auto ps = pool.GetStatistics();
        printf("  [Direct] totalAcquired=%llu totalReleased=%llu "
               "totalJitaActivations=%llu\n",
               ps.totalAcquired, ps.totalReleased, ps.totalJitaActivations);

        pool.Shutdown();
    }

    // --- JITA (enableJita=true) ---
    {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = true;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация JITA-пула (hr=0x%08lx)\n", hr);
            return;
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            IPoolSession* s = nullptr;
            pool.Acquire(0, &s);
            if (s) {
                s->Execute([](IUnknown*) { return S_OK; });
                s->Release();
                delete s;
            }
        }

        // Замер: Acquire(JITA) + Execute(acquire_internal+call+release_internal) + Release
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IPoolSession* session = nullptr;
            hr = pool.Acquire(0, &session);
            if (SUCCEEDED(hr) && session) {
                session->Execute([](IUnknown* obj) -> HRESULT {
                    IUnknown* unk = nullptr;
                    obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (unk) unk->Release();
                    return S_OK;
                });
                session->Release();
                delete session;
            }

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats("JITA: Acquire+Execute+Release", stats, iterations);

        auto ps = pool.GetStatistics();
        printf("  [JITA]   totalAcquired=%llu totalReleased=%llu "
               "totalJitaActivations=%llu\n",
               ps.totalAcquired, ps.totalReleased, ps.totalJitaActivations);

        pool.Shutdown();
    }

    // --- JITA: только Execute (без Acquire/Release в замере) ---
    {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = true;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация JITA-пула (hr=0x%08lx)\n", hr);
            return;
        }

        IPoolSession* session = nullptr;
        hr = pool.Acquire(0, &session);
        if (FAILED(hr) || !session) {
            printf("  ОШИБКА: Acquire JITA-сессии\n");
            pool.Shutdown();
            return;
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            session->Execute([](IUnknown*) { return S_OK; });
        }

        // Замер: только Execute (JITA делает внутренний acquire/release)
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            session->Execute([](IUnknown* obj) -> HRESULT {
                IUnknown* unk = nullptr;
                obj->QueryInterface(IID_IUnknown, (void**)&unk);
                if (unk) unk->Release();
                return S_OK;
            });

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats("JITA: Execute only (per-call overhead)", stats, iterations);

        session->Release();
        delete session;
        pool.Shutdown();
    }

    PrintSeparator();
}

// =============================================================================
// Бенчмарк 2: STA vs MTA overhead через ApartmentManager
// STA требует маршаллинг через выделенный поток, MTA/NA — прямой вызов
// =============================================================================
static void BenchmarkStaVsMta(int iterations) {
    printf("\n=== Бенчмарк 2: STA vs MTA vs NA overhead (iterations=%d) ===\n\n",
           iterations);

    auto benchApartment = [&](const char* label, ApartmentModel model) {
        ApartmentManager mgr;
        HRESULT hr = mgr.Initialize(model);
        if (FAILED(hr)) {
            printf("  ОШИБКА: ApartmentManager::Initialize(%s) hr=0x%08lx\n",
                   label, hr);
            return;
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            mgr.ExecuteInApartment([]() { return S_OK; });
        }

        // Замер: ExecuteInApartment с лёгкой нагрузкой
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            mgr.ExecuteInApartment([]() -> HRESULT {
                // Минимальная работа — имитация лёгкого COM-вызова
                volatile int x = 42;
                (void)x;
                return S_OK;
            });

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, iterations);
        mgr.Shutdown();
    };

    benchApartment("MTA: ExecuteInApartment", ApartmentModel::MTA);
    benchApartment("STA: ExecuteInApartment", ApartmentModel::STA);
    benchApartment("NA:  ExecuteInApartment", ApartmentModel::NA);

    // --- STA vs MTA: CreateObject через фабрику ---
    printf("\n  --- CreateObject через фабрику ---\n");

    auto benchCreateInApartment = [&](const char* label, ApartmentModel model) {
        ApartmentManager mgr;
        HRESULT hr = mgr.Initialize(model);
        if (FAILED(hr)) {
            printf("  ОШИБКА: ApartmentManager::Initialize(%s) hr=0x%08lx\n",
                   label, hr);
            return;
        }

        // Прогрев
        for (int i = 0; i < 50; ++i) {
            IUnknown* obj = nullptr;
            mgr.CreateObjectWithFactory(CreateBenchMock, &obj);
            if (obj) obj->Release();
        }

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IUnknown* obj = nullptr;
            mgr.CreateObjectWithFactory(CreateBenchMock, &obj);
            if (obj) obj->Release();

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, iterations);
        mgr.Shutdown();
    };

    benchCreateInApartment("MTA: CreateObjectWithFactory", ApartmentModel::MTA);
    benchCreateInApartment("STA: CreateObjectWithFactory", ApartmentModel::STA);
    benchCreateInApartment("NA:  CreateObjectWithFactory", ApartmentModel::NA);

    PrintSeparator();
}

// =============================================================================
// Бенчмарк 3: Recycling overhead
// Сравнение throughput при активном recycling vs без него
// =============================================================================
static void BenchmarkRecycling(int iterations) {
    printf("\n=== Бенчмарк 3: Recycling Overhead (iterations=%d) ===\n\n",
           iterations);

    auto benchWithRecycling = [&](const char* label,
                                   uint32_t maxAgeMs,
                                   uint32_t maxCalls)
    {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = false;
        cfg.maxObjectAgeMs = maxAgeMs;
        cfg.maxCallCount = maxCalls;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация пула (%s) hr=0x%08lx\n", label, hr);
            return;
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            IPoolSession* s = nullptr;
            pool.Acquire(0, &s);
            if (s) {
                s->Execute([](IUnknown*) { return S_OK; });
                s->Release();
                delete s;
            }
        }

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IPoolSession* session = nullptr;
            hr = pool.Acquire(5000, &session);
            if (SUCCEEDED(hr) && session) {
                session->Execute([](IUnknown* obj) -> HRESULT {
                    IUnknown* unk = nullptr;
                    obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (unk) unk->Release();
                    return S_OK;
                });
                session->Release();
                delete session;
            }

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, iterations);

        auto ps = pool.GetStatistics();
        printf("  [%s] recycled=%llu created=%llu destroyed=%llu\n",
               label, ps.totalRecycled, ps.totalCreated, ps.totalDestroyed);

        pool.Shutdown();
    };

    // Без recycling — baseline
    benchWithRecycling("No recycling (baseline)", 0, 0);

    // Recycling по maxCallCount (агрессивный — каждые 5 вызовов)
    benchWithRecycling("maxCallCount=5 (aggressive)", 0, 5);

    // Recycling по maxCallCount (умеренный — каждые 50 вызовов)
    benchWithRecycling("maxCallCount=50 (moderate)", 0, 50);

    // Recycling по maxCallCount (редкий — каждые 500 вызовов)
    benchWithRecycling("maxCallCount=500 (rare)", 0, 500);

    // Recycling по maxObjectAgeMs (1ms — экстремально агрессивный)
    benchWithRecycling("maxObjectAgeMs=1 (extreme)", 1, 0);

    // Recycling по maxObjectAgeMs (100ms)
    benchWithRecycling("maxObjectAgeMs=100", 100, 0);

    // Комбинированный: возраст + вызовы
    benchWithRecycling("Age=100ms + Calls=10 (combined)", 100, 10);

    PrintSeparator();
}

// =============================================================================
// Бенчмарк 4: Event subscription/unsubscribe overhead
// Измерение стоимости Subscribe, Unsubscribe и Fire с разным числом подписчиков
// =============================================================================
static void BenchmarkEvents(int iterations) {
    printf("\n=== Бенчмарк 4: Event System Overhead (iterations=%d) ===\n\n",
           iterations);

    // --- 4a: Subscribe/Unsubscribe latency ---
    {
        EventDispatcher dispatcher;

        std::vector<double> subLatencies;
        std::vector<double> unsubLatencies;
        subLatencies.reserve(iterations);
        unsubLatencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();
            uint64_t id = dispatcher.Subscribe(
                [](const PoolEventData&) {});
            auto mid = std::chrono::high_resolution_clock::now();
            dispatcher.Unsubscribe(id);
            auto end = std::chrono::high_resolution_clock::now();

            subLatencies.push_back(
                std::chrono::duration<double, std::micro>(mid - start).count());
            unsubLatencies.push_back(
                std::chrono::duration<double, std::micro>(end - mid).count());
        }

        auto subStats = CalcStats(subLatencies);
        auto unsubStats = CalcStats(unsubLatencies);
        PrintStats("Subscribe", subStats, iterations);
        PrintStats("Unsubscribe", unsubStats, iterations);
    }

    // --- 4b: Fire latency с разным числом подписчиков ---
    printf("\n  --- Fire latency по числу подписчиков ---\n");

    auto benchFire = [&](const char* label, int subscriberCount) {
        EventDispatcher dispatcher;
        std::atomic<uint64_t> counter{0};

        std::vector<uint64_t> ids;
        ids.reserve(subscriberCount);
        for (int i = 0; i < subscriberCount; ++i) {
            ids.push_back(dispatcher.Subscribe(
                [&counter](const PoolEventData&) {
                    counter.fetch_add(1, std::memory_order_relaxed);
                }));
        }

        PoolEventData event;
        event.event = PoolEvent::ObjectAcquired;
        event.objectId = 1;

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            dispatcher.Fire(event);
        }
        counter.store(0);

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();
            dispatcher.Fire(event);
            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, iterations);

        for (auto id : ids) dispatcher.Unsubscribe(id);
    };

    benchFire("Fire (0 subscribers)", 0);
    benchFire("Fire (1 subscriber)", 1);
    benchFire("Fire (10 subscribers)", 10);
    benchFire("Fire (100 subscribers)", 100);

    // --- 4c: Overhead событий на пуле с подписчиками ---
    printf("\n  --- Pool throughput с подписчиками vs без ---\n");

    auto benchPoolWithEvents = [&](const char* label, int subscriberCount) {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = false;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация пула (%s) hr=0x%08lx\n", label, hr);
            return;
        }

        std::atomic<uint64_t> eventCount{0};
        std::vector<uint64_t> ids;
        ids.reserve(subscriberCount);
        for (int i = 0; i < subscriberCount; ++i) {
            ids.push_back(pool.Subscribe(
                [&eventCount](const PoolEventData&) {
                    eventCount.fetch_add(1, std::memory_order_relaxed);
                }));
        }

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            IPoolSession* s = nullptr;
            pool.Acquire(0, &s);
            if (s) { s->Release(); delete s; }
        }
        eventCount.store(0);

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IPoolSession* session = nullptr;
            hr = pool.Acquire(0, &session);
            if (SUCCEEDED(hr) && session) {
                session->Release();
                delete session;
            }

            auto end = std::chrono::high_resolution_clock::now();
            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, iterations);
        printf("  [%s] events fired: %llu\n", label, eventCount.load());

        for (auto id : ids) pool.Unsubscribe(id);
        pool.Shutdown();
    };

    benchPoolWithEvents("Pool (0 subscribers)", 0);
    benchPoolWithEvents("Pool (1 subscriber)", 1);
    benchPoolWithEvents("Pool (10 subscribers)", 10);
    benchPoolWithEvents("Pool (100 subscribers)", 100);

    PrintSeparator();
}

// =============================================================================
// Бенчмарк 5: JITA Concurrent — несколько потоков через JITA
// Показывает масштабируемость JITA под нагрузкой
// =============================================================================
static void BenchmarkJitaConcurrent(int clients, int poolSize, int iterations) {
    printf("\n=== Бенчмарк 5: JITA Concurrent (%d клиентов, пул %d, "
           "%d итераций/клиент) ===\n\n",
           clients, poolSize, iterations);

    auto benchConcurrent = [&](const char* label, bool enableJita) {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = static_cast<uint32_t>(poolSize);
        cfg.maxSize = static_cast<uint32_t>(poolSize);
        cfg.acquireTimeoutMs = 30000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = enableJita;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация пула (%s) hr=0x%08lx\n", label, hr);
            return;
        }

        std::vector<std::vector<double>> perThread(clients);
        std::atomic<int> totalErrors{0};

        auto globalStart = std::chrono::high_resolution_clock::now();

        std::vector<std::thread> threads;
        threads.reserve(clients);

        for (int t = 0; t < clients; ++t) {
            threads.emplace_back([&, t]() {
                perThread[t].reserve(iterations);
                for (int i = 0; i < iterations; ++i) {
                    auto start = std::chrono::high_resolution_clock::now();

                    IPoolSession* session = nullptr;
                    HRESULT hr = pool.Acquire(30000, &session);
                    if (FAILED(hr) || !session) {
                        totalErrors.fetch_add(1);
                        continue;
                    }

                    session->Execute([](IUnknown* obj) -> HRESULT {
                        IUnknown* unk = nullptr;
                        obj->QueryInterface(IID_IUnknown, (void**)&unk);
                        if (unk) unk->Release();
                        return S_OK;
                    });

                    session->Release();
                    delete session;

                    auto end = std::chrono::high_resolution_clock::now();
                    perThread[t].push_back(
                        std::chrono::duration<double, std::micro>(
                            end - start).count());
                }
            });
        }

        for (auto& t : threads) t.join();

        auto globalEnd = std::chrono::high_resolution_clock::now();
        double totalMs = std::chrono::duration<double, std::milli>(
            globalEnd - globalStart).count();

        std::vector<double> allLatencies;
        for (auto& v : perThread) {
            allLatencies.insert(allLatencies.end(), v.begin(), v.end());
        }

        auto stats = CalcStats(allLatencies);
        int totalOps = static_cast<int>(allLatencies.size());
        double throughput = (totalOps / totalMs) * 1000.0;

        PrintStats(label, stats, totalOps);
        printf("  [%s] Время: %.1f ms | Throughput: %.0f ops/sec | "
               "Ошибки: %d\n",
               label, totalMs, throughput, totalErrors.load());

        auto ps = pool.GetStatistics();
        printf("  [%s] peakActive=%u jitaActivations=%llu "
               "recycled=%llu\n",
               label, ps.peakActive, ps.totalJitaActivations,
               ps.totalRecycled);

        pool.Shutdown();
    };

    benchConcurrent("Direct Concurrent", false);
    benchConcurrent("JITA Concurrent", true);

    PrintSeparator();
}

// =============================================================================
// Бенчмарк 6: Compensation handler overhead
// Измерение дополнительных затрат при установленном compensation handler
// =============================================================================
static void BenchmarkCompensation(int iterations) {
    printf("\n=== Бенчмарк 6: Compensation Handler Overhead "
           "(iterations=%d) ===\n\n", iterations);

    auto benchCompensation = [&](const char* label,
                                  bool enableJita,
                                  bool setHandler,
                                  bool failExecution)
    {
        ObjectPool pool;
        pool.SetFactory(CreateBenchMock);

        PoolConfig cfg;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;
        cfg.enableJita = enableJita;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: инициализация пула (%s) hr=0x%08lx\n", label, hr);
            return;
        }

        std::atomic<uint64_t> compensationCount{0};

        // Прогрев
        for (int i = 0; i < 100; ++i) {
            IPoolSession* s = nullptr;
            pool.Acquire(0, &s);
            if (s) {
                s->Execute([](IUnknown*) { return S_OK; });
                s->Release();
                delete s;
            }
        }

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            IPoolSession* session = nullptr;
            hr = pool.Acquire(0, &session);
            if (FAILED(hr) || !session) continue;

            if (setHandler) {
                session->SetCompensationHandler(
                    [&compensationCount](HRESULT) {
                        compensationCount.fetch_add(1,
                            std::memory_order_relaxed);
                    });
            }

            auto start = std::chrono::high_resolution_clock::now();

            session->Execute([failExecution](IUnknown* obj) -> HRESULT {
                if (failExecution) return E_FAIL;
                IUnknown* unk = nullptr;
                obj->QueryInterface(IID_IUnknown, (void**)&unk);
                if (unk) unk->Release();
                return S_OK;
            });

            auto end = std::chrono::high_resolution_clock::now();

            session->Release();
            delete session;

            latencies.push_back(
                std::chrono::duration<double, std::micro>(end - start).count());
        }

        auto stats = CalcStats(latencies);
        PrintStats(label, stats, static_cast<int>(latencies.size()));

        if (setHandler) {
            printf("  [%s] compensations fired: %llu\n",
                   label, compensationCount.load());
        }

        pool.Shutdown();
    };

    // Direct mode
    benchCompensation("Direct: no handler, success", false, false, false);
    benchCompensation("Direct: with handler, success", false, true, false);
    benchCompensation("Direct: with handler, failure", false, true, true);

    // JITA mode
    benchCompensation("JITA: no handler, success", true, false, false);
    benchCompensation("JITA: with handler, success", true, true, false);
    benchCompensation("JITA: with handler, failure", true, true, true);

    PrintSeparator();
}

// =============================================================================
// main
// =============================================================================
int main() {
    ScopedCom com(COINIT_MULTITHREADED);

    printf("Custom COM Runtime — Бенчмарки Фаза 2\n");
    printf("========================================\n");
    printf("Mock COM-объекты (без внешних зависимостей)\n");

    const int ITERATIONS = 10000;
    const int CONCURRENT_ITERATIONS = 1000;

    BenchmarkDirectVsJita(ITERATIONS);
    BenchmarkStaVsMta(ITERATIONS);
    BenchmarkRecycling(ITERATIONS);
    BenchmarkEvents(ITERATIONS);
    BenchmarkJitaConcurrent(50, 10, CONCURRENT_ITERATIONS);
    BenchmarkCompensation(ITERATIONS);

    printf("\n========================================\n");
    printf("Бенчмарки Фаза 2 завершены.\n");

    return 0;
}

#include <core/object_pool.h>
#include <custom/scoped_com.h>

#include <chrono>
#include <vector>
#include <thread>
#include <algorithm>
#include <numeric>
#include <cstdio>
#include <atomic>

using namespace custom;

// CLSID для MSXML2.DOMDocument.6.0
static const CLSID CLSID_DOMDocument60 =
    {0x88d96a05, 0xf192, 0x11d4, {0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5}};

// Вспомогательные функции для статистики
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
    printf("  %-30s | %6d ops | avg=%7.1f us | p50=%7.1f us | p99=%7.1f us | min=%7.1f us | max=%7.1f us\n",
           label, count, s.avgUs, s.p50Us, s.p99Us, s.minUs, s.maxUs);
}

// =============================================================================
// Бенчмарк 1: CoCreateInstance vs Pool Acquire/Release
// =============================================================================
static void BenchmarkCreateVsPool(int iterations) {
    printf("\n=== Бенчмарк 1: CoCreateInstance vs Pool (iterations=%d) ===\n\n", iterations);

    // --- CoCreateInstance ---
    {
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IUnknown* obj = nullptr;
            HRESULT hr = CoCreateInstance(CLSID_DOMDocument60, nullptr,
                CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                IID_IUnknown, reinterpret_cast<void**>(&obj));

            if (SUCCEEDED(hr) && obj) {
                obj->Release();
            }

            auto end = std::chrono::high_resolution_clock::now();
            double us = std::chrono::duration<double, std::micro>(end - start).count();
            latencies.push_back(us);
        }

        auto stats = CalcStats(latencies);
        PrintStats("CoCreateInstance+Release", stats, iterations);
    }

    // --- Pool Acquire/Release ---
    {
        ObjectPool pool;
        PoolConfig cfg;
        cfg.clsid = CLSID_DOMDocument60;
        cfg.minSize = 10;
        cfg.maxSize = 10;
        cfg.acquireTimeoutMs = 5000;
        cfg.healthCheckIntervalMs = 0;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: не удалось инициализировать пул (hr=0x%08lx)\n", hr);
            return;
        }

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
            double us = std::chrono::duration<double, std::micro>(end - start).count();
            latencies.push_back(us);
        }

        auto stats = CalcStats(latencies);
        PrintStats("Pool Acquire+Release", stats, iterations);

        pool.Shutdown();
    }
}

// =============================================================================
// Бенчмарк 2: Конкурентные клиенты, пул 10, измерение wait time
// =============================================================================
static void BenchmarkConcurrent(int clients, int poolSize, int iterations) {
    printf("\n=== Бенчмарк 2: %d клиентов, пул %d, %d итераций/клиент ===\n\n",
           clients, poolSize, iterations);

    ObjectPool pool;
    PoolConfig cfg;
    cfg.clsid = CLSID_DOMDocument60;
    cfg.minSize = static_cast<uint32_t>(poolSize);
    cfg.maxSize = static_cast<uint32_t>(poolSize);
    cfg.acquireTimeoutMs = 30000;
    cfg.healthCheckIntervalMs = 0;

    HRESULT hr = pool.Initialize(cfg);
    if (FAILED(hr)) {
        printf("  ОШИБКА: не удалось инициализировать пул (hr=0x%08lx)\n", hr);
        return;
    }

    std::vector<std::vector<double>> perThread(clients);
    std::atomic<int> totalErrors{0};

    auto globalStart = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(clients);

    for (int t = 0; t < clients; ++t) {
        threads.emplace_back([&, t]() {
            ScopedCom threadCom(COINIT_MULTITHREADED);
            perThread[t].reserve(iterations);

            for (int i = 0; i < iterations; ++i) {
                auto start = std::chrono::high_resolution_clock::now();

                IPoolSession* session = nullptr;
                HRESULT hr = pool.Acquire(30000, &session);
                if (FAILED(hr) || !session) {
                    totalErrors.fetch_add(1);
                    continue;
                }

                // Минимальная работа с объектом
                session->Execute([](IUnknown* obj) -> HRESULT {
                    IUnknown* unk = nullptr;
                    obj->QueryInterface(IID_IUnknown, (void**)&unk);
                    if (unk) unk->Release();
                    return S_OK;
                });

                session->Release();
                delete session;

                auto end = std::chrono::high_resolution_clock::now();
                double us = std::chrono::duration<double, std::micro>(end - start).count();
                perThread[t].push_back(us);
            }
        });
    }

    for (auto& t : threads) t.join();

    auto globalEnd = std::chrono::high_resolution_clock::now();
    double totalMs = std::chrono::duration<double, std::milli>(globalEnd - globalStart).count();

    // Собираем все latency
    std::vector<double> allLatencies;
    for (auto& v : perThread) {
        allLatencies.insert(allLatencies.end(), v.begin(), v.end());
    }

    auto stats = CalcStats(allLatencies);
    int totalOps = static_cast<int>(allLatencies.size());
    double throughput = (totalOps / totalMs) * 1000.0;

    PrintStats("Acquire+Execute+Release", stats, totalOps);
    printf("  Общее время: %.1f ms | Throughput: %.0f ops/sec | Ошибки: %d\n",
           totalMs, throughput, totalErrors.load());

    auto poolStats = pool.GetStatistics();
    printf("  Peak active: %u | Timeouts: %llu\n",
           poolStats.peakActive, poolStats.totalTimeouts);

    pool.Shutdown();
}

// =============================================================================
// main
// =============================================================================
int main() {
    ScopedCom com(COINIT_MULTITHREADED);

    printf("Custom COM Runtime — Бенчмарки Фаза 1\n");
    printf("========================================\n");

    BenchmarkCreateVsPool(1000);
    BenchmarkConcurrent(100, 10, 100);

    printf("\n========================================\n");
    printf("Бенчмарки завершены.\n");

    return 0;
}

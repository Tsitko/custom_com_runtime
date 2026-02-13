#include <gtest/gtest.h>
#include <monitoring/latency_tracker.h>
#include <monitoring/metrics_exporter.h>
#include <core/object_pool.h>
#include <custom/pool_stats.h>

#include <thread>
#include <vector>
#include <string>

using namespace custom;

// =============================================================================
// LatencyTracker тесты
// =============================================================================

TEST(LatencyTrackerTest, RecordInCorrectBuckets) {
    LatencyTracker tracker;

    // 30us → bucket[0] (<=50)
    tracker.Record(30);
    // 80us → bucket[1] (<=100)
    tracker.Record(80);
    // 200us → bucket[2] (<=250)
    tracker.Record(200);

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(3u, snap.totalCount);
    EXPECT_EQ(1u, snap.cumulativeCounts[0]); // <=50: 1
    EXPECT_EQ(2u, snap.cumulativeCounts[1]); // <=100: 2 (кумулятивно)
    EXPECT_EQ(3u, snap.cumulativeCounts[2]); // <=250: 3
}

TEST(LatencyTrackerTest, OverflowBucket) {
    LatencyTracker tracker;

    // 15000us > 10000 → overflow (+Inf)
    tracker.Record(15000);

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(1u, snap.totalCount);
    // Все кумулятивные бакеты = 0
    for (size_t i = 0; i < HistogramSnapshot::kBucketCount; ++i) {
        EXPECT_EQ(0u, snap.cumulativeCounts[i]);
    }
}

TEST(LatencyTrackerTest, CumulativeSnapshot) {
    LatencyTracker tracker;

    // Записываем значения в разные бакеты
    tracker.Record(10);   // <=50
    tracker.Record(50);   // <=50
    tracker.Record(100);  // <=100
    tracker.Record(500);  // <=500
    tracker.Record(9000); // <=10000

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(5u, snap.totalCount);
    EXPECT_EQ(2u, snap.cumulativeCounts[0]); // <=50
    EXPECT_EQ(3u, snap.cumulativeCounts[1]); // <=100
    EXPECT_EQ(3u, snap.cumulativeCounts[2]); // <=250
    EXPECT_EQ(4u, snap.cumulativeCounts[3]); // <=500
    EXPECT_EQ(4u, snap.cumulativeCounts[4]); // <=1000
    EXPECT_EQ(4u, snap.cumulativeCounts[5]); // <=2500
    EXPECT_EQ(4u, snap.cumulativeCounts[6]); // <=5000
    EXPECT_EQ(5u, snap.cumulativeCounts[7]); // <=10000
}

TEST(LatencyTrackerTest, SumTracking) {
    LatencyTracker tracker;

    tracker.Record(100); // 100us = 100000ns
    tracker.Record(200); // 200us = 200000ns

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(300000, snap.totalSumNs); // (100+200)*1000
}

TEST(LatencyTrackerTest, Reset) {
    LatencyTracker tracker;

    tracker.Record(50);
    tracker.Record(100);
    tracker.Reset();

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(0u, snap.totalCount);
    EXPECT_EQ(0, snap.totalSumNs);
    for (size_t i = 0; i < HistogramSnapshot::kBucketCount; ++i) {
        EXPECT_EQ(0u, snap.cumulativeCounts[i]);
    }
}

TEST(LatencyTrackerTest, ConcurrentSafety) {
    LatencyTracker tracker;
    constexpr int kThreads = 8;
    constexpr int kPerThread = 1000;

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&tracker, kPerThread]() {
            for (int i = 0; i < kPerThread; ++i) {
                tracker.Record(static_cast<uint64_t>(i % 200));
            }
        });
    }
    for (auto& t : threads) t.join();

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(static_cast<uint64_t>(kThreads * kPerThread), snap.totalCount);
}

TEST(LatencyTrackerTest, RecordFromTimePoints) {
    LatencyTracker tracker;

    auto start = std::chrono::steady_clock::now();
    auto end = start + std::chrono::microseconds(150);

    tracker.Record(start, end);

    auto snap = tracker.GetSnapshot();
    EXPECT_EQ(1u, snap.totalCount);
    // 150us → bucket[2] (<=250)
    EXPECT_EQ(0u, snap.cumulativeCounts[0]); // <=50: 0
    EXPECT_EQ(0u, snap.cumulativeCounts[1]); // <=100: 0
    EXPECT_EQ(1u, snap.cumulativeCounts[2]); // <=250: 1
}

// =============================================================================
// MetricsExporter тесты
// =============================================================================

TEST(MetricsExporterTest, CounterFormat) {
    PoolStats stats;
    stats.totalCreated = 42;
    stats.totalAcquired = 100;

    auto output = MetricsExporter::GeneratePrometheusMetrics(stats);

    EXPECT_NE(std::string::npos, output.find("# TYPE com_pool_objects_created_total counter"));
    EXPECT_NE(std::string::npos, output.find("com_pool_objects_created_total 42"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquires_total 100"));
}

TEST(MetricsExporterTest, GaugeFormat) {
    PoolStats stats;
    stats.currentActive = 5;
    stats.currentIdle = 3;
    stats.peakActive = 8;

    auto output = MetricsExporter::GeneratePrometheusMetrics(stats);

    EXPECT_NE(std::string::npos, output.find("# TYPE com_pool_active_objects gauge"));
    EXPECT_NE(std::string::npos, output.find("com_pool_active_objects 5"));
    EXPECT_NE(std::string::npos, output.find("com_pool_idle_objects 3"));
    EXPECT_NE(std::string::npos, output.find("com_pool_peak_active_objects 8"));
}

TEST(MetricsExporterTest, HistogramFormat) {
    PoolStats stats;

    HistogramSnapshot snap;
    snap.totalCount = 10;
    snap.totalSumNs = 500000;
    snap.cumulativeCounts[0] = 2;
    snap.cumulativeCounts[1] = 5;
    snap.cumulativeCounts[2] = 7;
    snap.cumulativeCounts[3] = 8;
    snap.cumulativeCounts[4] = 9;
    snap.cumulativeCounts[5] = 9;
    snap.cumulativeCounts[6] = 10;
    snap.cumulativeCounts[7] = 10;

    auto output = MetricsExporter::GeneratePrometheusMetrics(stats, &snap);

    EXPECT_NE(std::string::npos, output.find("# TYPE com_pool_acquire_duration_microseconds histogram"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquire_duration_microseconds_bucket{le=\"50\"} 2"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquire_duration_microseconds_bucket{le=\"100\"} 5"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquire_duration_microseconds_bucket{le=\"+Inf\"} 10"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquire_duration_microseconds_sum 500000"));
    EXPECT_NE(std::string::npos, output.find("com_pool_acquire_duration_microseconds_count 10"));
}

TEST(MetricsExporterTest, EmptyStats) {
    PoolStats stats;
    auto output = MetricsExporter::GeneratePrometheusMetrics(stats);

    EXPECT_NE(std::string::npos, output.find("com_pool_objects_created_total 0"));
    EXPECT_NE(std::string::npos, output.find("com_pool_active_objects 0"));
    // Без гистограммы (latencySnapshot = nullptr)
    EXPECT_EQ(std::string::npos, output.find("histogram"));
}

// =============================================================================
// Интеграция с ObjectPool
// =============================================================================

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

TEST(MetricsIntegrationTest, PoolRecordsAcquireLatency) {
    ObjectPool pool;
    pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        *ppObj = new MockComObject();
        return S_OK;
    });

    PoolConfig cfg;
    cfg.minSize = 2;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Несколько acquire/release
    for (int i = 0; i < 5; ++i) {
        IPoolSession* session = nullptr;
        ASSERT_EQ(S_OK, pool.Acquire(0, &session));
        session->Release();
        delete session;
    }

    // Проверяем Prometheus metrics
    auto metrics = pool.GetPrometheusMetrics();
    EXPECT_NE(std::string::npos, metrics.find("com_pool_acquires_total 5"));
    EXPECT_NE(std::string::npos, metrics.find("com_pool_acquire_duration_microseconds"));
    EXPECT_NE(std::string::npos, metrics.find("_count 5"));

    pool.Shutdown();
}

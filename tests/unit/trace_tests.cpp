#include <gtest/gtest.h>
#include <custom/trace_context.h>
#include <monitoring/trace_collector.h>
#include <core/object_pool.h>

#include <thread>
#include <vector>
#include <set>
#include <string>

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
// TraceContext тесты
// =============================================================================

class TraceContextTest : public ::testing::Test {
protected:
    void SetUp() override {
        TraceContext::ResetCounters();
    }
};

TEST_F(TraceContextTest, CreateRootUniqueIds) {
    auto ctx1 = TraceContext::CreateRoot();
    auto ctx2 = TraceContext::CreateRoot();

    EXPECT_NE(ctx1.traceId, ctx2.traceId);
    EXPECT_NE(ctx1.spanId, ctx2.spanId);
    EXPECT_EQ(0u, ctx1.parentSpanId);
    EXPECT_EQ(0u, ctx2.parentSpanId);
    EXPECT_TRUE(ctx1.IsValid());
    EXPECT_TRUE(ctx2.IsValid());
}

TEST_F(TraceContextTest, CreateChildInheritsTraceId) {
    auto root = TraceContext::CreateRoot();
    auto child = root.CreateChild();

    EXPECT_EQ(root.traceId, child.traceId);
    EXPECT_NE(root.spanId, child.spanId);
    EXPECT_EQ(root.spanId, child.parentSpanId);
    EXPECT_TRUE(child.IsValid());
}

TEST_F(TraceContextTest, CreateChildChain) {
    auto root = TraceContext::CreateRoot();
    auto child1 = root.CreateChild();
    auto child2 = child1.CreateChild();

    EXPECT_EQ(root.traceId, child2.traceId);
    EXPECT_EQ(child1.spanId, child2.parentSpanId);
    EXPECT_NE(child1.spanId, child2.spanId);
}

TEST_F(TraceContextTest, InvalidContext) {
    TraceContext ctx;
    EXPECT_FALSE(ctx.IsValid());
}

// =============================================================================
// TraceCollector тесты
// =============================================================================

TEST(TraceCollectorTest, AddAndGet) {
    TraceCollector collector(100);

    TraceRecord rec;
    rec.context = TraceContext::CreateRoot();
    rec.operation = "Acquire";
    rec.durationUs = 42;
    rec.result = S_OK;
    rec.objectId = 1;

    collector.AddRecord(rec);

    EXPECT_EQ(1u, collector.Size());
    auto records = collector.GetRecords();
    EXPECT_EQ(1u, records.size());
    EXPECT_EQ("Acquire", records[0].operation);
    EXPECT_EQ(42u, records[0].durationUs);
}

TEST(TraceCollectorTest, CapacityRingBuffer) {
    TraceCollector collector(3);

    for (int i = 0; i < 5; ++i) {
        TraceRecord rec;
        rec.context = TraceContext::CreateRoot();
        rec.operation = "Op" + std::to_string(i);
        collector.AddRecord(std::move(rec));
    }

    EXPECT_EQ(3u, collector.Size());
    auto records = collector.GetRecords();
    // Должны остаться последние 3: Op2, Op3, Op4
    EXPECT_EQ("Op2", records[0].operation);
    EXPECT_EQ("Op3", records[1].operation);
    EXPECT_EQ("Op4", records[2].operation);
}

TEST(TraceCollectorTest, FilterByTraceId) {
    TraceContext::ResetCounters();
    TraceCollector collector(100);

    auto ctx1 = TraceContext::CreateRoot();
    auto ctx2 = TraceContext::CreateRoot();

    TraceRecord rec1;
    rec1.context = ctx1;
    rec1.operation = "Acquire";
    collector.AddRecord(rec1);

    TraceRecord rec2;
    rec2.context = ctx2;
    rec2.operation = "Execute";
    collector.AddRecord(rec2);

    TraceRecord rec3;
    rec3.context = ctx1.CreateChild();
    rec3.operation = "Release";
    collector.AddRecord(rec3);

    auto filtered = collector.GetRecordsByTraceId(ctx1.traceId);
    EXPECT_EQ(2u, filtered.size());
    EXPECT_EQ("Acquire", filtered[0].operation);
    EXPECT_EQ("Release", filtered[1].operation);
}

TEST(TraceCollectorTest, ExportJsonValid) {
    TraceContext::ResetCounters();
    TraceCollector collector(100);

    auto ctx = TraceContext::CreateRoot();
    TraceRecord rec;
    rec.context = ctx;
    rec.operation = "Acquire";
    rec.durationUs = 100;
    rec.result = 0;
    rec.objectId = 5;
    collector.AddRecord(rec);

    auto json = collector.ExportJson();
    EXPECT_NE(std::string::npos, json.find("\"traceId\":"));
    EXPECT_NE(std::string::npos, json.find("\"operation\":\"Acquire\""));
    EXPECT_NE(std::string::npos, json.find("\"durationUs\":100"));
    EXPECT_NE(std::string::npos, json.find("\"objectId\":5"));
}

TEST(TraceCollectorTest, Clear) {
    TraceCollector collector(100);

    TraceRecord rec;
    rec.context = TraceContext::CreateRoot();
    rec.operation = "Test";
    collector.AddRecord(rec);

    EXPECT_EQ(1u, collector.Size());
    collector.Clear();
    EXPECT_EQ(0u, collector.Size());
}

TEST(TraceCollectorTest, ConcurrentSafety) {
    TraceCollector collector(10000);
    constexpr int kThreads = 4;
    constexpr int kPerThread = 500;

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&collector, kPerThread]() {
            for (int i = 0; i < kPerThread; ++i) {
                TraceRecord rec;
                rec.context = TraceContext::CreateRoot();
                rec.operation = "Op";
                collector.AddRecord(std::move(rec));
            }
        });
    }
    for (auto& t : threads) t.join();

    EXPECT_EQ(static_cast<size_t>(kThreads * kPerThread), collector.Size());
}

// =============================================================================
// Интеграция: Acquire + Execute + Release = 3 spans
// =============================================================================

TEST(TraceIntegrationTest, AcquireExecuteReleaseSpans) {
    TraceContext::ResetCounters();

    ObjectPool pool;
    pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        *ppObj = new MockComObject();
        return S_OK;
    });

    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    // Acquire
    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    // Execute
    session->Execute([](IUnknown*) -> HRESULT { return S_OK; });

    // Release
    session->Release();
    delete session;

    // Проверяем трейсы
    auto records = pool.GetTraceCollector().GetRecords();
    ASSERT_EQ(3u, records.size());

    // Первый span — Acquire (root)
    EXPECT_EQ("Acquire", records[0].operation);
    EXPECT_EQ(0u, records[0].context.parentSpanId);

    // Второй span — Execute (child of Acquire)
    EXPECT_EQ("Execute", records[1].operation);
    EXPECT_EQ(records[0].context.traceId, records[1].context.traceId);
    EXPECT_EQ(records[0].context.spanId, records[1].context.parentSpanId);

    // Третий span — Release (child of Acquire)
    EXPECT_EQ("Release", records[2].operation);
    EXPECT_EQ(records[0].context.traceId, records[2].context.traceId);
    EXPECT_EQ(records[0].context.spanId, records[2].context.parentSpanId);

    pool.Shutdown();
}

TEST(TraceIntegrationTest, JitaExecuteSpans) {
    TraceContext::ResetCounters();

    ObjectPool pool;
    pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        *ppObj = new MockComObject();
        return S_OK;
    });

    PoolConfig cfg;
    cfg.minSize = 1;
    cfg.maxSize = 5;
    cfg.acquireTimeoutMs = 1000;
    cfg.healthCheckIntervalMs = 0;
    cfg.enableJita = true;
    ASSERT_EQ(S_OK, pool.Initialize(cfg));

    IPoolSession* session = nullptr;
    ASSERT_EQ(S_OK, pool.Acquire(0, &session));

    session->Execute([](IUnknown*) -> HRESULT { return S_OK; });

    session->Release();
    delete session;

    // JITA Execute создаёт: Acquire, Execute (child), Release (child) = 3 spans
    auto records = pool.GetTraceCollector().GetRecords();
    ASSERT_EQ(3u, records.size());
    EXPECT_EQ("Acquire", records[0].operation);
    EXPECT_EQ("Execute", records[1].operation);
    EXPECT_EQ("Release", records[2].operation);

    // Parent chain
    EXPECT_EQ(records[0].context.traceId, records[1].context.traceId);
    EXPECT_EQ(records[0].context.spanId, records[1].context.parentSpanId);
    EXPECT_EQ(records[0].context.traceId, records[2].context.traceId);
    EXPECT_EQ(records[0].context.spanId, records[2].context.parentSpanId);

    pool.Shutdown();
}

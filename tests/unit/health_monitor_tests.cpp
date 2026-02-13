#include <gtest/gtest.h>
#include <monitoring/health_monitor.h>

#include <chrono>
#include <thread>

using namespace custom;

// Минимальный mock для IUnknown (нужен как ключ в map)
class HealthMockObject : public IUnknown {
public:
    HealthMockObject() : refCount_(1) {}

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
        ULONG count = --refCount_;
        if (count == 0) delete this;
        return count;
    }

private:
    std::atomic<ULONG> refCount_;
};

class HealthMonitorTest : public ::testing::Test {
protected:
    HealthMonitor monitor;
};

// --- Базовые проверки ---

TEST_F(HealthMonitorTest, DisabledByDefault) {
    PoolConfig cfg;
    monitor.Configure(cfg);
    EXPECT_FALSE(monitor.IsOrphanDetectionEnabled());
    EXPECT_FALSE(monitor.IsHungDetectionEnabled());
}

TEST_F(HealthMonitorTest, OrphanDetectionEnabled) {
    PoolConfig cfg;
    cfg.orphanTimeoutMs = 5000;
    monitor.Configure(cfg);
    EXPECT_TRUE(monitor.IsOrphanDetectionEnabled());
}

TEST_F(HealthMonitorTest, HungDetectionEnabled) {
    PoolConfig cfg;
    cfg.hungCallTimeoutMs = 3000;
    monitor.Configure(cfg);
    EXPECT_TRUE(monitor.IsHungDetectionEnabled());
}

// --- Orphan detection ---

TEST_F(HealthMonitorTest, NoOrphansWhenRecentlyAccessed) {
    PoolConfig cfg;
    cfg.orphanTimeoutMs = 1000;
    monitor.Configure(cfg);

    auto* obj = new HealthMockObject();
    ObjectMetadata meta;
    meta.obj = obj;
    meta.objectId = 1;
    meta.lastAccessAt = std::chrono::steady_clock::now(); // Только что

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    active.emplace(obj, meta);

    auto result = monitor.CheckActive(active);
    EXPECT_TRUE(result.orphans.empty());

    obj->Release();
}

TEST_F(HealthMonitorTest, DetectsOrphanObject) {
    PoolConfig cfg;
    cfg.orphanTimeoutMs = 50;
    monitor.Configure(cfg);

    auto* obj = new HealthMockObject();
    ObjectMetadata meta;
    meta.obj = obj;
    meta.objectId = 1;
    meta.lastAccessAt = std::chrono::steady_clock::now() - std::chrono::milliseconds(100);

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    active.emplace(obj, meta);

    auto result = monitor.CheckActive(active);
    ASSERT_EQ(1u, result.orphans.size());
    EXPECT_EQ(obj, result.orphans[0]);

    obj->Release();
}

// --- Hung call detection ---

TEST_F(HealthMonitorTest, NoHungWhenNoCallInProgress) {
    PoolConfig cfg;
    cfg.hungCallTimeoutMs = 1000;
    monitor.Configure(cfg);

    auto* obj = new HealthMockObject();
    ObjectMetadata meta;
    meta.obj = obj;
    meta.objectId = 1;
    meta.lastAccessAt = std::chrono::steady_clock::now();
    meta.callStartedAt = {}; // Нет активного вызова

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    active.emplace(obj, meta);

    auto result = monitor.CheckActive(active);
    EXPECT_TRUE(result.hungCalls.empty());

    obj->Release();
}

TEST_F(HealthMonitorTest, DetectsHungCall) {
    PoolConfig cfg;
    cfg.hungCallTimeoutMs = 50;
    monitor.Configure(cfg);

    auto* obj = new HealthMockObject();
    ObjectMetadata meta;
    meta.obj = obj;
    meta.objectId = 1;
    meta.lastAccessAt = std::chrono::steady_clock::now();
    meta.callStartedAt = std::chrono::steady_clock::now() - std::chrono::milliseconds(100);

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    active.emplace(obj, meta);

    auto result = monitor.CheckActive(active);
    ASSERT_EQ(1u, result.hungCalls.size());
    EXPECT_EQ(obj, result.hungCalls[0]);

    obj->Release();
}

// --- Комбинированные ---

TEST_F(HealthMonitorTest, EmptyActiveSetReturnsEmpty) {
    PoolConfig cfg;
    cfg.orphanTimeoutMs = 100;
    cfg.hungCallTimeoutMs = 100;
    monitor.Configure(cfg);

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    auto result = monitor.CheckActive(active);
    EXPECT_TRUE(result.orphans.empty());
    EXPECT_TRUE(result.hungCalls.empty());
}

TEST_F(HealthMonitorTest, DisabledDetectionFindsNothing) {
    PoolConfig cfg; // orphan и hung отключены (= 0)
    monitor.Configure(cfg);

    auto* obj = new HealthMockObject();
    ObjectMetadata meta;
    meta.obj = obj;
    meta.objectId = 1;
    meta.lastAccessAt = std::chrono::steady_clock::now() - std::chrono::hours(1);
    meta.callStartedAt = std::chrono::steady_clock::now() - std::chrono::hours(1);

    std::unordered_map<IUnknown*, ObjectMetadata> active;
    active.emplace(obj, meta);

    auto result = monitor.CheckActive(active);
    EXPECT_TRUE(result.orphans.empty());
    EXPECT_TRUE(result.hungCalls.empty());

    obj->Release();
}

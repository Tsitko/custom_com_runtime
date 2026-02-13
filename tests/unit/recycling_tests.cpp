#include <gtest/gtest.h>
#include <core/recycling_policy.h>

#include <chrono>
#include <thread>

using namespace custom;

class RecyclingPolicyTest : public ::testing::Test {
protected:
    RecyclingPolicy policy;

    ObjectMetadata MakeMeta(uint64_t callCount = 0) {
        ObjectMetadata meta;
        meta.objectId = 1;
        meta.createdAt = std::chrono::steady_clock::now();
        meta.lastAccessAt = meta.createdAt;
        meta.callCount = callCount;
        meta.markedForRecycle = false;
        return meta;
    }
};

// --- Базовые проверки ---

TEST_F(RecyclingPolicyTest, DisabledByDefault) {
    PoolConfig cfg;
    policy.Configure(cfg);
    EXPECT_FALSE(policy.IsEnabled());
}

TEST_F(RecyclingPolicyTest, EnabledWhenMaxAgSet) {
    PoolConfig cfg;
    cfg.maxObjectAgeMs = 1000;
    policy.Configure(cfg);
    EXPECT_TRUE(policy.IsEnabled());
}

TEST_F(RecyclingPolicyTest, EnabledWhenMaxCallCountSet) {
    PoolConfig cfg;
    cfg.maxCallCount = 100;
    policy.Configure(cfg);
    EXPECT_TRUE(policy.IsEnabled());
}

// --- По возрасту ---

TEST_F(RecyclingPolicyTest, YoungObjectNotRecycled) {
    PoolConfig cfg;
    cfg.maxObjectAgeMs = 1000;
    policy.Configure(cfg);

    auto meta = MakeMeta();
    EXPECT_FALSE(policy.ShouldRecycle(meta));
}

TEST_F(RecyclingPolicyTest, OldObjectRecycled) {
    PoolConfig cfg;
    cfg.maxObjectAgeMs = 50;
    policy.Configure(cfg);

    ObjectMetadata meta;
    meta.objectId = 1;
    meta.createdAt = std::chrono::steady_clock::now() - std::chrono::milliseconds(100);
    meta.lastAccessAt = meta.createdAt;
    meta.callCount = 0;
    meta.markedForRecycle = false;

    EXPECT_TRUE(policy.ShouldRecycle(meta));
}

// --- По количеству вызовов ---

TEST_F(RecyclingPolicyTest, LowCallCountNotRecycled) {
    PoolConfig cfg;
    cfg.maxCallCount = 100;
    policy.Configure(cfg);

    auto meta = MakeMeta(50);
    EXPECT_FALSE(policy.ShouldRecycle(meta));
}

TEST_F(RecyclingPolicyTest, HighCallCountRecycled) {
    PoolConfig cfg;
    cfg.maxCallCount = 100;
    policy.Configure(cfg);

    auto meta = MakeMeta(100);
    EXPECT_TRUE(policy.ShouldRecycle(meta));
}

// --- MarkedForRecycle ---

TEST_F(RecyclingPolicyTest, MarkedForRecycleAlwaysRecycled) {
    PoolConfig cfg;
    policy.Configure(cfg); // Recycling отключен

    auto meta = MakeMeta();
    meta.markedForRecycle = true;
    EXPECT_TRUE(policy.ShouldRecycle(meta));
}

// --- Disabled не утилизирует ---

TEST_F(RecyclingPolicyTest, DisabledPolicyDoesNotRecycle) {
    PoolConfig cfg;
    cfg.maxObjectAgeMs = 0;
    cfg.maxCallCount = 0;
    policy.Configure(cfg);

    auto meta = MakeMeta(99999);
    EXPECT_FALSE(policy.ShouldRecycle(meta));
}

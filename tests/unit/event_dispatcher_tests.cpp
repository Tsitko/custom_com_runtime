#include <gtest/gtest.h>
#include <monitoring/event_dispatcher.h>

#include <atomic>
#include <thread>
#include <vector>
#include <chrono>

using namespace custom;

class EventDispatcherTest : public ::testing::Test {
protected:
    EventDispatcher dispatcher;
};

// --- Подписка ---

TEST_F(EventDispatcherTest, SubscribeReturnsNonZeroId) {
    uint64_t id = dispatcher.Subscribe([](const PoolEventData&) {});
    EXPECT_NE(0u, id);
}

TEST_F(EventDispatcherTest, SubscribeNullCallbackReturnsZero) {
    uint64_t id = dispatcher.Subscribe(nullptr);
    EXPECT_EQ(0u, id);
}

TEST_F(EventDispatcherTest, MultipleSubscribersGetUniqueIds) {
    uint64_t id1 = dispatcher.Subscribe([](const PoolEventData&) {});
    uint64_t id2 = dispatcher.Subscribe([](const PoolEventData&) {});
    EXPECT_NE(id1, id2);
}

// --- Fire ---

TEST_F(EventDispatcherTest, FireCallsSubscriber) {
    bool called = false;
    PoolEvent receivedEvent = PoolEvent::Error;

    dispatcher.Subscribe([&](const PoolEventData& data) {
        called = true;
        receivedEvent = data.event;
    });

    PoolEventData data;
    data.event = PoolEvent::ObjectCreated;
    data.objectId = 42;
    dispatcher.Fire(data);

    EXPECT_TRUE(called);
    EXPECT_EQ(PoolEvent::ObjectCreated, receivedEvent);
}

TEST_F(EventDispatcherTest, FireCallsAllSubscribers) {
    std::atomic<int> callCount{0};

    dispatcher.Subscribe([&](const PoolEventData&) { callCount++; });
    dispatcher.Subscribe([&](const PoolEventData&) { callCount++; });
    dispatcher.Subscribe([&](const PoolEventData&) { callCount++; });

    PoolEventData data;
    data.event = PoolEvent::ObjectAcquired;
    dispatcher.Fire(data);

    EXPECT_EQ(3, callCount.load());
}

TEST_F(EventDispatcherTest, FireWithNoSubscribersIsSafe) {
    PoolEventData data;
    data.event = PoolEvent::ObjectCreated;
    EXPECT_NO_THROW(dispatcher.Fire(data));
}

// --- Unsubscribe ---

TEST_F(EventDispatcherTest, UnsubscribeStopsNotifications) {
    int callCount = 0;
    uint64_t id = dispatcher.Subscribe([&](const PoolEventData&) { callCount++; });

    PoolEventData data;
    data.event = PoolEvent::ObjectCreated;
    dispatcher.Fire(data);
    EXPECT_EQ(1, callCount);

    dispatcher.Unsubscribe(id);
    dispatcher.Fire(data);
    EXPECT_EQ(1, callCount); // Не вызван повторно
}

TEST_F(EventDispatcherTest, UnsubscribeInvalidIdIsSafe) {
    EXPECT_NO_THROW(dispatcher.Unsubscribe(999));
}

// --- Потокобезопасность ---

TEST_F(EventDispatcherTest, ConcurrentSubscribeAndFire) {
    std::atomic<int> totalCalls{0};
    constexpr int kThreads = 10;
    constexpr int kIterations = 100;

    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    // Половина потоков подписываются, половина стреляют
    for (int t = 0; t < kThreads; ++t) {
        if (t % 2 == 0) {
            threads.emplace_back([&]() {
                for (int i = 0; i < kIterations; ++i) {
                    dispatcher.Subscribe([&](const PoolEventData&) {
                        totalCalls.fetch_add(1);
                    });
                }
            });
        } else {
            threads.emplace_back([&]() {
                for (int i = 0; i < kIterations; ++i) {
                    PoolEventData data;
                    data.event = PoolEvent::ObjectCreated;
                    dispatcher.Fire(data);
                }
            });
        }
    }

    for (auto& t : threads) t.join();

    // Если дошли сюда без crash/deadlock — тест пройден
    EXPECT_GT(totalCalls.load(), 0);
}

// --- GetSubscriberCount ---

TEST_F(EventDispatcherTest, GetSubscriberCountTracksCorrectly) {
    EXPECT_EQ(0u, dispatcher.GetSubscriberCount());

    uint64_t id1 = dispatcher.Subscribe([](const PoolEventData&) {});
    EXPECT_EQ(1u, dispatcher.GetSubscriberCount());

    uint64_t id2 = dispatcher.Subscribe([](const PoolEventData&) {});
    EXPECT_EQ(2u, dispatcher.GetSubscriberCount());

    dispatcher.Unsubscribe(id1);
    EXPECT_EQ(1u, dispatcher.GetSubscriberCount());

    dispatcher.Unsubscribe(id2);
    EXPECT_EQ(0u, dispatcher.GetSubscriberCount());
}

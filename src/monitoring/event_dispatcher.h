#pragma once

#include <custom/pool_events.h>

#include <mutex>
#include <unordered_map>
#include <cstdint>
#include <atomic>

namespace custom {

/// Диспетчер событий пула — потокобезопасная подписка и рассылка
class EventDispatcher {
public:
    EventDispatcher() = default;
    ~EventDispatcher() = default;

    EventDispatcher(const EventDispatcher&) = delete;
    EventDispatcher& operator=(const EventDispatcher&) = delete;

    /// Подписаться на все события. Возвращает ID подписки
    uint64_t Subscribe(EventCallback callback);

    /// Отписаться по ID
    void Unsubscribe(uint64_t subscriptionId);

    /// Отправить событие всем подписчикам (без удержания lock)
    void Fire(const PoolEventData& data);

    /// Количество подписчиков
    size_t GetSubscriberCount() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, EventCallback> subscribers_;
    std::atomic<uint64_t> nextId_{1};
};

} // namespace custom

#include "event_dispatcher.h"

#include <vector>

namespace custom {

uint64_t EventDispatcher::Subscribe(EventCallback callback) {
    if (!callback) return 0;

    uint64_t id = nextId_.fetch_add(1, std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(mutex_);
    subscribers_.emplace(id, std::move(callback));
    return id;
}

void EventDispatcher::Unsubscribe(uint64_t subscriptionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    subscribers_.erase(subscriptionId);
}

void EventDispatcher::Fire(const PoolEventData& data) {
    // Copy-on-read: копируем подписчиков под lock, вызываем без lock
    std::vector<EventCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks.reserve(subscribers_.size());
        for (const auto& [id, cb] : subscribers_) {
            callbacks.push_back(cb);
        }
    }

    for (const auto& cb : callbacks) {
        cb(data);
    }
}

size_t EventDispatcher::GetSubscriberCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscribers_.size();
}

} // namespace custom

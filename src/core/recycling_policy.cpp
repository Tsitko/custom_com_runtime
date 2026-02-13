#include "recycling_policy.h"

#include <chrono>

namespace custom {

void RecyclingPolicy::Configure(const PoolConfig& config) {
    maxObjectAgeMs_ = config.maxObjectAgeMs;
    maxCallCount_ = config.maxCallCount;
}

bool RecyclingPolicy::ShouldRecycle(const ObjectMetadata& meta) const {
    if (meta.markedForRecycle) return true;

    // Проверка по возрасту
    if (maxObjectAgeMs_ > 0) {
        auto age = std::chrono::steady_clock::now() - meta.createdAt;
        auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(age).count();
        if (ageMs >= static_cast<int64_t>(maxObjectAgeMs_)) {
            return true;
        }
    }

    // Проверка по количеству вызовов
    if (maxCallCount_ > 0 && meta.callCount >= maxCallCount_) {
        return true;
    }

    return false;
}

bool RecyclingPolicy::IsEnabled() const {
    return maxObjectAgeMs_ > 0 || maxCallCount_ > 0;
}

} // namespace custom

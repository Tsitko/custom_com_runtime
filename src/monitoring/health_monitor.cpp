#include "health_monitor.h"

namespace custom {

void HealthMonitor::Configure(const PoolConfig& config) {
    orphanTimeoutMs_ = config.orphanTimeoutMs;
    hungCallTimeoutMs_ = config.hungCallTimeoutMs;
}

HealthCheckResult HealthMonitor::CheckActive(
    const std::unordered_map<IUnknown*, ObjectMetadata>& active) const {

    HealthCheckResult result;
    auto now = std::chrono::steady_clock::now();

    for (const auto& [ptr, meta] : active) {
        // Orphan detection: объект без обращений дольше orphanTimeoutMs
        if (orphanTimeoutMs_ > 0) {
            auto sinceAccess = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - meta.lastAccessAt).count();
            if (sinceAccess >= static_cast<int64_t>(orphanTimeoutMs_)) {
                result.orphans.push_back(ptr);
            }
        }

        // Hung call detection: вызов длится дольше hungCallTimeoutMs
        if (hungCallTimeoutMs_ > 0 && meta.callStartedAt.time_since_epoch().count() > 0) {
            auto callDuration = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - meta.callStartedAt).count();
            if (callDuration >= static_cast<int64_t>(hungCallTimeoutMs_)) {
                result.hungCalls.push_back(ptr);
            }
        }
    }

    return result;
}

bool HealthMonitor::IsOrphanDetectionEnabled() const {
    return orphanTimeoutMs_ > 0;
}

bool HealthMonitor::IsHungDetectionEnabled() const {
    return hungCallTimeoutMs_ > 0;
}

} // namespace custom

#pragma once

#include <custom/pool_config.h>
#include <core/object_metadata.h>
#include "event_dispatcher.h"

#include <chrono>
#include <unordered_map>
#include <vector>
#include <cstdint>

namespace custom {

/// Результат проверки health monitor
struct HealthCheckResult {
    std::vector<IUnknown*> orphans;     ///< Orphan-объекты (без обращений слишком долго)
    std::vector<IUnknown*> hungCalls;   ///< Объекты с зависшими вызовами
};

/// Enhanced Health Monitor — orphan и hung call detection
class HealthMonitor {
public:
    HealthMonitor() = default;

    /// Настроить из конфига
    void Configure(const PoolConfig& config);

    /// Проверить active-объекты на orphan/hung
    HealthCheckResult CheckActive(
        const std::unordered_map<IUnknown*, ObjectMetadata>& active) const;

    /// Включён ли orphan detection
    bool IsOrphanDetectionEnabled() const;

    /// Включён ли hung call detection
    bool IsHungDetectionEnabled() const;

private:
    uint32_t orphanTimeoutMs_ = 0;
    uint32_t hungCallTimeoutMs_ = 0;
};

} // namespace custom

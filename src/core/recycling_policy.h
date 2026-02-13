#pragma once

#include <custom/pool_config.h>
#include "object_metadata.h"

namespace custom {

/// Политика утилизации объектов — определяет, когда объект нужно пересоздать
class RecyclingPolicy {
public:
    RecyclingPolicy() = default;

    /// Настроить политику из конфига
    void Configure(const PoolConfig& config);

    /// Проверить, нужно ли утилизировать объект
    bool ShouldRecycle(const ObjectMetadata& meta) const;

    /// Включена ли политика recycling
    bool IsEnabled() const;

private:
    uint32_t maxObjectAgeMs_ = 0;
    uint32_t maxCallCount_ = 0;
};

} // namespace custom

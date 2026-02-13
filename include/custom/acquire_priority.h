#pragma once

#include <cstdint>

namespace custom {

/// Приоритет запроса Acquire
enum class AcquirePriority : uint32_t {
    High = 0,     ///< Высокий приоритет (обслуживается первым)
    Normal = 1,   ///< Нормальный приоритет (по умолчанию)
    Low = 2       ///< Низкий приоритет (обслуживается последним)
};

} // namespace custom

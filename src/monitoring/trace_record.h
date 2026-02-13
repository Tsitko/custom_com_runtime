#pragma once

#include <custom/trace_context.h>
#include <cstdint>
#include <string>
#include <chrono>

namespace custom {

/// Запись трассировки — один span операции
struct TraceRecord {
    TraceContext context;                                ///< Контекст (traceId, spanId, parentSpanId)
    std::string operation;                               ///< Название операции ("Acquire", "Execute", "Release")
    std::chrono::steady_clock::time_point startTime;     ///< Время начала
    uint64_t durationUs = 0;                             ///< Длительность (микросекунды)
    int32_t result = 0;                                  ///< HRESULT результат
    uint64_t objectId = 0;                               ///< ID COM-объекта (если применимо)
};

} // namespace custom

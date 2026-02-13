#pragma once

#include <cstdint>

namespace custom {

/// Статистика пула COM-объектов
struct PoolStats {
    uint64_t totalCreated = 0;          ///< Всего объектов создано (за всё время)
    uint64_t totalDestroyed = 0;        ///< Всего объектов уничтожено
    uint64_t totalAcquired = 0;         ///< Всего Acquire() вызовов (успешных)
    uint64_t totalReleased = 0;         ///< Всего Release() вызовов
    uint64_t totalErrors = 0;           ///< Всего ошибок (создание, health check, etc.)
    uint64_t totalTimeouts = 0;         ///< Всего таймаутов при Acquire()
    uint32_t peakActive = 0;            ///< Максимум одновременно активных объектов
    uint32_t currentActive = 0;         ///< Сейчас активных (у клиентов)
    uint32_t currentIdle = 0;           ///< Сейчас в idle queue

    // Phase 2 счётчики
    uint64_t totalRecycled = 0;         ///< Всего объектов утилизировано (recycling)
    uint64_t totalJitaActivations = 0;  ///< Всего JITA-активаций
    uint64_t totalCompensations = 0;    ///< Всего compensation handler вызовов
    uint64_t totalOrphansDetected = 0;  ///< Всего orphan-объектов обнаружено
    uint64_t totalHungDetected = 0;     ///< Всего hung вызовов обнаружено

    // Phase 4 счётчики
    uint32_t circuitBreakerState = 0;           ///< Состояние CB (0=Closed, 1=Open, 2=HalfOpen)
    uint64_t totalCircuitBreakerTrips = 0;      ///< Всего переходов Closed→Open
    uint64_t totalHighPriorityAcquires = 0;     ///< Acquire с High priority
    uint64_t totalLowPriorityAcquires = 0;      ///< Acquire с Low priority
};

} // namespace custom

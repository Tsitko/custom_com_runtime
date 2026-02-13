#pragma once

#include <objbase.h>
#include <cstdint>
#include <custom/acquire_priority.h>

namespace custom {

/// Модель apartment threading для COM-объектов
enum class ApartmentModel : uint32_t {
    MTA = 0,  ///< Multi-Threaded Apartment (по умолчанию, без overhead)
    STA = 1,  ///< Single-Threaded Apartment (выделенный поток)
    NA  = 2   ///< Neutral Apartment (как MTA, без привязки)
};

/// Конфигурация пула COM-объектов
struct PoolConfig {
    CLSID clsid = {};                      ///< CLSID создаваемых объектов
    uint32_t minSize = 2;                   ///< Минимальный размер пула (создаётся при Initialize)
    uint32_t maxSize = 10;                  ///< Максимальный размер пула
    uint32_t acquireTimeoutMs = 5000;       ///< Таймаут ожидания свободного объекта (мс)
    uint32_t healthCheckIntervalMs = 30000; ///< Интервал health check (мс), 0 = отключён

    // Phase 2
    bool enableJita = false;                ///< JITA-режим: объект выдаётся на время вызова
    uint32_t maxObjectAgeMs = 0;            ///< Макс. возраст объекта (мс), 0 = отключено
    uint32_t maxCallCount = 0;              ///< Макс. число вызовов до recycling, 0 = отключено
    uint32_t orphanTimeoutMs = 0;           ///< Таймаут orphan detection (мс), 0 = отключено
    uint32_t hungCallTimeoutMs = 0;         ///< Таймаут hung call detection (мс), 0 = отключено
    ApartmentModel apartmentModel = ApartmentModel::MTA; ///< Модель apartment threading

    // Phase 4: Priority Queue
    AcquirePriority defaultPriority = AcquirePriority::Normal; ///< Приоритет по умолчанию

    // Phase 4: Circuit Breaker
    bool circuitBreakerEnabled = false;          ///< Включён ли circuit breaker
    uint32_t circuitBreakerErrorThreshold = 5;   ///< Порог последовательных ошибок для Open
    uint32_t circuitBreakerCooldownMs = 10000;   ///< Cooldown в Open (мс)
    uint32_t circuitBreakerHalfOpenMaxProbes = 1; ///< Макс. probe-запросов в HalfOpen
};

} // namespace custom

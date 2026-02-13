#pragma once

#include <cstdint>
#include <functional>
#include <Unknwn.h>

namespace custom {

/// Типы событий пула
enum class PoolEvent : uint32_t {
    ObjectCreated,      ///< Объект создан
    ObjectDestroyed,    ///< Объект уничтожен
    ObjectAcquired,     ///< Объект выдан клиенту
    ObjectReleased,     ///< Объект возвращён в пул
    ObjectRecycled,     ///< Объект утилизирован (recycling)
    ObjectActivated,    ///< JITA: объект активирован для вызова
    ObjectDeactivated,  ///< JITA: объект деактивирован после вызова
    HealthCheckFailed,  ///< Объект не прошёл health check
    OrphanDetected,     ///< Обнаружен orphan-объект
    HungCallDetected,   ///< Обнаружен зависший вызов
    CompensationFired,  ///< Вызван compensation handler
    Error,              ///< Общая ошибка
    // Phase 4
    CircuitBreakerOpened,  ///< Circuit breaker перешёл в Open
    CircuitBreakerClosed,  ///< Circuit breaker перешёл в Closed
    CircuitBreakerHalfOpen, ///< Circuit breaker перешёл в HalfOpen
    ConfigUpdated           ///< Конфигурация обновлена (hot reload)
};

/// Данные события пула
struct PoolEventData {
    PoolEvent event = PoolEvent::Error;
    uint64_t objectId = 0;        ///< ID объекта (0 = не применимо)
    HRESULT hr = S_OK;            ///< HRESULT (для событий ошибок)
    const char* message = nullptr; ///< Доп. сообщение (может быть nullptr)
    // Phase 4: tracing
    uint64_t traceId = 0;         ///< ID трассировки (0 = не задан)
    uint64_t spanId = 0;          ///< ID span (0 = не задан)
};

/// Тип callback-функции для подписки на события
using EventCallback = std::function<void(const PoolEventData&)>;

} // namespace custom

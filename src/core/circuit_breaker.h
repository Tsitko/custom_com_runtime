#pragma once

#include <custom/pool_events.h>
#include <monitoring/event_dispatcher.h>

#include <mutex>
#include <chrono>
#include <cstdint>

namespace custom {

/// Конфигурация circuit breaker
struct CircuitBreakerConfig {
    bool enabled = false;                 ///< Включён ли circuit breaker
    uint32_t errorThreshold = 5;          ///< Число последовательных ошибок для перехода в Open
    uint32_t cooldownMs = 10000;          ///< Время в Open до перехода в HalfOpen (мс)
    uint32_t halfOpenMaxProbes = 1;       ///< Макс. число probe-запросов в HalfOpen
};

/// Состояние circuit breaker
enum class CircuitBreakerState : uint32_t {
    Closed = 0,    ///< Нормальная работа
    Open = 1,      ///< Отклонение запросов
    HalfOpen = 2   ///< Пробные запросы
};

/// Circuit breaker — защита от каскадных сбоев
class CircuitBreaker {
public:
    CircuitBreaker();

    /// Настроить circuit breaker
    void Configure(const CircuitBreakerConfig& config, EventDispatcher* dispatcher = nullptr);

    /// Проверить, допустим ли запрос
    /// @return true — запрос разрешён, false — отклонён (circuit open)
    bool AllowRequest();

    /// Зарегистрировать успешный результат
    void RecordSuccess();

    /// Зарегистрировать ошибку
    void RecordFailure();

    /// Получить текущее состояние
    CircuitBreakerState GetState() const;

    /// Сбросить в Closed
    void Reset();

    /// Включён ли
    bool IsEnabled() const;

    /// Общее число трипов (Closed→Open)
    uint64_t GetTotalTrips() const;

private:
    void TransitionTo(CircuitBreakerState newState);

    mutable std::mutex mutex_;
    CircuitBreakerConfig config_;
    CircuitBreakerState state_;
    EventDispatcher* dispatcher_;

    uint32_t consecutiveErrors_;
    uint32_t halfOpenProbes_;
    std::chrono::steady_clock::time_point openedAt_;
    uint64_t totalTrips_;
};

} // namespace custom

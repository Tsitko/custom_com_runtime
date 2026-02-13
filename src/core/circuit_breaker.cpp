#include "circuit_breaker.h"

namespace custom {

CircuitBreaker::CircuitBreaker()
    : state_(CircuitBreakerState::Closed)
    , dispatcher_(nullptr)
    , consecutiveErrors_(0)
    , halfOpenProbes_(0)
    , totalTrips_(0) {
}

void CircuitBreaker::Configure(const CircuitBreakerConfig& config,
                               EventDispatcher* dispatcher) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
    dispatcher_ = dispatcher;
    state_ = CircuitBreakerState::Closed;
    consecutiveErrors_ = 0;
    halfOpenProbes_ = 0;
    totalTrips_ = 0;
}

bool CircuitBreaker::AllowRequest() {
    if (!config_.enabled) return true;

    std::lock_guard<std::mutex> lock(mutex_);

    switch (state_) {
        case CircuitBreakerState::Closed:
            return true;

        case CircuitBreakerState::Open: {
            // Проверяем cooldown
            auto elapsed = std::chrono::steady_clock::now() - openedAt_;
            auto cooldown = std::chrono::milliseconds(config_.cooldownMs);
            if (elapsed >= cooldown) {
                TransitionTo(CircuitBreakerState::HalfOpen);
                halfOpenProbes_ = 1;
                return true;
            }
            return false;
        }

        case CircuitBreakerState::HalfOpen:
            if (halfOpenProbes_ < config_.halfOpenMaxProbes) {
                halfOpenProbes_++;
                return true;
            }
            return false;
    }

    return false;
}

void CircuitBreaker::RecordSuccess() {
    if (!config_.enabled) return;

    std::lock_guard<std::mutex> lock(mutex_);

    switch (state_) {
        case CircuitBreakerState::HalfOpen:
            // Probe прошёл — возвращаемся в Closed
            TransitionTo(CircuitBreakerState::Closed);
            consecutiveErrors_ = 0;
            halfOpenProbes_ = 0;
            break;

        case CircuitBreakerState::Closed:
            consecutiveErrors_ = 0;
            break;

        default:
            break;
    }
}

void CircuitBreaker::RecordFailure() {
    if (!config_.enabled) return;

    std::lock_guard<std::mutex> lock(mutex_);

    switch (state_) {
        case CircuitBreakerState::Closed:
            consecutiveErrors_++;
            if (consecutiveErrors_ >= config_.errorThreshold) {
                TransitionTo(CircuitBreakerState::Open);
                openedAt_ = std::chrono::steady_clock::now();
                totalTrips_++;
            }
            break;

        case CircuitBreakerState::HalfOpen:
            // Probe провалился — обратно в Open
            TransitionTo(CircuitBreakerState::Open);
            openedAt_ = std::chrono::steady_clock::now();
            totalTrips_++;
            halfOpenProbes_ = 0;
            break;

        default:
            break;
    }
}

CircuitBreakerState CircuitBreaker::GetState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

void CircuitBreaker::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = CircuitBreakerState::Closed;
    consecutiveErrors_ = 0;
    halfOpenProbes_ = 0;
}

bool CircuitBreaker::IsEnabled() const {
    return config_.enabled;
}

uint64_t CircuitBreaker::GetTotalTrips() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return totalTrips_;
}

void CircuitBreaker::TransitionTo(CircuitBreakerState newState) {
    // Вызывается под lock
    if (state_ == newState) return;
    state_ = newState;

    if (dispatcher_) {
        PoolEventData evt;
        evt.objectId = 0;
        evt.hr = S_OK;

        switch (newState) {
            case CircuitBreakerState::Open:
                evt.event = PoolEvent::CircuitBreakerOpened;
                evt.message = "Circuit breaker opened";
                break;
            case CircuitBreakerState::Closed:
                evt.event = PoolEvent::CircuitBreakerClosed;
                evt.message = "Circuit breaker closed";
                break;
            case CircuitBreakerState::HalfOpen:
                evt.event = PoolEvent::CircuitBreakerHalfOpen;
                evt.message = "Circuit breaker half-open";
                break;
        }

        dispatcher_->Fire(evt);
    }
}

} // namespace custom

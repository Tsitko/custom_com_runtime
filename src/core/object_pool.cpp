#include "object_pool.h"
#include "pool_session.h"
#include <proxy/jita_session.h>
#include <custom/scoped_com.h>
#include <custom/trace_context.h>

#include <algorithm>
#include <chrono>

namespace custom {

ObjectPool::ObjectPool() = default;

ObjectPool::~ObjectPool() {
    Shutdown();
}

void ObjectPool::SetFactory(ObjectFactory factory) {
    factory_ = std::move(factory);
}

HRESULT ObjectPool::CreateObjectWithMetadata(ObjectMetadata& meta) {
    IUnknown* obj = nullptr;
    HRESULT hr;

    if (factory_) {
        hr = factory_(&obj);
    } else {
        hr = CoCreateInstance(
            config_.clsid, nullptr,
            CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
            IID_IUnknown, reinterpret_cast<void**>(&obj)
        );
    }

    if (SUCCEEDED(hr)) {
        auto now = std::chrono::steady_clock::now();
        meta.obj = obj;
        meta.objectId = nextObjectId_.fetch_add(1, std::memory_order_relaxed);
        meta.createdAt = now;
        meta.lastAccessAt = now;
        meta.callStartedAt = {};
        meta.callCount = 0;
        meta.markedForRecycle = false;

        totalCreated_.fetch_add(1, std::memory_order_relaxed);
        eventDispatcher_.Fire({PoolEvent::ObjectCreated, meta.objectId, S_OK, nullptr});
    } else {
        totalErrors_.fetch_add(1, std::memory_order_relaxed);
        eventDispatcher_.Fire({PoolEvent::Error, 0, hr, "CreateObject failed"});
    }

    return hr;
}

HRESULT ObjectPool::CreateObject(IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    ObjectMetadata meta;
    HRESULT hr = CreateObjectWithMetadata(meta);
    if (SUCCEEDED(hr)) {
        *ppObj = meta.obj;
    }
    return hr;
}

HRESULT ObjectPool::Initialize(const PoolConfig& config) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (running_.load()) return E_UNEXPECTED;

    config_ = config;
    recyclingPolicy_.Configure(config_);
    healthMonitor_.Configure(config_);

    // Circuit Breaker
    CircuitBreakerConfig cbConfig;
    cbConfig.enabled = config_.circuitBreakerEnabled;
    cbConfig.errorThreshold = config_.circuitBreakerErrorThreshold;
    cbConfig.cooldownMs = config_.circuitBreakerCooldownMs;
    cbConfig.halfOpenMaxProbes = config_.circuitBreakerHalfOpenMaxProbes;
    circuitBreaker_.Configure(cbConfig, &eventDispatcher_);

    if (config_.minSize > config_.maxSize) {
        return E_INVALIDARG;
    }

    // Создаём minSize объектов
    for (uint32_t i = 0; i < config_.minSize; ++i) {
        ObjectMetadata meta;
        HRESULT hr = CreateObjectWithMetadata(meta);
        if (FAILED(hr)) {
            // Откатываем: освобождаем уже созданные
            for (auto& m : idle_) {
                m.obj->Release();
                totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
            }
            idle_.clear();
            return hr;
        }
        idle_.push_back(std::move(meta));
    }

    running_.store(true);

    // Запускаем health check поток
    if (config_.healthCheckIntervalMs > 0) {
        healthThread_ = std::thread(&ObjectPool::HealthCheckLoop, this);
    }

    return S_OK;
}

HRESULT ObjectPool::AcquireObject(DWORD timeoutMs, IUnknown** ppObj,
                                  uint64_t* pObjectId,
                                  TraceContext* pTraceCtx,
                                  AcquirePriority priority) {
    if (!ppObj) return E_POINTER;
    *ppObj = nullptr;
    if (pObjectId) *pObjectId = 0;

    if (!running_.load()) return CO_E_NOT_SUPPORTED;

    // Circuit Breaker: отклоняем запрос если circuit open
    if (!circuitBreaker_.AllowRequest()) {
        totalErrors_.fetch_add(1, std::memory_order_relaxed);
        return CO_E_SERVER_EXEC_FAILURE;
    }

    // Статистика приоритетов
    if (priority == AcquirePriority::High) {
        totalHighPriorityAcquires_.fetch_add(1, std::memory_order_relaxed);
    } else if (priority == AcquirePriority::Low) {
        totalLowPriorityAcquires_.fetch_add(1, std::memory_order_relaxed);
    }

    auto acquireStart = std::chrono::steady_clock::now();

    DWORD timeout = (timeoutMs > 0) ? timeoutMs : config_.acquireTimeoutMs;

    std::unique_lock<std::mutex> lock(mutex_);

    auto deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeout);

    // Попытка взять объект сразу (если idle не пуст)
    if (!idle_.empty()) {
        goto take_object;
    }

    // Попытка создать новый
    {
        uint32_t total = static_cast<uint32_t>(idle_.size() + active_.size());
        if (total < config_.maxSize) {
            lock.unlock();
            ObjectMetadata meta;
            HRESULT hr = CreateObjectWithMetadata(meta);
            lock.lock();
            if (SUCCEEDED(hr)) {
                idle_.push_back(std::move(meta));
                goto take_object;
            }
        }
    }

    // Нет объектов — ожидаем с приоритетом
    {
        WaiterEntry waiter;
        waiter.priority = priority;
        waiter.ready = false;
        InsertWaiter(&waiter);

        while (!waiter.ready && running_.load()) {
            if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                RemoveWaiter(&waiter);
                if (waiter.ready && !idle_.empty()) {
                    goto take_object;
                }
                totalTimeouts_.fetch_add(1, std::memory_order_relaxed);
                circuitBreaker_.RecordFailure();
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
        }

        RemoveWaiter(&waiter);

        if (!running_.load()) {
            return CO_E_NOT_SUPPORTED;
        }

        // После пробуждения проверяем idle (мог быть recycled)
        if (idle_.empty()) {
            uint32_t total = static_cast<uint32_t>(idle_.size() + active_.size());
            if (total < config_.maxSize) {
                lock.unlock();
                ObjectMetadata meta;
                HRESULT hr = CreateObjectWithMetadata(meta);
                lock.lock();
                if (SUCCEEDED(hr)) {
                    idle_.push_back(std::move(meta));
                }
            }
            if (idle_.empty()) {
                totalTimeouts_.fetch_add(1, std::memory_order_relaxed);
                circuitBreaker_.RecordFailure();
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
        }
    }

take_object:
    // Берём объект из idle queue
    {
        ObjectMetadata meta = std::move(idle_.front());
        idle_.pop_front();

        meta.lastAccessAt = std::chrono::steady_clock::now();

        IUnknown* obj = meta.obj;
        uint64_t objectId = meta.objectId;
        active_.emplace(obj, std::move(meta));

        // Обновляем peak
        uint32_t currentActive = static_cast<uint32_t>(active_.size());
        uint32_t prevPeak = peakActive_.load(std::memory_order_relaxed);
        while (currentActive > prevPeak &&
               !peakActive_.compare_exchange_weak(prevPeak, currentActive,
                   std::memory_order_relaxed)) {
        }

        totalAcquired_.fetch_add(1, std::memory_order_relaxed);
        circuitBreaker_.RecordSuccess();

        auto acquireEnd = std::chrono::steady_clock::now();

        // Замер latency acquire
        acquireLatency_.Record(acquireStart, acquireEnd);

        // Трассировка
        auto traceCtx = TraceContext::CreateRoot();
        auto durationUs = std::chrono::duration_cast<std::chrono::microseconds>(
            acquireEnd - acquireStart).count();
        TraceRecord rec;
        rec.context = traceCtx;
        rec.operation = "Acquire";
        rec.startTime = acquireStart;
        rec.durationUs = static_cast<uint64_t>(durationUs);
        rec.result = S_OK;
        rec.objectId = objectId;
        traceCollector_.AddRecord(std::move(rec));

        if (pTraceCtx) *pTraceCtx = traceCtx;

        PoolEventData evtData;
        evtData.event = PoolEvent::ObjectAcquired;
        evtData.objectId = objectId;
        evtData.hr = S_OK;
        evtData.traceId = traceCtx.traceId;
        evtData.spanId = traceCtx.spanId;
        eventDispatcher_.Fire(evtData);

        *ppObj = obj;
        if (pObjectId) *pObjectId = objectId;
        return S_OK;
    }
}

HRESULT ObjectPool::Acquire(DWORD timeoutMs, IPoolSession** ppSession) {
    return Acquire(timeoutMs, config_.defaultPriority, ppSession);
}

HRESULT ObjectPool::Acquire(DWORD timeoutMs, AcquirePriority priority,
                            IPoolSession** ppSession) {
    if (!ppSession) return E_POINTER;
    *ppSession = nullptr;

    if (!running_.load()) return CO_E_NOT_SUPPORTED;

    // JITA-режим: создаём лёгкую сессию без немедленного acquire
    if (config_.enableJita) {
        uint64_t sessionId = nextObjectId_.fetch_add(1, std::memory_order_relaxed);
        totalJitaActivations_.fetch_add(1, std::memory_order_relaxed);
        *ppSession = new JitaSession(this, sessionId);
        return S_OK;
    }

    // Обычный режим: сразу выдаём объект
    IUnknown* obj = nullptr;
    uint64_t objectId = 0;
    TraceContext traceCtx;
    HRESULT hr = AcquireObject(timeoutMs, &obj, &objectId, &traceCtx, priority);
    if (FAILED(hr)) return hr;

    *ppSession = new PoolSession(obj, this, objectId, traceCtx);
    return S_OK;
}

void ObjectPool::ReturnObject(IUnknown* obj) {
    if (!obj) return;

    std::lock_guard<std::mutex> lock(mutex_);

    auto it = active_.find(obj);
    if (it == active_.end()) {
        return;
    }

    ObjectMetadata meta = std::move(it->second);
    active_.erase(it);

    if (running_.load()) {
        meta.lastAccessAt = std::chrono::steady_clock::now();
        meta.callStartedAt = {};
        uint64_t objectId = meta.objectId;

        // Проверяем recycling
        if (recyclingPolicy_.ShouldRecycle(meta)) {
            meta.obj->Release();
            totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
            totalRecycled_.fetch_add(1, std::memory_order_relaxed);
            totalReleased_.fetch_add(1, std::memory_order_relaxed);
            eventDispatcher_.Fire({PoolEvent::ObjectRecycled, objectId, S_OK, nullptr});
            eventDispatcher_.Fire({PoolEvent::ObjectDestroyed, objectId, S_OK, nullptr});
            // Объект уничтожен — будим ожидающих чтобы могли создать новый
            cv_.notify_all();
        } else {
            idle_.push_back(std::move(meta));
            totalReleased_.fetch_add(1, std::memory_order_relaxed);

            // Приоритетное пробуждение
            if (!waiters_.empty()) {
                auto* best = FindBestWaiter();
                if (best) best->ready = true;
                cv_.notify_all();
            } else {
                cv_.notify_one();
            }
            eventDispatcher_.Fire({PoolEvent::ObjectReleased, objectId, S_OK, nullptr});
        }
    } else {
        obj->Release();
        totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
        totalReleased_.fetch_add(1, std::memory_order_relaxed);
        cv_.notify_all();
    }
}

HRESULT ObjectPool::UpdateConfig(const PoolConfig& newConfig) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (!running_.load()) return CO_E_NOT_SUPPORTED;

    // Запрет смены immutable полей
    if (memcmp(&newConfig.clsid, &config_.clsid, sizeof(CLSID)) != 0) {
        return E_INVALIDARG;
    }
    if (newConfig.apartmentModel != config_.apartmentModel) {
        return E_INVALIDARG;
    }
    if (newConfig.minSize > newConfig.maxSize) {
        return E_INVALIDARG;
    }

    auto oldConfig = config_;
    config_ = newConfig;

    // Обновляем зависимые компоненты
    recyclingPolicy_.Configure(config_);
    healthMonitor_.Configure(config_);

    CircuitBreakerConfig cbConfig;
    cbConfig.enabled = config_.circuitBreakerEnabled;
    cbConfig.errorThreshold = config_.circuitBreakerErrorThreshold;
    cbConfig.cooldownMs = config_.circuitBreakerCooldownMs;
    cbConfig.halfOpenMaxProbes = config_.circuitBreakerHalfOpenMaxProbes;
    circuitBreaker_.Configure(cbConfig, &eventDispatcher_);

    // maxSize уменьшен → уничтожить лишние idle
    if (newConfig.maxSize < oldConfig.maxSize) {
        uint32_t total = static_cast<uint32_t>(idle_.size() + active_.size());
        while (total > newConfig.maxSize && !idle_.empty()) {
            auto meta = std::move(idle_.back());
            idle_.pop_back();
            meta.obj->Release();
            totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
            total--;
        }
    }

    // minSize увеличен → создать объекты до нового минимума
    if (newConfig.minSize > oldConfig.minSize) {
        uint32_t total = static_cast<uint32_t>(idle_.size() + active_.size());
        while (total < newConfig.minSize) {
            ObjectMetadata meta;
            HRESULT hr = CreateObjectWithMetadata(meta);
            if (FAILED(hr)) break;
            idle_.push_back(std::move(meta));
            total++;
        }
    }

    eventDispatcher_.Fire({PoolEvent::ConfigUpdated, 0, S_OK, "Configuration updated"});
    return S_OK;
}

PoolStats ObjectPool::GetStatistics() const {
    std::lock_guard<std::mutex> lock(mutex_);

    PoolStats stats;
    stats.totalCreated = totalCreated_.load(std::memory_order_relaxed);
    stats.totalDestroyed = totalDestroyed_.load(std::memory_order_relaxed);
    stats.totalAcquired = totalAcquired_.load(std::memory_order_relaxed);
    stats.totalReleased = totalReleased_.load(std::memory_order_relaxed);
    stats.totalErrors = totalErrors_.load(std::memory_order_relaxed);
    stats.totalTimeouts = totalTimeouts_.load(std::memory_order_relaxed);
    stats.peakActive = peakActive_.load(std::memory_order_relaxed);
    stats.currentActive = static_cast<uint32_t>(active_.size());
    stats.currentIdle = static_cast<uint32_t>(idle_.size());
    stats.totalRecycled = totalRecycled_.load(std::memory_order_relaxed);
    stats.totalJitaActivations = totalJitaActivations_.load(std::memory_order_relaxed);
    stats.totalCompensations = totalCompensations_.load(std::memory_order_relaxed);
    stats.totalOrphansDetected = totalOrphansDetected_.load(std::memory_order_relaxed);
    stats.totalHungDetected = totalHungDetected_.load(std::memory_order_relaxed);
    stats.circuitBreakerState = static_cast<uint32_t>(circuitBreaker_.GetState());
    stats.totalCircuitBreakerTrips = circuitBreaker_.GetTotalTrips();
    stats.totalHighPriorityAcquires = totalHighPriorityAcquires_.load(std::memory_order_relaxed);
    stats.totalLowPriorityAcquires = totalLowPriorityAcquires_.load(std::memory_order_relaxed);
    return stats;
}

void ObjectPool::Shutdown() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false)) {
        return;
    }

    cv_.notify_all();
    if (healthThread_.joinable()) {
        healthThread_.join();
    }

    std::lock_guard<std::mutex> lock(mutex_);

    for (auto& meta : idle_) {
        meta.obj->Release();
        totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
        eventDispatcher_.Fire({PoolEvent::ObjectDestroyed, meta.objectId, S_OK, nullptr});
    }
    idle_.clear();
}

void ObjectPool::HealthCheckLoop() {
    while (running_.load()) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock,
                std::chrono::milliseconds(config_.healthCheckIntervalMs),
                [this] { return !running_.load(); });
        }

        if (!running_.load()) break;

        RunHealthCheck();
    }
}

void ObjectPool::RunHealthCheck() {
    std::lock_guard<std::mutex> lock(mutex_);

    // Проверяем idle объекты через QueryInterface(IID_IUnknown)
    std::deque<ObjectMetadata> healthy;
    for (auto& meta : idle_) {
        IUnknown* test = nullptr;
        HRESULT hr = meta.obj->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&test));
        if (SUCCEEDED(hr)) {
            test->Release();
            healthy.push_back(std::move(meta));
        } else {
            meta.obj->Release();
            totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
            totalErrors_.fetch_add(1, std::memory_order_relaxed);
            eventDispatcher_.Fire({PoolEvent::HealthCheckFailed, meta.objectId, hr, "Object failed health check"});
            eventDispatcher_.Fire({PoolEvent::ObjectDestroyed, meta.objectId, S_OK, nullptr});
        }
    }

    // Recycling по возрасту/callCount для idle объектов
    if (recyclingPolicy_.IsEnabled()) {
        std::deque<ObjectMetadata> kept;
        for (auto& meta : healthy) {
            if (recyclingPolicy_.ShouldRecycle(meta)) {
                meta.obj->Release();
                totalDestroyed_.fetch_add(1, std::memory_order_relaxed);
                totalRecycled_.fetch_add(1, std::memory_order_relaxed);
                eventDispatcher_.Fire({PoolEvent::ObjectRecycled, meta.objectId, S_OK, nullptr});
                eventDispatcher_.Fire({PoolEvent::ObjectDestroyed, meta.objectId, S_OK, nullptr});
            } else {
                kept.push_back(std::move(meta));
            }
        }
        idle_ = std::move(kept);
    } else {
        idle_ = std::move(healthy);
    }

    // Orphan/Hung detection для active-объектов
    if (healthMonitor_.IsOrphanDetectionEnabled() || healthMonitor_.IsHungDetectionEnabled()) {
        auto checkResult = healthMonitor_.CheckActive(active_);
        for (auto* ptr : checkResult.orphans) {
            auto it = active_.find(ptr);
            if (it != active_.end()) {
                totalOrphansDetected_.fetch_add(1, std::memory_order_relaxed);
                eventDispatcher_.Fire({PoolEvent::OrphanDetected, it->second.objectId, S_OK, "Orphan object detected"});
            }
        }
        for (auto* ptr : checkResult.hungCalls) {
            auto it = active_.find(ptr);
            if (it != active_.end()) {
                totalHungDetected_.fetch_add(1, std::memory_order_relaxed);
                eventDispatcher_.Fire({PoolEvent::HungCallDetected, it->second.objectId, S_OK, "Hung call detected"});
            }
        }
    }

    // Восполняем до minSize если нужно
    uint32_t total = static_cast<uint32_t>(idle_.size() + active_.size());
    while (total < config_.minSize && running_.load()) {
        ObjectMetadata meta;
        HRESULT hr = CreateObjectWithMetadata(meta);
        if (FAILED(hr)) break;
        idle_.push_back(std::move(meta));
        total++;
    }
}

// --- Waiter management (вызывается под lock) ---

void ObjectPool::InsertWaiter(WaiterEntry* entry) {
    // Вставляем с сохранением порядка по приоритету (FIFO внутри уровня)
    auto it = waiters_.begin();
    while (it != waiters_.end() &&
           static_cast<uint32_t>((*it)->priority) <= static_cast<uint32_t>(entry->priority)) {
        ++it;
    }
    waiters_.insert(it, entry);
}

void ObjectPool::RemoveWaiter(WaiterEntry* entry) {
    waiters_.remove(entry);
}

WaiterEntry* ObjectPool::FindBestWaiter() {
    if (waiters_.empty()) return nullptr;
    return waiters_.front(); // Лучший = первый (наивысший приоритет)
}

std::string ObjectPool::GetPrometheusMetrics() const {
    auto stats = GetStatistics();
    auto snapshot = acquireLatency_.GetSnapshot();
    return MetricsExporter::GeneratePrometheusMetrics(stats, &snapshot);
}

uint64_t ObjectPool::Subscribe(EventCallback callback) {
    return eventDispatcher_.Subscribe(std::move(callback));
}

void ObjectPool::Unsubscribe(uint64_t subscriptionId) {
    eventDispatcher_.Unsubscribe(subscriptionId);
}

} // namespace custom

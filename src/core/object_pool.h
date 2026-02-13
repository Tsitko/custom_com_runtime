#pragma once

#include <custom/i_object_pool.h>
#include <custom/com_ptr.h>
#include <custom/acquire_priority.h>
#include <monitoring/event_dispatcher.h>
#include <monitoring/health_monitor.h>
#include <monitoring/latency_tracker.h>
#include <monitoring/metrics_exporter.h>
#include <monitoring/trace_collector.h>
#include "object_metadata.h"
#include "recycling_policy.h"
#include "circuit_breaker.h"

#include <mutex>
#include <condition_variable>
#include <deque>
#include <list>
#include <unordered_map>
#include <thread>
#include <atomic>
#include <functional>

namespace custom {

/// Запись ожидающего клиента для приоритетной очереди
struct WaiterEntry {
    AcquirePriority priority = AcquirePriority::Normal;
    bool ready = false;  ///< Пометка: объект готов для данного waiter
};

/// Реализация пула COM-объектов
class ObjectPool : public IObjectPool {
public:
    /// Фабрика для создания COM-объектов (для тестирования можно подменить)
    using ObjectFactory = std::function<HRESULT(IUnknown**)>;

    ObjectPool();
    ~ObjectPool() override;

    // IObjectPool
    HRESULT Initialize(const PoolConfig& config) override;
    HRESULT Acquire(DWORD timeoutMs, IPoolSession** ppSession) override;
    HRESULT Acquire(DWORD timeoutMs, AcquirePriority priority,
                    IPoolSession** ppSession) override;
    HRESULT UpdateConfig(const PoolConfig& newConfig) override;
    PoolStats GetStatistics() const override;
    void Shutdown() override;
    uint64_t Subscribe(EventCallback callback) override;
    void Unsubscribe(uint64_t subscriptionId) override;

    /// Установить кастомную фабрику объектов (для unit-тестов)
    void SetFactory(ObjectFactory factory);

    /// Вернуть объект в пул (вызывается из PoolSession)
    void ReturnObject(IUnknown* obj);

    /// Внутренний метод: взять объект из пула (для JITA и PoolSession)
    HRESULT AcquireObject(DWORD timeoutMs, IUnknown** ppObj,
                          uint64_t* pObjectId = nullptr,
                          TraceContext* pTraceCtx = nullptr,
                          AcquirePriority priority = AcquirePriority::Normal);

    /// Доступ к EventDispatcher (для JITA и других компонентов)
    EventDispatcher& GetEventDispatcher() { return eventDispatcher_; }

    /// Доступ к конфигу (для сессий)
    const PoolConfig& GetConfig() const { return config_; }

    /// Инкрементировать счётчик compensations (для сессий)
    void IncrementCompensations() { totalCompensations_.fetch_add(1, std::memory_order_relaxed); }

    /// Получить метрики в формате Prometheus
    std::string GetPrometheusMetrics() const;

    /// Доступ к LatencyTracker
    LatencyTracker& GetAcquireLatencyTracker() { return acquireLatency_; }

    /// Доступ к TraceCollector
    TraceCollector& GetTraceCollector() { return traceCollector_; }
    const TraceCollector& GetTraceCollector() const { return traceCollector_; }

private:
    /// Создать один COM-объект через фабрику (возвращает metadata)
    HRESULT CreateObjectWithMetadata(ObjectMetadata& meta);

    /// Создать один COM-объект через фабрику (legacy — для совместимости)
    HRESULT CreateObject(IUnknown** ppObj);

    /// Фоновый поток health check
    void HealthCheckLoop();

    /// Удалить "битые" объекты и восполнить пул до minSize
    void RunHealthCheck();

    /// Вставить waiter в список по приоритету (FIFO внутри уровня)
    void InsertWaiter(WaiterEntry* entry);

    /// Удалить waiter из списка
    void RemoveWaiter(WaiterEntry* entry);

    /// Найти лучшего waiter (наивысший приоритет)
    WaiterEntry* FindBestWaiter();

    PoolConfig config_;
    ObjectFactory factory_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;

    std::deque<ObjectMetadata> idle_;
    std::unordered_map<IUnknown*, ObjectMetadata> active_;
    std::list<WaiterEntry*> waiters_;

    std::thread healthThread_;
    std::atomic<bool> running_{false};

    EventDispatcher eventDispatcher_;
    RecyclingPolicy recyclingPolicy_;
    HealthMonitor healthMonitor_;
    LatencyTracker acquireLatency_;
    TraceCollector traceCollector_;
    CircuitBreaker circuitBreaker_;

    std::atomic<uint64_t> nextObjectId_{1};

    // Статистика (атомарные счётчики)
    std::atomic<uint64_t> totalCreated_{0};
    std::atomic<uint64_t> totalDestroyed_{0};
    std::atomic<uint64_t> totalAcquired_{0};
    std::atomic<uint64_t> totalReleased_{0};
    std::atomic<uint64_t> totalErrors_{0};
    std::atomic<uint64_t> totalTimeouts_{0};
    std::atomic<uint32_t> peakActive_{0};
    std::atomic<uint64_t> totalRecycled_{0};
    std::atomic<uint64_t> totalJitaActivations_{0};
    std::atomic<uint64_t> totalCompensations_{0};
    std::atomic<uint64_t> totalOrphansDetected_{0};
    std::atomic<uint64_t> totalHungDetected_{0};
    std::atomic<uint64_t> totalHighPriorityAcquires_{0};
    std::atomic<uint64_t> totalLowPriorityAcquires_{0};
};

} // namespace custom

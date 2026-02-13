#pragma once

#include <custom/i_object_pool.h>
#include <memory>
#include <atomic>
#include <mutex>

namespace custom {

/// Per-backend статистика
struct BackendStats {
    std::atomic<uint64_t> requests{0};   ///< Всего запросов
    std::atomic<uint64_t> errors{0};     ///< Всего ошибок
    std::atomic<uint64_t> timeouts{0};   ///< Всего таймаутов
};

/// A/B Router: маршрутизирует запросы между двумя IObjectPool по ratio
class AbRouter : public IObjectPool {
public:
    /// @param custom — Custom пул
    /// @param complus — COM+ пул
    /// @param customRatio — доля запросов к Custom (0.0 = всё complus, 1.0 = всё custom)
    AbRouter(std::shared_ptr<IObjectPool> custom,
             std::shared_ptr<IObjectPool> complus,
             double customRatio = 0.5);

    ~AbRouter() override = default;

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

    /// Изменить ratio на лету
    void SetCustomRatio(double ratio);

    /// Получить текущий ratio
    double GetCustomRatio() const;

    /// Per-backend статистика
    const BackendStats& GetCustomStats() const { return customStats_; }
    const BackendStats& GetComplusStats() const { return complusStats_; }

private:
    /// Выбрать backend по ratio
    IObjectPool* SelectBackend();

    std::shared_ptr<IObjectPool> custom_;
    std::shared_ptr<IObjectPool> complus_;

    std::atomic<uint32_t> ratioThreshold_;  ///< customRatio * 1000
    std::atomic<uint64_t> counter_{0};

    BackendStats customStats_;
    BackendStats complusStats_;
};

} // namespace custom

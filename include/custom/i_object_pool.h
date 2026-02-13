#pragma once

#include <custom/pool_config.h>
#include <custom/pool_stats.h>
#include <custom/pool_events.h>
#include <custom/i_pool_session.h>
#include <custom/acquire_priority.h>
#include <memory>

namespace custom {

/// Главный API пула COM-объектов
class IObjectPool {
public:
    virtual ~IObjectPool() = default;

    /// Инициализировать пул: создать minSize объектов
    virtual HRESULT Initialize(const PoolConfig& config) = 0;

    /// Получить объект из пула (или ждать до timeoutMs)
    /// @param timeoutMs — таймаут ожидания (0 = использовать config.acquireTimeoutMs)
    /// @param ppSession — [out] сессия клиента
    virtual HRESULT Acquire(DWORD timeoutMs, IPoolSession** ppSession) = 0;

    /// Получить объект из пула с указанным приоритетом
    virtual HRESULT Acquire(DWORD timeoutMs, AcquirePriority priority,
                            IPoolSession** ppSession) = 0;

    /// Обновить конфигурацию без рестарта (hot reload)
    virtual HRESULT UpdateConfig(const PoolConfig& newConfig) = 0;

    /// Получить текущую статистику пула
    virtual PoolStats GetStatistics() const = 0;

    /// Завершить работу пула, освободить все объекты
    virtual void Shutdown() = 0;

    /// Подписаться на события пула. Возвращает ID подписки
    virtual uint64_t Subscribe(EventCallback callback) = 0;

    /// Отписаться от событий по ID
    virtual void Unsubscribe(uint64_t subscriptionId) = 0;
};

} // namespace custom

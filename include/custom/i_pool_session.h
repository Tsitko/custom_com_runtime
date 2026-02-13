#pragma once

#include <Unknwn.h>
#include <functional>

namespace custom {

/// Сессия клиента — RAII-обёртка над COM-объектом из пула
class IPoolSession {
public:
    virtual ~IPoolSession() = default;

    /// Получить COM-интерфейс объекта
    /// @param riid — IID запрашиваемого интерфейса
    /// @param ppv — [out] указатель на интерфейс
    virtual HRESULT GetInterface(REFIID riid, void** ppv) = 0;

    /// JITA-like: выполнить callback с доступом к IUnknown объекта
    /// Объект активен только на время вызова
    virtual HRESULT Execute(std::function<HRESULT(IUnknown*)> fn) = 0;

    /// Явно освободить объект обратно в пул
    /// (также вызывается деструктором)
    virtual void Release() = 0;

    /// Установить compensation handler (вызывается при ошибке в Execute)
    virtual void SetCompensationHandler(std::function<void(HRESULT)> handler) = 0;
};

} // namespace custom

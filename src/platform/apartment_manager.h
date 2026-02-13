#pragma once

#include <custom/pool_config.h>
#include <Unknwn.h>

#include <mutex>
#include <thread>
#include <atomic>
#include <functional>
#include <condition_variable>
#include <queue>

namespace custom {

/// Менеджер COM apartments — управляет потоками для STA/MTA/NA
class ApartmentManager {
public:
    ApartmentManager();
    ~ApartmentManager();

    ApartmentManager(const ApartmentManager&) = delete;
    ApartmentManager& operator=(const ApartmentManager&) = delete;

    /// Инициализировать apartment модель
    HRESULT Initialize(ApartmentModel model);

    /// Завершить работу
    void Shutdown();

    /// Создать COM-объект в правильном apartment
    HRESULT CreateObject(REFCLSID clsid, IUnknown** ppObj);

    /// Создать COM-объект через фабрику в правильном apartment
    HRESULT CreateObjectWithFactory(
        std::function<HRESULT(IUnknown**)> factory, IUnknown** ppObj);

    /// Выполнить функцию в правильном apartment
    HRESULT ExecuteInApartment(std::function<HRESULT()> fn);

    /// Получить текущую модель
    ApartmentModel GetModel() const { return model_; }

    /// Запущен ли менеджер
    bool IsRunning() const { return running_.load(); }

private:
    /// Цикл STA-потока (message pump)
    void StaThreadLoop();

    /// Выполнить задачу в STA-потоке
    HRESULT PostToSta(std::function<HRESULT()> fn);

    struct StaTask {
        std::function<HRESULT()> fn;
        HRESULT* result;
        std::condition_variable* done;
        std::atomic<bool>* completed;
    };

    ApartmentModel model_ = ApartmentModel::MTA;
    std::atomic<bool> running_{false};

    // STA-поток
    std::thread staThread_;
    std::mutex staMutex_;
    std::condition_variable staCv_;
    std::queue<StaTask> staQueue_;
};

} // namespace custom

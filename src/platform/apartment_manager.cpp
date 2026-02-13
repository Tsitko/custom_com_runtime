#include "apartment_manager.h"
#include <custom/scoped_com.h>

#include <objbase.h>

namespace custom {

ApartmentManager::ApartmentManager() = default;

ApartmentManager::~ApartmentManager() {
    Shutdown();
}

HRESULT ApartmentManager::Initialize(ApartmentModel model) {
    if (running_.load()) return E_UNEXPECTED;

    model_ = model;
    running_.store(true);

    if (model_ == ApartmentModel::STA) {
        // Запускаем выделенный STA-поток
        staThread_ = std::thread(&ApartmentManager::StaThreadLoop, this);
    }

    return S_OK;
}

void ApartmentManager::Shutdown() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false)) {
        return;
    }

    if (model_ == ApartmentModel::STA) {
        staCv_.notify_all();
        if (staThread_.joinable()) {
            staThread_.join();
        }
    }
}

HRESULT ApartmentManager::CreateObject(REFCLSID clsid, IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    *ppObj = nullptr;

    auto createFn = [&]() -> HRESULT {
        return CoCreateInstance(
            clsid, nullptr,
            CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
            IID_IUnknown, reinterpret_cast<void**>(ppObj)
        );
    };

    if (model_ == ApartmentModel::STA) {
        return PostToSta(createFn);
    }

    // MTA/NA: прямой вызов
    return createFn();
}

HRESULT ApartmentManager::CreateObjectWithFactory(
    std::function<HRESULT(IUnknown**)> factory, IUnknown** ppObj) {
    if (!ppObj) return E_POINTER;
    if (!factory) return E_INVALIDARG;
    *ppObj = nullptr;

    auto createFn = [&]() -> HRESULT {
        return factory(ppObj);
    };

    if (model_ == ApartmentModel::STA) {
        return PostToSta(createFn);
    }

    return createFn();
}

HRESULT ApartmentManager::ExecuteInApartment(std::function<HRESULT()> fn) {
    if (!fn) return E_INVALIDARG;

    if (model_ == ApartmentModel::STA) {
        return PostToSta(std::move(fn));
    }

    // MTA/NA: прямой вызов (zero overhead)
    return fn();
}

void ApartmentManager::StaThreadLoop() {
    // Инициализируем COM в STA-режиме
    ScopedCom comInit(COINIT_APARTMENTTHREADED);
    if (!comInit.IsInitialized()) {
        running_.store(false);
        return;
    }

    while (running_.load()) {
        StaTask task;
        {
            std::unique_lock<std::mutex> lock(staMutex_);
            staCv_.wait(lock, [this] {
                return !staQueue_.empty() || !running_.load();
            });

            if (!running_.load() && staQueue_.empty()) break;

            if (staQueue_.empty()) continue;

            task = std::move(staQueue_.front());
            staQueue_.pop();
        }

        // Выполняем задачу в STA-потоке
        HRESULT hr = E_UNEXPECTED;
        if (task.fn) {
            hr = task.fn();
        }

        if (task.result) {
            *task.result = hr;
        }
        if (task.completed) {
            task.completed->store(true);
        }
        if (task.done) {
            task.done->notify_one();
        }
    }
}

HRESULT ApartmentManager::PostToSta(std::function<HRESULT()> fn) {
    if (!running_.load()) return CO_E_NOT_SUPPORTED;

    HRESULT result = E_UNEXPECTED;
    std::condition_variable done;
    std::atomic<bool> completed{false};
    std::mutex waitMutex;

    {
        std::lock_guard<std::mutex> lock(staMutex_);
        staQueue_.push({std::move(fn), &result, &done, &completed});
    }
    staCv_.notify_one();

    // Ждём завершения
    std::unique_lock<std::mutex> waitLock(waitMutex);
    done.wait(waitLock, [&] { return completed.load(); });

    return result;
}

} // namespace custom

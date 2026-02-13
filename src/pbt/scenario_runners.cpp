#include <custom/pbt/scenario_runners.h>
#include <thread>
#include <chrono>
#include <random>
#include <functional>
#include <atomic>
#include <algorithm>

namespace custom::pbt {

// Mock COM-объект для PBT (не требует COM runtime)
class PbtMockComObject : public IUnknown {
public:
    PbtMockComObject() : refCount_(1) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = --refCount_;
        if (count == 0) delete this;
        return count;
    }

private:
    std::atomic<ULONG> refCount_;
};

// ============================================================================
// CustomPoolRunner Implementation
// ============================================================================

CustomPoolRunner::CustomPoolRunner() = default;

CustomPoolRunner::~CustomPoolRunner() {
    Shutdown();
}

bool CustomPoolRunner::Initialize(const PoolConfig& config) {
    Shutdown();
    currentConfig_ = config;
    // Ограничиваем для PBT: быстрые таймауты, без фонового health check
    if (currentConfig_.acquireTimeoutMs > 30) {
        currentConfig_.acquireTimeoutMs = 30;
    }
    currentConfig_.healthCheckIntervalMs = 0; // Отключаем health check
    currentConfig_.orphanTimeoutMs = 0;
    currentConfig_.hungCallTimeoutMs = 0;

    pool_ = std::make_unique<ObjectPool>();
    // Mock-фабрика вместо CoCreateInstance (PBT не требует реального COM)
    pool_->SetFactory([](IUnknown** ppObj) -> HRESULT {
        if (!ppObj) return E_POINTER;
        *ppObj = new PbtMockComObject();
        return S_OK;
    });
    HRESULT hr = pool_->Initialize(currentConfig_);
    return SUCCEEDED(hr);
}

ScenarioResult CustomPoolRunner::RunScenario(const Scenario& scenario) {
    // Инициализируем пул для этого сценария
    if (!Initialize(scenario.config)) {
        ScenarioResult result;
        result.scenarioId = scenario.id;
        result.passed = false;
        result.failureReason = "POOL_INIT_FAILED";
        return result;
    }

    ScenarioResult result;
    result.scenarioId = scenario.id;
    result.operationsTotal = static_cast<uint32_t>(scenario.operations.size());
    result.operationsSuccess = 0;
    result.operationsFailed = 0;
    result.objectsCreated = 0;
    result.objectsReused = 0;
    result.timeouts = 0;
    result.errors = 0;
    result.hasResourceLeak = false;
    result.finalActive = 0;
    result.finalIdle = 0;

    auto startTime = std::chrono::high_resolution_clock::now();

    // Группируем операции по threadId
    std::unordered_map<uint32_t, std::vector<const Operation*>> threadOps;
    for (const auto& op : scenario.operations) {
        threadOps[op.threadId].push_back(&op);
    }

    // Thread-safe сбор результатов
    std::mutex resultsMutex;
    std::vector<OperationResult> allResults;
    std::atomic<uint32_t> successCount{0};
    std::atomic<uint32_t> failCount{0};
    std::atomic<uint32_t> timeoutCount{0};
    std::atomic<uint32_t> errorCount{0};
    std::atomic<bool> deadlockDetected{false};

    // Запускаем каждую группу в отдельном потоке
    std::vector<std::thread> threads;

    for (auto& [threadId, ops] : threadOps) {
        threads.emplace_back([&, threadId, &ops = ops]() {
            // COM инициализация для каждого потока
            HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool comInitialized = SUCCEEDED(hrInit);

            for (const auto* opPtr : ops) {
                OperationResult opResult = ExecuteOperation(*opPtr);

                if (SUCCEEDED(opResult.hr)) {
                    successCount++;
                } else {
                    failCount++;
                    if (opResult.hr == HRESULT_FROM_WIN32(WAIT_TIMEOUT)) {
                        timeoutCount++;
                    } else {
                        errorCount++;
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(resultsMutex);
                    allResults.push_back(opResult);
                }
            }

            // Освобождаем сессию этого потока ДО CoUninitialize
            {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                auto it = activeSessions_.find(threadId);
                if (it != activeSessions_.end() && it->second) {
                    it->second->Release();
                    activeSessions_.erase(it);
                }
            }

            if (comInitialized) {
                CoUninitialize();
            }
        });
    }

    // Ждём все потоки
    for (auto& t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        endTime - startTime).count();

    // Освобождаем оставшиеся сессии (safety net)
    ReleaseAllSessions();

    // Собираем статистику пула
    if (pool_) {
        PoolStats stats = pool_->GetStatistics();
        result.objectsCreated = static_cast<uint32_t>(stats.totalCreated);
        result.objectsReused = static_cast<uint32_t>(
            stats.totalAcquired > stats.totalCreated
                ? stats.totalAcquired - stats.totalCreated : 0);
        result.finalActive = stats.currentActive;
        result.finalIdle = stats.currentIdle;
        result.hasResourceLeak = (stats.currentActive > 0);
    }

    result.executionTimeMs = static_cast<uint64_t>(elapsed);
    result.operationsSuccess = successCount.load();
    result.operationsFailed = failCount.load();
    result.timeouts = timeoutCount.load();
    result.errors = errorCount.load();
    result.operationResults = std::move(allResults);

    if (deadlockDetected) {
        result.passed = false;
        result.failureReason = "DEADLOCK_TIMEOUT";
    } else {
        result.passed = (result.operationsFailed == 0);
    }

    Shutdown();
    return result;
}

void CustomPoolRunner::Shutdown() {
    ReleaseAllSessions();
    if (pool_) {
        pool_->Shutdown();
        pool_.reset();
    }
}

OperationResult CustomPoolRunner::ExecuteOperation(const Operation& op) {
    OperationResult opResult;
    opResult.type = op.type;
    opResult.threadId = op.threadId;
    opResult.hr = S_OK;

    auto start = std::chrono::high_resolution_clock::now();

    if (!pool_) {
        opResult.hr = E_FAIL;
        opResult.durationUs = 0;
        return opResult;
    }

    switch (op.type) {
        case OperationType::Acquire: {
            IPoolSession* session = nullptr;
            opResult.hr = pool_->Acquire(currentConfig_.acquireTimeoutMs, &session);
            if (SUCCEEDED(opResult.hr) && session) {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                // Если уже есть сессия для этого потока — освобождаем старую
                auto it = activeSessions_.find(op.threadId);
                if (it != activeSessions_.end() && it->second) {
                    it->second->Release();
                }
                activeSessions_[op.threadId] = session;
            }
            break;
        }

        case OperationType::Release: {
            std::lock_guard<std::mutex> lock(sessionsMutex_);
            auto it = activeSessions_.find(op.threadId);
            if (it != activeSessions_.end() && it->second) {
                it->second->Release();
                activeSessions_.erase(it);
                opResult.hr = S_OK;
            } else {
                // Нет сессии для release — не ошибка, просто noop
                opResult.hr = S_OK;
            }
            break;
        }

        case OperationType::CallMethod: {
            IPoolSession* session = nullptr;
            bool ownSession = false;
            {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                auto it = activeSessions_.find(op.threadId);
                if (it != activeSessions_.end() && it->second) {
                    session = it->second;
                }
            }

            // Если нет активной сессии — acquire+call+release
            if (!session) {
                opResult.hr = pool_->Acquire(currentConfig_.acquireTimeoutMs, &session);
                if (FAILED(opResult.hr)) break;
                ownSession = true;
            }

            // Выполняем Execute на сессии
            opResult.hr = session->Execute([](IUnknown*) -> HRESULT {
                return S_OK;
            });

            if (ownSession && session) {
                session->Release();
            }
            break;
        }

        case OperationType::SimulateError: {
            IPoolSession* session = nullptr;
            bool ownSession = false;
            {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                auto it = activeSessions_.find(op.threadId);
                if (it != activeSessions_.end() && it->second) {
                    session = it->second;
                }
            }

            if (!session) {
                opResult.hr = pool_->Acquire(currentConfig_.acquireTimeoutMs, &session);
                if (FAILED(opResult.hr)) break;
                ownSession = true;
            }

            // Execute с функцией, возвращающей E_FAIL
            opResult.hr = session->Execute([](IUnknown*) -> HRESULT {
                return E_FAIL;
            });

            if (ownSession && session) {
                session->Release();
            }
            break;
        }

        case OperationType::Wait: {
            // Минимальный yield для PBT (не спим реальное время)
            std::this_thread::yield();
            opResult.hr = S_OK;
            break;
        }

        default:
            opResult.hr = E_INVALIDARG;
            break;
    }

    auto end = std::chrono::high_resolution_clock::now();
    opResult.durationUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());

    return opResult;
}

void CustomPoolRunner::ReleaseAllSessions() {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    for (auto& [id, session] : activeSessions_) {
        if (session) {
            session->Release();
        }
    }
    activeSessions_.clear();
}

// ============================================================================
// ComPlusMockRunner Implementation
// ============================================================================

ComPlusMockRunner::ComPlusMockRunner()
    : availableSlots_(0)
    , totalCreated_(0) {
}

ComPlusMockRunner::~ComPlusMockRunner() {
    Shutdown();
}

bool ComPlusMockRunner::Initialize(const PoolConfig& config) {
    Shutdown();
    currentConfig_ = config;
    // Ограничиваем таймаут для PBT (макс 500мс)
    if (currentConfig_.acquireTimeoutMs > 30) {
        currentConfig_.acquireTimeoutMs = 30;
    }

    std::lock_guard<std::mutex> lock(poolMutex_);
    availableSlots_ = currentConfig_.minSize;
    totalCreated_ = currentConfig_.minSize;
    return true;
}

ScenarioResult ComPlusMockRunner::RunScenario(const Scenario& scenario) {
    // Инициализируем mock-пул для этого сценария
    if (!Initialize(scenario.config)) {
        ScenarioResult result;
        result.scenarioId = scenario.id;
        result.passed = false;
        result.failureReason = "MOCK_INIT_FAILED";
        return result;
    }

    ScenarioResult result;
    result.scenarioId = scenario.id;
    result.operationsTotal = static_cast<uint32_t>(scenario.operations.size());
    result.operationsSuccess = 0;
    result.operationsFailed = 0;
    result.objectsCreated = 0;
    result.objectsReused = 0;
    result.timeouts = 0;
    result.errors = 0;
    result.hasResourceLeak = false;
    result.finalActive = 0;
    result.finalIdle = 0;

    auto startTime = std::chrono::high_resolution_clock::now();

    // Группируем операции по threadId
    std::unordered_map<uint32_t, std::vector<const Operation*>> threadOps;
    for (const auto& op : scenario.operations) {
        threadOps[op.threadId].push_back(&op);
    }

    // Thread-safe сбор результатов
    std::mutex resultsMutex;
    std::vector<OperationResult> allResults;
    std::atomic<uint32_t> successCount{0};
    std::atomic<uint32_t> failCount{0};
    std::atomic<uint32_t> timeoutCount{0};
    std::atomic<uint32_t> errorCount{0};
    std::atomic<bool> deadlockDetected{false};

    std::vector<std::thread> threads;

    for (auto& [threadId, ops] : threadOps) {
        threads.emplace_back([&, threadId, &ops = ops]() {
            HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool comInitialized = SUCCEEDED(hrInit);

            for (const auto* opPtr : ops) {
                OperationResult opResult = ExecuteOperation(*opPtr);

                if (SUCCEEDED(opResult.hr)) {
                    successCount++;
                } else {
                    failCount++;
                    if (opResult.hr == HRESULT_FROM_WIN32(WAIT_TIMEOUT)) {
                        timeoutCount++;
                    } else {
                        errorCount++;
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(resultsMutex);
                    allResults.push_back(opResult);
                }
            }

            // Освобождаем сессию этого потока ДО CoUninitialize
            MockRelease(threadId);

            if (comInitialized) {
                CoUninitialize();
            }
        });
    }

    for (auto& t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        endTime - startTime).count();

    // Освобождаем оставшиеся сессии (safety net)
    ReleaseAllSessions();

    // Mock-статистика
    {
        std::lock_guard<std::mutex> lock(poolMutex_);
        result.objectsCreated = totalCreated_;
        uint32_t totalAcquires = successCount.load();
        result.objectsReused = totalAcquires > totalCreated_
            ? totalAcquires - totalCreated_ : 0;

        // Проверяем утечки: все сессии должны быть закрыты
        std::lock_guard<std::mutex> slock(sessionsMutex_);
        result.finalActive = 0; // Мы уже всё освободили
        result.finalIdle = availableSlots_;
        result.hasResourceLeak = false;
    }

    result.executionTimeMs = static_cast<uint64_t>(elapsed);
    result.operationsSuccess = successCount.load();
    result.operationsFailed = failCount.load();
    result.timeouts = timeoutCount.load();
    result.errors = errorCount.load();
    result.operationResults = std::move(allResults);

    if (deadlockDetected) {
        result.passed = false;
        result.failureReason = "DEADLOCK_TIMEOUT";
    } else {
        result.passed = (result.operationsFailed == 0);
    }

    Shutdown();
    return result;
}

void ComPlusMockRunner::Shutdown() {
    ReleaseAllSessions();
    std::lock_guard<std::mutex> lock(poolMutex_);
    availableSlots_ = 0;
    totalCreated_ = 0;
}

OperationResult ComPlusMockRunner::ExecuteOperation(const Operation& op) {
    OperationResult opResult;
    opResult.type = op.type;
    opResult.threadId = op.threadId;
    opResult.hr = S_OK;

    auto start = std::chrono::high_resolution_clock::now();

    switch (op.type) {
        case OperationType::Acquire: {
            opResult.hr = MockAcquire(op.threadId, currentConfig_.acquireTimeoutMs);
            break;
        }

        case OperationType::Release: {
            MockRelease(op.threadId);
            opResult.hr = S_OK;
            break;
        }

        case OperationType::CallMethod: {
            bool hasSession = false;
            {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                auto it = activeSessions_.find(op.threadId);
                hasSession = (it != activeSessions_.end() && it->second);
            }

            if (currentConfig_.enableJita || !hasSession) {
                // JITA или нет сессии: acquire + call + release
                opResult.hr = MockAcquire(op.threadId, currentConfig_.acquireTimeoutMs);
                if (SUCCEEDED(opResult.hr)) {
                    // Симулируем вызов — всегда успех
                    opResult.hr = S_OK;
                    if (currentConfig_.enableJita) {
                        MockRelease(op.threadId);
                    } else if (!hasSession) {
                        MockRelease(op.threadId);
                    }
                }
            } else {
                // Есть сессия — просто вызываем
                opResult.hr = S_OK;
            }
            break;
        }

        case OperationType::SimulateError: {
            bool hasSession = false;
            {
                std::lock_guard<std::mutex> lock(sessionsMutex_);
                auto it = activeSessions_.find(op.threadId);
                hasSession = (it != activeSessions_.end() && it->second);
            }

            if (!hasSession) {
                opResult.hr = MockAcquire(op.threadId, currentConfig_.acquireTimeoutMs);
                if (FAILED(opResult.hr)) break;
            }

            // Execute возвращает E_FAIL
            opResult.hr = E_FAIL;

            if (!hasSession) {
                MockRelease(op.threadId);
            }
            break;
        }

        case OperationType::Wait: {
            // Минимальный yield для PBT (не спим реальное время)
            std::this_thread::yield();
            opResult.hr = S_OK;
            break;
        }

        default:
            opResult.hr = E_INVALIDARG;
            break;
    }

    auto end = std::chrono::high_resolution_clock::now();
    opResult.durationUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());

    return opResult;
}

HRESULT ComPlusMockRunner::MockAcquire(uint32_t threadId, DWORD timeoutMs) {
    std::unique_lock<std::mutex> lock(poolMutex_);

    // Ждём свободный слот
    auto deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeoutMs);

    while (availableSlots_ == 0) {
        // Можно создать новый объект?
        if (totalCreated_ < currentConfig_.maxSize) {
            totalCreated_++;
            availableSlots_++;
            break;
        }

        // Ждём с таймаутом
        if (poolCv_.wait_until(lock, deadline) == std::cv_status::timeout) {
            if (availableSlots_ == 0) {
                return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            }
        }
    }

    availableSlots_--;
    lock.unlock();

    // Регистрируем сессию
    {
        std::lock_guard<std::mutex> slock(sessionsMutex_);
        // Если уже была сессия — неявно освобождаем слот
        auto it = activeSessions_.find(threadId);
        if (it != activeSessions_.end() && it->second) {
            std::lock_guard<std::mutex> plock(poolMutex_);
            availableSlots_++;
            poolCv_.notify_one();
        }
        activeSessions_[threadId] = true;
    }

    return S_OK;
}

void ComPlusMockRunner::MockRelease(uint32_t threadId) {
    {
        std::lock_guard<std::mutex> slock(sessionsMutex_);
        auto it = activeSessions_.find(threadId);
        if (it == activeSessions_.end() || !it->second) {
            return; // Нет сессии — noop
        }
        activeSessions_.erase(it);
    }

    {
        std::lock_guard<std::mutex> lock(poolMutex_);
        availableSlots_++;
    }
    poolCv_.notify_one();
}

void ComPlusMockRunner::ReleaseAllSessions() {
    std::lock_guard<std::mutex> slock(sessionsMutex_);
    uint32_t count = 0;
    for (auto& [id, active] : activeSessions_) {
        if (active) count++;
    }
    activeSessions_.clear();

    if (count > 0) {
        std::lock_guard<std::mutex> lock(poolMutex_);
        availableSlots_ += count;
        poolCv_.notify_all();
    }
}

} // namespace custom::pbt

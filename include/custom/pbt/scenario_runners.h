#pragma once

#include <custom/pbt/differential_runner.h>
#include "core/object_pool.h"
#include <memory>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <condition_variable>
#include <atomic>

namespace custom::pbt {

/// Реализация сценарного раннера для Custom пул
class CustomPoolRunner : public IScenarioRunner {
public:
    CustomPoolRunner();
    ~CustomPoolRunner() override;

    bool Initialize(const PoolConfig& config) override;
    ScenarioResult RunScenario(const Scenario& scenario) override;
    void Shutdown() override;

private:
    std::unique_ptr<ObjectPool> pool_;
    PoolConfig currentConfig_;

    // Stateful: активные сессии по threadId
    std::mutex sessionsMutex_;
    std::unordered_map<uint32_t, IPoolSession*> activeSessions_;

    OperationResult ExecuteOperation(const Operation& op);
    void ReleaseAllSessions();
};

/// Mock-реализация COM+ с реалистичным пулом
class ComPlusMockRunner : public IScenarioRunner {
public:
    ComPlusMockRunner();
    ~ComPlusMockRunner() override;

    bool Initialize(const PoolConfig& config) override;
    ScenarioResult RunScenario(const Scenario& scenario) override;
    void Shutdown() override;

private:
    PoolConfig currentConfig_;

    // Mock-пул: счётчик доступных слотов
    std::mutex poolMutex_;
    std::condition_variable poolCv_;
    uint32_t availableSlots_;
    uint32_t totalCreated_;

    // Stateful: активные сессии по threadId
    std::mutex sessionsMutex_;
    std::unordered_map<uint32_t, bool> activeSessions_; // threadId → has session

    OperationResult ExecuteOperation(const Operation& op);
    HRESULT MockAcquire(uint32_t threadId, DWORD timeoutMs);
    void MockRelease(uint32_t threadId);
    void ReleaseAllSessions();
};

} // namespace custom::pbt

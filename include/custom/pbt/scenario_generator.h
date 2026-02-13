#pragma once

#include <custom/pool_config.h>
#include <vector>
#include <string>
#include <functional>
#include <random>

namespace custom::pbt {

/// Тип операции в сценарии
enum class OperationType {
    Acquire,
    Release,
    CallMethod,
    SimulateError,
    Wait
};

/// Описание одной операции сценария
struct Operation {
    OperationType type;
    uint64_t delayMs;          // Задержка перед операцией
    uint32_t threadId;         // Номер потока
    std::string methodName;    // Имя метода (для CallMethod)
    std::vector<uint8_t> args; // Аргументы метода (сериализованные)
    bool expectSuccess;        // Ожидается ли успех
};

/// Результат выполнения одной операции
struct OperationResult {
    OperationType type;
    HRESULT hr;
    uint64_t durationUs;  // Микросекунды
    uint32_t threadId;
};

/// Полный сценарий тестирования
struct Scenario {
    std::string id;
    std::string description;
    std::vector<Operation> operations;
    PoolConfig config;         // Конфигурация пула для сценария
    uint32_t threadCount;      // Количество параллельных потоков
    uint32_t durationMs;       // Максимальная длительность (мс)
    bool shouldCrash;          // Ожидается ли сбой
};

/// Статистика выполнения сценария
struct ScenarioResult {
    std::string scenarioId;
    bool passed;
    uint64_t executionTimeMs;
    uint32_t operationsTotal;
    uint32_t operationsSuccess;
    uint32_t operationsFailed;
    std::string failureReason;

    // Per-operation результаты
    std::vector<OperationResult> operationResults;

    // Статистика пула
    uint32_t objectsCreated;
    uint32_t objectsReused;
    uint32_t timeouts;
    uint32_t errors;

    // Проверка утечек ресурсов
    uint32_t finalActive;     // Активные объекты после завершения
    uint32_t finalIdle;       // Idle объекты после завершения
    bool hasResourceLeak;     // Есть ли утечки
};

/// Генератор случайных сценариев
class ScenarioGenerator {
public:
    explicit ScenarioGenerator(uint32_t seed = std::random_device{}());

    /// Сгенерировать один случайный сценарий
    Scenario GenerateScenario();

    /// Сгенерировать batch сценариев
    std::vector<Scenario> GenerateBatch(size_t count);

    /// Установить диапазон параметров генерации
    void SetParameterRanges(
        uint32_t minThreads, uint32_t maxThreads,
        uint32_t minOperations, uint32_t maxOperations,
        uint32_t minDurationMs, uint32_t maxDurationMs
    );

private:
    std::mt19937 rng_;
    uint32_t minThreads_ = 1;
    uint32_t maxThreads_ = 8;
    uint32_t minOperations_ = 10;
    uint32_t maxOperations_ = 100;
    uint32_t minDurationMs_ = 100;
    uint32_t maxDurationMs_ = 5000;

    Operation GenerateRandomOperation(uint32_t threadId);
    PoolConfig GenerateRandomConfig();
    uint64_t RandomDelay(uint64_t maxMs);
};

} // namespace custom::pbt

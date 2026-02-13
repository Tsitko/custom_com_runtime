#pragma once

#include <custom/pbt/scenario_generator.h>
#include <custom/i_object_pool.h>
#include <memory>
#include <vector>
#include <map>
#include <mutex>

namespace custom::pbt {

/// Результат выполнения одной операции в обоих системах
struct OperationComparison {
    std::string operationId;
    bool customSuccess;
    bool complusSuccess;
    HRESULT customHr;
    HRESULT complusHr;
    uint64_t customTimeUs;
    uint64_t complusTimeUs;
    bool behaviorMatches;
};

/// Полный отчет сравнения
struct ComparisonReport {
    std::string scenarioId;
    uint64_t totalTimeMs;
    uint32_t operationsTotal;
    uint32_t operationsMatched;
    uint32_t operationsDiffered;

    // Статистика по Custom
    uint32_t customSuccess;
    uint32_t customFailed;
    uint64_t customTotalTimeMs;

    // Статистика по COM+
    uint32_t complusSuccess;
    uint32_t complusFailed;
    uint64_t complusTotalTimeMs;

    // Детали различий
    std::vector<OperationComparison> differences;

    // Сравнение производительности
    double customOpsPerSec;
    double complusOpsPerSec;
    double performanceRatio; // custom / complus

    // Расширенная диагностика
    bool hasResourceLeak;        // custom или mock показали утечку
    bool hasDeadlock;            // один из раннеров завис
    uint32_t hresultMismatches;  // кол-во операций с разным HRESULT
    std::vector<std::string> criticalDifferences; // описание критических расхождений
};

/// Абстрактный интерфейс для выполнения сценариев
class IScenarioRunner {
public:
    virtual ~IScenarioRunner() = default;

    /// Инициализация системы
    virtual bool Initialize(const PoolConfig& config) = 0;

    /// Выполнение сценария
    virtual ScenarioResult RunScenario(const Scenario& scenario) = 0;

    /// Очистка ресурсов
    virtual void Shutdown() = 0;
};

/// Дифференциальный тест-раннер
class DifferentialRunner {
public:
    DifferentialRunner(
        std::unique_ptr<IScenarioRunner> customRunner,
        std::unique_ptr<IScenarioRunner> complusRunner
    );

    /// Выполнить сценарий на обеих системах и сравнить
    ComparisonReport RunComparison(const Scenario& scenario);

    /// Выполнить batch сценариев
    std::vector<ComparisonReport> RunBatchComparison(const std::vector<Scenario>& scenarios);

    /// Генерировать отчет в формате Markdown
    std::string GenerateMarkdownReport(const std::vector<ComparisonReport>& reports);

    /// Генерировать отчет в формате JSON
    std::string GenerateJsonReport(const std::vector<ComparisonReport>& reports);

private:
    std::unique_ptr<IScenarioRunner> customRunner_;
    std::unique_ptr<IScenarioRunner> complusRunner_;
    std::mutex mtx_;

    ComparisonReport CompareResults(
        const ScenarioResult& custom, const ScenarioResult& complus,
        const Scenario& scenario);
};

} // namespace custom::pbt

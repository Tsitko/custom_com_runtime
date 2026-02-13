#include <gtest/gtest.h>
#include <custom/pbt/scenario_generator.h>
#include <custom/pbt/differential_runner.h>
#include <custom/pbt/scenario_runners.h>
#include <fstream>
#include <iostream>
#include <iomanip>

using namespace custom::pbt;

class PropertyBasedTest : public ::testing::Test {
protected:
    void SetUp() override {
        generator_ = std::make_unique<ScenarioGenerator>(42); // Фиксированный seed

        // Настраиваем параметры генерации для реалистичных сценариев
        generator_->SetParameterRanges(
            1,   // minThreads
            8,   // maxThreads
            20,  // minOperations
            200, // maxOperations
            100, // minDurationMs
            5000 // maxDurationMs
        );
    }

    std::unique_ptr<ScenarioGenerator> generator_;
};

// Тест 1: Генерация сценариев
TEST_F(PropertyBasedTest, CanGenerateScenarios) {
    const size_t batchCount = 100;
    auto scenarios = generator_->GenerateBatch(batchCount);

    ASSERT_EQ(scenarios.size(), batchCount);

    for (const auto& scenario : scenarios) {
        EXPECT_FALSE(scenario.id.empty());
        EXPECT_FALSE(scenario.description.empty());
        EXPECT_GE(scenario.threadCount, 1u);
        EXPECT_LE(scenario.threadCount, 8u);
        EXPECT_GE(scenario.operations.size(), 20u);
        EXPECT_LE(scenario.operations.size(), 200u);
    }
}

// Тест 2: Сравнение Custom и COM+ Mock на малом batch
TEST_F(PropertyBasedTest, CustomVsComPlus_SmallBatch) {
    const size_t batchCount = 50;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    ASSERT_EQ(reports.size(), batchCount);

    uint32_t totalPassed = 0;
    for (const auto& report : reports) {
        if (report.operationsDiffered == 0 && !report.hasResourceLeak && !report.hasDeadlock) {
            totalPassed++;
        }

        EXPECT_FALSE(report.hasDeadlock) << "Deadlock в сценарии " << report.scenarioId;
    }

    std::cout << "Small batch results: " << totalPassed << "/" << batchCount << " passed\n";
}

// Тест 3: Производительность Custom Pool
TEST_F(PropertyBasedTest, CustomPool_Performance) {
    const size_t batchCount = 100;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    double avgPerfRatio = 0.0;
    for (const auto& report : reports) {
        avgPerfRatio += report.performanceRatio;
    }
    avgPerfRatio /= batchCount;

    std::cout << "\n=== Performance Comparison ===\n";
    std::cout << "Avg Ratio (Custom/COM+): " << std::fixed << std::setprecision(2)
              << avgPerfRatio << "x\n";

    // Custom Pool vs Mock: реальный пул имеет overhead (mutex, CV, объекты)
    // Ratio >= 0.1 означает Custom не более чем в 10x медленнее mock'а
    EXPECT_GE(avgPerfRatio, 0.1);
}

// Тест 4: Проверка обнаружения утечек ресурсов
TEST_F(PropertyBasedTest, ResourceLeakDetection) {
    // Генерируем сценарии где Acquire без Release (потенциальная утечка)
    const size_t batchCount = 20;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    // Все сценарии должны выполниться без крашей
    for (const auto& report : reports) {
        EXPECT_GT(report.operationsTotal, 0u);
        // Утечки не должны быть — все сессии автоматически закрываются
        EXPECT_FALSE(report.hasResourceLeak)
            << "Утечка в сценарии " << report.scenarioId;
    }
}

// Тест 5: Проверка обнаружения deadlock (таймаут сценария)
TEST_F(PropertyBasedTest, DeadlockDetection) {
    // Генерируем небольшие быстрые сценарии
    generator_->SetParameterRanges(1, 4, 10, 30, 100, 500);
    const size_t batchCount = 10;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    // Ни один сценарий не должен зависнуть
    for (const auto& report : reports) {
        EXPECT_FALSE(report.hasDeadlock)
            << "Deadlock в сценарии " << report.scenarioId;
    }
}

// Тест 6: Проверка совпадения HRESULT кодов
TEST_F(PropertyBasedTest, HresultParity) {
    const size_t batchCount = 50;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    uint32_t totalMismatches = 0;
    uint32_t totalOps = 0;

    for (const auto& report : reports) {
        totalMismatches += report.hresultMismatches;
        totalOps += report.operationsTotal;
    }

    double mismatchRate = totalOps > 0
        ? (static_cast<double>(totalMismatches) / totalOps) : 0.0;

    std::cout << "\n=== HRESULT Parity ===\n";
    std::cout << "Total operations: " << totalOps << "\n";
    std::cout << "Mismatches: " << totalMismatches << "\n";
    std::cout << "Mismatch rate: " << std::fixed << std::setprecision(2)
              << (mismatchRate * 100.0) << "%\n";

    // Не более 5% расхождений в HRESULT
    EXPECT_LE(mismatchRate, 0.05)
        << "Слишком много расхождений HRESULT: " << totalMismatches << "/" << totalOps;
}

// Тест 7: Проверка многопоточного выполнения
TEST_F(PropertyBasedTest, ConcurrentExecution) {
    // Генерируем сценарии с максимальной параллельностью
    generator_->SetParameterRanges(4, 8, 20, 100, 100, 2000);
    const size_t batchCount = 30;
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));
    auto reports = diffRunner.RunBatchComparison(scenarios);

    uint32_t passed = 0;
    for (const auto& report : reports) {
        EXPECT_FALSE(report.hasDeadlock)
            << "Deadlock при конкурентном выполнении: " << report.scenarioId;
        EXPECT_FALSE(report.hasResourceLeak)
            << "Утечка при конкурентном выполнении: " << report.scenarioId;

        if (report.operationsDiffered == 0 && !report.hasResourceLeak && !report.hasDeadlock) {
            passed++;
        }
    }

    std::cout << "\n=== Concurrent Execution ===\n";
    std::cout << "Passed: " << passed << "/" << batchCount << "\n";
}

// Тест 8: Генерация и сохранение полного отчета (1K сценариев)
TEST_F(PropertyBasedTest, GenerateFullReport) {
    const size_t batchCount = 1000;

    std::cout << "\nGenerating " << batchCount << " random scenarios...\n";
    auto scenarios = generator_->GenerateBatch(batchCount);

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));

    std::cout << "Running differential tests...\n";
    auto reports = diffRunner.RunBatchComparison(scenarios);

    // Генерируем отчеты
    std::string mdReport = diffRunner.GenerateMarkdownReport(reports);
    std::string jsonReport = diffRunner.GenerateJsonReport(reports);

    // Сохраняем отчеты в файлы
    std::ofstream mdFile("phase3_pbt_report.md");
    mdFile << mdReport;
    mdFile.close();

    std::ofstream jsonFile("phase3_pbt_report.json");
    jsonFile << jsonReport;
    jsonFile.close();

    std::cout << "Reports saved: phase3_pbt_report.md, phase3_pbt_report.json\n";

    // Подсчёт с учётом новых критериев
    uint32_t passed = 0;
    for (const auto& r : reports) {
        if (r.operationsDiffered == 0 && !r.hasResourceLeak && !r.hasDeadlock) {
            passed++;
        }
    }

    std::cout << "\n=== Full Report Results ===\n";
    std::cout << "Total scenarios: " << reports.size() << "\n";
    std::cout << "Passed: " << passed << "\n";
    std::cout << "Failed: " << (reports.size() - passed) << "\n";
    std::cout << "Success rate: "
              << std::fixed << std::setprecision(2)
              << (static_cast<double>(passed) / reports.size() * 100.0) << "%\n";

    double successRate = static_cast<double>(passed) / reports.size();
    EXPECT_GE(successRate, 0.95);
}

// Основная точка входа для полного запуска Phase 3 (10K сценариев)
TEST(PropertyBasedTestMain, RunPhase3) {
    std::cout << "\n========================================\n";
    std::cout << "   Phase 3: Differential Testing\n";
    std::cout << "========================================\n\n";

    std::cout << "Configuring Phase 3 parameters:\n";
    std::cout << "- Total scenarios: 10000\n";
    std::cout << "- Threads per scenario: 1-8\n";
    std::cout << "- Operations per scenario: 20-200\n";
    std::cout << "- Duration: 100-5000 ms\n\n";

    ScenarioGenerator generator(12345);
    generator.SetParameterRanges(1, 8, 20, 200, 100, 5000);

    const size_t totalScenarios = 10000;

    auto customRunner = std::make_unique<CustomPoolRunner>();
    auto complusRunner = std::make_unique<ComPlusMockRunner>();

    DifferentialRunner diffRunner(std::move(customRunner), std::move(complusRunner));

    std::vector<ComparisonReport> allReports;
    allReports.reserve(totalScenarios);

    const size_t batchSize = 1000;
    for (size_t batch = 0; batch < totalScenarios; batch += batchSize) {
        size_t currentBatch = std::min(batchSize, totalScenarios - batch);

        std::cout << "\nProcessing batch " << (batch / batchSize + 1)
                  << "/" << (totalScenarios / batchSize)
                  << " (" << currentBatch << " scenarios)...\n";

        auto scenarios = generator.GenerateBatch(currentBatch);
        auto reports = diffRunner.RunBatchComparison(scenarios);

        allReports.insert(allReports.end(), reports.begin(), reports.end());
    }

    // Генерируем финальные отчеты
    std::string mdReport = diffRunner.GenerateMarkdownReport(allReports);
    std::string jsonReport = diffRunner.GenerateJsonReport(allReports);

    std::ofstream mdFile("phase3_pbt_report_final.md");
    mdFile << mdReport;
    mdFile.close();

    std::ofstream jsonFile("phase3_pbt_report_final.json");
    jsonFile << jsonReport;
    jsonFile.close();

    // Финальная статистика
    uint32_t passed = 0;
    uint32_t leaked = 0;
    uint32_t deadlocked = 0;
    uint32_t hrMismatches = 0;
    double avgCustomOpsPerSec = 0.0;
    double avgComplusOpsPerSec = 0.0;

    for (const auto& r : allReports) {
        if (r.operationsDiffered == 0 && !r.hasResourceLeak && !r.hasDeadlock) {
            passed++;
        }
        if (r.hasResourceLeak) leaked++;
        if (r.hasDeadlock) deadlocked++;
        hrMismatches += r.hresultMismatches;
        avgCustomOpsPerSec += r.customOpsPerSec;
        avgComplusOpsPerSec += r.complusOpsPerSec;
    }

    avgCustomOpsPerSec /= allReports.size();
    avgComplusOpsPerSec /= allReports.size();

    std::cout << "\n========================================\n";
    std::cout << "   Phase 3: Final Results\n";
    std::cout << "========================================\n\n";
    std::cout << "Total scenarios:    " << allReports.size() << "\n";
    std::cout << "Passed:             " << passed << "\n";
    std::cout << "Failed:             " << (allReports.size() - passed) << "\n";
    std::cout << "Success rate:       "
              << std::fixed << std::setprecision(2)
              << (static_cast<double>(passed) / allReports.size() * 100.0) << "%\n\n";
    std::cout << "Critical Issues:\n";
    std::cout << "  Resource Leaks:   " << leaked << "\n";
    std::cout << "  Deadlocks:        " << deadlocked << "\n";
    std::cout << "  HRESULT Mismatch: " << hrMismatches << "\n\n";
    std::cout << "Performance:\n";
    std::cout << "  Custom Pool:      " << std::setprecision(0)
              << avgCustomOpsPerSec << " ops/sec\n";
    std::cout << "  COM+ (Mock):      " << avgComplusOpsPerSec << " ops/sec\n";
    std::cout << "  Ratio (C/COM+):   " << std::setprecision(2)
              << (avgComplusOpsPerSec > 0 ? avgCustomOpsPerSec / avgComplusOpsPerSec : 0.0)
              << "x\n\n";
    std::cout << "Reports saved:\n";
    std::cout << "  - phase3_pbt_report_final.md\n";
    std::cout << "  - phase3_pbt_report_final.json\n";

    // Критерии успеха Phase 3
    double successRate = static_cast<double>(passed) / allReports.size();
    ASSERT_GE(successRate, 0.95) << "Phase 3 failed: success rate below 95%";

    ASSERT_GE(avgCustomOpsPerSec, avgComplusOpsPerSec * 0.1)
        << "Phase 3 failed: Custom pool performance below 10% of COM+ mock";

    ASSERT_EQ(deadlocked, 0u) << "Phase 3 failed: deadlocks detected";
    ASSERT_EQ(leaked, 0u) << "Phase 3 failed: resource leaks detected";

    std::cout << "\nPhase 3 COMPLETED SUCCESSFULLY\n";
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

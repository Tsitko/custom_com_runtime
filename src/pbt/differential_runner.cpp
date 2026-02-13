#include <custom/pbt/differential_runner.h>
#include "core/object_pool.h"
#include <thread>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <unordered_map>

namespace custom::pbt {

DifferentialRunner::DifferentialRunner(
    std::unique_ptr<IScenarioRunner> customRunner,
    std::unique_ptr<IScenarioRunner> complusRunner)
    : customRunner_(std::move(customRunner))
    , complusRunner_(std::move(complusRunner)) {
}

ComparisonReport DifferentialRunner::RunComparison(const Scenario& scenario) {
    auto startTime = std::chrono::high_resolution_clock::now();

    // Запускаем Custom пул
    ScenarioResult customResult = customRunner_->RunScenario(scenario);

    // Запускаем COM+ mock
    ScenarioResult complusResult = complusRunner_->RunScenario(scenario);

    auto endTime = std::chrono::high_resolution_clock::now();
    uint64_t totalTimeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        endTime - startTime
    ).count();

    // Сравниваем результаты
    ComparisonReport report = CompareResults(customResult, complusResult, scenario);
    report.totalTimeMs = totalTimeMs;

    return report;
}

std::vector<ComparisonReport> DifferentialRunner::RunBatchComparison(
    const std::vector<Scenario>& scenarios) {

    std::vector<ComparisonReport> reports;
    reports.reserve(scenarios.size());

    for (const auto& scenario : scenarios) {
        reports.push_back(RunComparison(scenario));
    }

    return reports;
}

ComparisonReport DifferentialRunner::CompareResults(
    const ScenarioResult& custom, const ScenarioResult& complus,
    const Scenario& scenario) {

    ComparisonReport report;
    report.scenarioId = scenario.id;
    report.operationsTotal = static_cast<uint32_t>(scenario.operations.size());

    // Статистика Custom (min 1ms для корректного расчёта ops/sec)
    report.customSuccess = custom.operationsSuccess;
    report.customFailed = custom.operationsFailed;
    report.customTotalTimeMs = custom.executionTimeMs;
    uint64_t customMs = std::max(custom.executionTimeMs, static_cast<uint64_t>(1));
    report.customOpsPerSec = static_cast<double>(custom.operationsTotal) * 1000.0 / customMs;

    // Статистика COM+
    report.complusSuccess = complus.operationsSuccess;
    report.complusFailed = complus.operationsFailed;
    report.complusTotalTimeMs = complus.executionTimeMs;
    uint64_t complusMs = std::max(complus.executionTimeMs, static_cast<uint64_t>(1));
    report.complusOpsPerSec = static_cast<double>(complus.operationsTotal) * 1000.0 / complusMs;

    report.performanceRatio = (report.complusOpsPerSec > 0)
        ? (report.customOpsPerSec / report.complusOpsPerSec)
        : 1.0;

    // Расширенная диагностика
    report.hasResourceLeak = custom.hasResourceLeak || complus.hasResourceLeak;
    report.hasDeadlock = (custom.failureReason == "DEADLOCK_TIMEOUT" ||
                          complus.failureReason == "DEADLOCK_TIMEOUT");
    report.hresultMismatches = 0;

    // Per-operation HRESULT сравнение по threadId группам
    // В concurrent среде порядок в allResults недетерминирован —
    // группируем по threadId для корректного сравнения
    using OpVec = std::vector<OperationResult>;
    std::unordered_map<uint32_t, OpVec> customByThread;
    std::unordered_map<uint32_t, OpVec> mockByThread;

    for (const auto& r : custom.operationResults) {
        customByThread[r.threadId].push_back(r);
    }
    for (const auto& r : complus.operationResults) {
        mockByThread[r.threadId].push_back(r);
    }

    uint32_t matched = 0;
    uint32_t differed = 0;

    for (auto& [tid, cOps] : customByThread) {
        auto it = mockByThread.find(tid);
        if (it == mockByThread.end()) {
            differed += static_cast<uint32_t>(cOps.size());
            continue;
        }
        auto& mOps = it->second;

        size_t minCount = std::min(cOps.size(), mOps.size());
        for (size_t i = 0; i < minCount; ++i) {
            bool hrMatch = (SUCCEEDED(cOps[i].hr) == SUCCEEDED(mOps[i].hr));
            if (hrMatch) {
                matched++;
            } else {
                differed++;
                report.hresultMismatches++;

                OperationComparison comp;
                comp.operationId = "t" + std::to_string(tid) + "_op" + std::to_string(i);
                comp.customSuccess = SUCCEEDED(cOps[i].hr);
                comp.complusSuccess = SUCCEEDED(mOps[i].hr);
                comp.customHr = cOps[i].hr;
                comp.complusHr = mOps[i].hr;
                comp.customTimeUs = cOps[i].durationUs;
                comp.complusTimeUs = mOps[i].durationUs;
                comp.behaviorMatches = false;
                report.differences.push_back(comp);
            }
        }

        // Оставшиеся операции в одной из сторон
        if (cOps.size() != mOps.size()) {
            differed += static_cast<uint32_t>(
                std::abs(static_cast<int>(cOps.size()) - static_cast<int>(mOps.size())));
        }
    }

    // ThreadIds которые есть только в mock
    for (auto& [tid, mOps] : mockByThread) {
        if (customByThread.find(tid) == customByThread.end()) {
            differed += static_cast<uint32_t>(mOps.size());
        }
    }

    report.operationsMatched = matched;
    report.operationsDiffered = differed;

    // Критические расхождения
    if (report.hasResourceLeak) {
        std::string msg = "RESOURCE_LEAK: ";
        if (custom.hasResourceLeak) {
            msg += "custom(active=" + std::to_string(custom.finalActive) + ") ";
        }
        if (complus.hasResourceLeak) {
            msg += "mock(active=" + std::to_string(complus.finalActive) + ")";
        }
        report.criticalDifferences.push_back(msg);
    }

    if (report.hasDeadlock) {
        report.criticalDifferences.push_back(
            "DEADLOCK: custom=" + custom.failureReason +
            " mock=" + complus.failureReason);
    }

    if (report.hresultMismatches > 0) {
        report.criticalDifferences.push_back(
            "HRESULT_MISMATCH: " + std::to_string(report.hresultMismatches) +
            " operations returned different success/failure");
    }

    return report;
}

std::string DifferentialRunner::GenerateMarkdownReport(
    const std::vector<ComparisonReport>& reports) {

    std::ostringstream oss;

    oss << "# Phase 3: Differential Testing Report\n\n";

    // === Summary ===
    oss << "## Summary\n\n";
    oss << "- **Total Scenarios**: " << reports.size() << "\n";

    uint32_t passed = 0;
    uint32_t leaked = 0;
    uint32_t deadlocked = 0;
    uint32_t hrMismatches = 0;

    for (const auto& r : reports) {
        if (r.operationsDiffered == 0 && !r.hasResourceLeak && !r.hasDeadlock) {
            passed++;
        }
        if (r.hasResourceLeak) leaked++;
        if (r.hasDeadlock) deadlocked++;
        hrMismatches += r.hresultMismatches;
    }

    double successRate = reports.empty() ? 0.0
        : (static_cast<double>(passed) / reports.size() * 100.0);

    oss << "- **Passed**: " << passed << "\n";
    oss << "- **Failed**: " << (reports.size() - passed) << "\n";
    oss << "- **Success Rate**: "
        << std::fixed << std::setprecision(2) << successRate << "%\n\n";

    // === Critical Issues ===
    oss << "## Critical Issues\n\n";
    oss << "| Category | Count |\n";
    oss << "|----------|-------|\n";
    oss << "| Resource Leaks | " << leaked << " |\n";
    oss << "| Deadlocks | " << deadlocked << " |\n";
    oss << "| HRESULT Mismatches | " << hrMismatches << " |\n\n";

    // === Performance ===
    double avgCustomOps = 0.0, avgComplusOps = 0.0;
    for (const auto& r : reports) {
        avgCustomOps += r.customOpsPerSec;
        avgComplusOps += r.complusOpsPerSec;
    }
    if (!reports.empty()) {
        avgCustomOps /= reports.size();
        avgComplusOps /= reports.size();
    }
    // Ratio вычисляем из усреднённых значений, а не как среднее per-scenario ratios
    double avgPerfRatio = (avgComplusOps > 0.0)
        ? (avgCustomOps / avgComplusOps)
        : 1.0;

    oss << "## Performance Comparison\n\n";
    oss << "| Metric | Custom Pool | COM+ Mock | Ratio |\n";
    oss << "|--------|------------|-----------|-------|\n";
    oss << "| Avg Ops/Sec | "
        << std::fixed << std::setprecision(0) << avgCustomOps
        << " | " << avgComplusOps
        << " | " << std::setprecision(2) << avgPerfRatio << "x |\n\n";

    // === Failed Scenarios (первые 20) ===
    oss << "## Failed Scenarios\n\n";

    uint32_t failedShown = 0;
    for (const auto& r : reports) {
        if (r.operationsDiffered == 0 && !r.hasResourceLeak && !r.hasDeadlock) {
            continue;
        }
        if (failedShown >= 20) {
            oss << "_... and more (showing first 20)_\n\n";
            break;
        }

        oss << "### " << r.scenarioId << "\n\n";
        oss << "- **Differences**: " << r.operationsDiffered << " operations\n";
        oss << "- **Custom**: " << r.customSuccess << "/"
            << r.operationsTotal << " successful\n";
        oss << "- **COM+**: " << r.complusSuccess << "/"
            << r.operationsTotal << " successful\n";

        for (const auto& cd : r.criticalDifferences) {
            oss << "- **" << cd << "**\n";
        }
        oss << "\n";
        failedShown++;
    }

    if (failedShown == 0) {
        oss << "_No failed scenarios._\n\n";
    }

    return oss.str();
}

std::string DifferentialRunner::GenerateJsonReport(
    const std::vector<ComparisonReport>& reports) {

    std::ostringstream oss;

    uint32_t passed = 0;
    uint32_t leaked = 0;
    uint32_t deadlocked = 0;

    for (const auto& r : reports) {
        if (r.operationsDiffered == 0 && !r.hasResourceLeak && !r.hasDeadlock) {
            passed++;
        }
        if (r.hasResourceLeak) leaked++;
        if (r.hasDeadlock) deadlocked++;
    }

    oss << "{\n";
    oss << "  \"summary\": {\n";
    oss << "    \"total\": " << reports.size() << ",\n";
    oss << "    \"passed\": " << passed << ",\n";
    oss << "    \"failed\": " << (reports.size() - passed) << ",\n";
    oss << "    \"successRate\": "
        << std::fixed << std::setprecision(2)
        << (reports.empty() ? 0.0 : static_cast<double>(passed) / reports.size() * 100.0) << ",\n";
    oss << "    \"resourceLeaks\": " << leaked << ",\n";
    oss << "    \"deadlocks\": " << deadlocked << "\n";
    oss << "  },\n";

    oss << "  \"reports\": [\n";

    for (size_t i = 0; i < reports.size(); ++i) {
        const auto& r = reports[i];

        oss << "    {\n";
        oss << "      \"scenarioId\": \"" << r.scenarioId << "\",\n";
        oss << "      \"operationsTotal\": " << r.operationsTotal << ",\n";
        oss << "      \"operationsMatched\": " << r.operationsMatched << ",\n";
        oss << "      \"operationsDiffered\": " << r.operationsDiffered << ",\n";
        oss << "      \"hresultMismatches\": " << r.hresultMismatches << ",\n";
        oss << "      \"hasResourceLeak\": " << (r.hasResourceLeak ? "true" : "false") << ",\n";
        oss << "      \"hasDeadlock\": " << (r.hasDeadlock ? "true" : "false") << ",\n";
        oss << "      \"customOpsPerSec\": "
            << std::fixed << std::setprecision(2) << r.customOpsPerSec << ",\n";
        oss << "      \"complusOpsPerSec\": " << r.complusOpsPerSec << ",\n";
        oss << "      \"performanceRatio\": " << r.performanceRatio << "\n";
        oss << "    }";

        if (i < reports.size() - 1) {
            oss << ",";
        }
        oss << "\n";
    }

    oss << "  ]\n";
    oss << "}\n";

    return oss.str();
}

} // namespace custom::pbt

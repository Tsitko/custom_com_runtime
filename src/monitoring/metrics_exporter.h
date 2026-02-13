#pragma once

#include <custom/pool_stats.h>
#include "latency_tracker.h"
#include <string>

namespace custom {

/// Генератор метрик в формате Prometheus text exposition
class MetricsExporter {
public:
    /// Сгенерировать все метрики в формате Prometheus
    /// @param stats — статистика пула
    /// @param latencySnapshot — снимок гистограммы acquire latency (может быть nullptr)
    static std::string GeneratePrometheusMetrics(
        const PoolStats& stats,
        const HistogramSnapshot* latencySnapshot = nullptr);

private:
    /// Записать counter-метрику
    static void WriteCounter(std::string& out, const char* name,
                             const char* help, uint64_t value);

    /// Записать gauge-метрику
    static void WriteGauge(std::string& out, const char* name,
                           const char* help, uint32_t value);

    /// Записать histogram-метрику
    static void WriteHistogram(std::string& out, const char* name,
                               const char* help,
                               const HistogramSnapshot& snapshot);
};

} // namespace custom

#include "metrics_exporter.h"
#include <sstream>

namespace custom {

std::string MetricsExporter::GeneratePrometheusMetrics(
    const PoolStats& stats,
    const HistogramSnapshot* latencySnapshot) {

    std::string out;
    out.reserve(2048);

    // Counters
    WriteCounter(out, "com_pool_objects_created_total",
                 "Total COM objects created", stats.totalCreated);
    WriteCounter(out, "com_pool_objects_destroyed_total",
                 "Total COM objects destroyed", stats.totalDestroyed);
    WriteCounter(out, "com_pool_acquires_total",
                 "Total successful Acquire calls", stats.totalAcquired);
    WriteCounter(out, "com_pool_releases_total",
                 "Total Release calls", stats.totalReleased);
    WriteCounter(out, "com_pool_errors_total",
                 "Total errors", stats.totalErrors);
    WriteCounter(out, "com_pool_timeouts_total",
                 "Total Acquire timeouts", stats.totalTimeouts);
    WriteCounter(out, "com_pool_recycled_total",
                 "Total objects recycled", stats.totalRecycled);
    WriteCounter(out, "com_pool_jita_activations_total",
                 "Total JITA activations", stats.totalJitaActivations);
    WriteCounter(out, "com_pool_compensations_total",
                 "Total compensation handler calls", stats.totalCompensations);
    WriteCounter(out, "com_pool_orphans_detected_total",
                 "Total orphan objects detected", stats.totalOrphansDetected);
    WriteCounter(out, "com_pool_hung_detected_total",
                 "Total hung calls detected", stats.totalHungDetected);

    // Gauges
    WriteGauge(out, "com_pool_active_objects",
               "Currently active objects", stats.currentActive);
    WriteGauge(out, "com_pool_idle_objects",
               "Currently idle objects", stats.currentIdle);
    WriteGauge(out, "com_pool_peak_active_objects",
               "Peak concurrent active objects", stats.peakActive);

    // Histogram
    if (latencySnapshot) {
        WriteHistogram(out, "com_pool_acquire_duration_microseconds",
                       "Acquire latency in microseconds",
                       *latencySnapshot);
    }

    return out;
}

void MetricsExporter::WriteCounter(std::string& out, const char* name,
                                   const char* help, uint64_t value) {
    out += "# HELP ";
    out += name;
    out += " ";
    out += help;
    out += "\n# TYPE ";
    out += name;
    out += " counter\n";
    out += name;
    out += " ";
    out += std::to_string(value);
    out += "\n";
}

void MetricsExporter::WriteGauge(std::string& out, const char* name,
                                 const char* help, uint32_t value) {
    out += "# HELP ";
    out += name;
    out += " ";
    out += help;
    out += "\n# TYPE ";
    out += name;
    out += " gauge\n";
    out += name;
    out += " ";
    out += std::to_string(value);
    out += "\n";
}

void MetricsExporter::WriteHistogram(std::string& out, const char* name,
                                     const char* help,
                                     const HistogramSnapshot& snapshot) {
    out += "# HELP ";
    out += name;
    out += " ";
    out += help;
    out += "\n# TYPE ";
    out += name;
    out += " histogram\n";

    // Бакеты (кумулятивные)
    for (size_t i = 0; i < HistogramSnapshot::kBucketCount; ++i) {
        out += name;
        out += "_bucket{le=\"";
        out += std::to_string(HistogramSnapshot::kBucketBounds[i]);
        out += "\"} ";
        out += std::to_string(snapshot.cumulativeCounts[i]);
        out += "\n";
    }

    // +Inf бакет
    out += name;
    out += "_bucket{le=\"+Inf\"} ";
    out += std::to_string(snapshot.totalCount);
    out += "\n";

    // Sum
    out += name;
    out += "_sum ";
    out += std::to_string(snapshot.totalSumNs);
    out += "\n";

    // Count
    out += name;
    out += "_count ";
    out += std::to_string(snapshot.totalCount);
    out += "\n";
}

} // namespace custom

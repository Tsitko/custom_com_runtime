#pragma once

#include <atomic>
#include <cstdint>
#include <vector>
#include <array>
#include <chrono>

namespace custom {

/// Снимок гистограммы latency
struct HistogramSnapshot {
    /// Бакеты: {50, 100, 250, 500, 1000, 2500, 5000, 10000} микросекунд
    static constexpr size_t kBucketCount = 8;
    static constexpr uint64_t kBucketBounds[kBucketCount] = {
        50, 100, 250, 500, 1000, 2500, 5000, 10000
    };

    /// Кумулятивные счётчики (bucket[i] = количество значений <= kBucketBounds[i])
    uint64_t cumulativeCounts[kBucketCount] = {};

    /// +Inf бакет (общее количество наблюдений)
    uint64_t totalCount = 0;

    /// Сумма всех наблюдений (наносекунды)
    int64_t totalSumNs = 0;
};

/// Lock-free трекер latency с атомарными бакетами
class LatencyTracker {
public:
    LatencyTracker();

    /// Записать одно наблюдение (микросекунды)
    void Record(uint64_t microseconds);

    /// Записать из time_point пары (удобный вариант)
    void Record(std::chrono::steady_clock::time_point start,
                std::chrono::steady_clock::time_point end);

    /// Получить кумулятивный снимок
    HistogramSnapshot GetSnapshot() const;

    /// Сбросить все счётчики
    void Reset();

private:
    /// Найти индекс бакета для данного значения
    size_t FindBucket(uint64_t microseconds) const;

    /// Атомарные счётчики бакетов (не кумулятивные, точечные)
    std::array<std::atomic<uint64_t>, HistogramSnapshot::kBucketCount> bucketCounts_;

    /// Счётчик значений выше последнего бакета (+Inf)
    std::atomic<uint64_t> overflowCount_;

    /// Общая сумма в наносекундах (для compute avg)
    std::atomic<int64_t> totalSumNs_;

    /// Общее количество наблюдений
    std::atomic<uint64_t> totalCount_;
};

} // namespace custom

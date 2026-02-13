#include "latency_tracker.h"

namespace custom {

LatencyTracker::LatencyTracker()
    : overflowCount_(0), totalSumNs_(0), totalCount_(0) {
    for (auto& b : bucketCounts_) {
        b.store(0, std::memory_order_relaxed);
    }
}

void LatencyTracker::Record(uint64_t microseconds) {
    size_t idx = FindBucket(microseconds);
    if (idx < HistogramSnapshot::kBucketCount) {
        bucketCounts_[idx].fetch_add(1, std::memory_order_relaxed);
    } else {
        overflowCount_.fetch_add(1, std::memory_order_relaxed);
    }

    totalSumNs_.fetch_add(static_cast<int64_t>(microseconds) * 1000,
                          std::memory_order_relaxed);
    totalCount_.fetch_add(1, std::memory_order_relaxed);
}

void LatencyTracker::Record(std::chrono::steady_clock::time_point start,
                            std::chrono::steady_clock::time_point end) {
    auto durationUs = std::chrono::duration_cast<std::chrono::microseconds>(
        end - start).count();
    if (durationUs < 0) durationUs = 0;
    Record(static_cast<uint64_t>(durationUs));
}

HistogramSnapshot LatencyTracker::GetSnapshot() const {
    HistogramSnapshot snap;
    snap.totalCount = totalCount_.load(std::memory_order_relaxed);
    snap.totalSumNs = totalSumNs_.load(std::memory_order_relaxed);

    // Формируем кумулятивные счётчики
    uint64_t cumulative = 0;
    for (size_t i = 0; i < HistogramSnapshot::kBucketCount; ++i) {
        cumulative += bucketCounts_[i].load(std::memory_order_relaxed);
        snap.cumulativeCounts[i] = cumulative;
    }

    return snap;
}

void LatencyTracker::Reset() {
    for (auto& b : bucketCounts_) {
        b.store(0, std::memory_order_relaxed);
    }
    overflowCount_.store(0, std::memory_order_relaxed);
    totalSumNs_.store(0, std::memory_order_relaxed);
    totalCount_.store(0, std::memory_order_relaxed);
}

size_t LatencyTracker::FindBucket(uint64_t microseconds) const {
    for (size_t i = 0; i < HistogramSnapshot::kBucketCount; ++i) {
        if (microseconds <= HistogramSnapshot::kBucketBounds[i]) {
            return i;
        }
    }
    return HistogramSnapshot::kBucketCount; // overflow
}

} // namespace custom

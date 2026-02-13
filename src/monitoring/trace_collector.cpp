#include "trace_collector.h"
#include <sstream>

namespace custom {

// Статические счётчики TraceContext
std::atomic<uint64_t> TraceContext::nextTraceId_{1};
std::atomic<uint64_t> TraceContext::nextSpanId_{1};

TraceCollector::TraceCollector(size_t capacity)
    : capacity_(capacity) {
}

void TraceCollector::AddRecord(TraceRecord record) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (capacity_ > 0 && records_.size() >= capacity_) {
        records_.pop_front();
    }
    records_.push_back(std::move(record));
}

std::vector<TraceRecord> TraceCollector::GetRecords() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {records_.begin(), records_.end()};
}

std::vector<TraceRecord> TraceCollector::GetRecordsByTraceId(uint64_t traceId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TraceRecord> result;
    for (const auto& rec : records_) {
        if (rec.context.traceId == traceId) {
            result.push_back(rec);
        }
    }
    return result;
}

std::string TraceCollector::ExportJson() const {
    std::lock_guard<std::mutex> lock(mutex_);

    std::ostringstream oss;
    oss << "[\n";

    for (size_t i = 0; i < records_.size(); ++i) {
        const auto& rec = records_[i];
        oss << "  {";
        oss << "\"traceId\":" << rec.context.traceId;
        oss << ",\"spanId\":" << rec.context.spanId;
        oss << ",\"parentSpanId\":" << rec.context.parentSpanId;
        oss << ",\"operation\":\"" << rec.operation << "\"";
        oss << ",\"durationUs\":" << rec.durationUs;
        oss << ",\"result\":" << rec.result;
        oss << ",\"objectId\":" << rec.objectId;
        oss << "}";
        if (i + 1 < records_.size()) oss << ",";
        oss << "\n";
    }

    oss << "]";
    return oss.str();
}

size_t TraceCollector::Size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return records_.size();
}

void TraceCollector::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    records_.clear();
}

} // namespace custom

#pragma once

#include "trace_record.h"
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace custom {

/// Ring buffer коллектор записей трассировки
class TraceCollector {
public:
    /// @param capacity — максимальное число записей (0 = без ограничений)
    explicit TraceCollector(size_t capacity = 10000);

    /// Добавить запись (thread-safe)
    void AddRecord(TraceRecord record);

    /// Получить все записи (копия, thread-safe)
    std::vector<TraceRecord> GetRecords() const;

    /// Получить записи по traceId
    std::vector<TraceRecord> GetRecordsByTraceId(uint64_t traceId) const;

    /// Экспорт в JSON
    std::string ExportJson() const;

    /// Количество записей
    size_t Size() const;

    /// Очистить все записи
    void Clear();

private:
    mutable std::mutex mutex_;
    std::deque<TraceRecord> records_;
    size_t capacity_;
};

} // namespace custom

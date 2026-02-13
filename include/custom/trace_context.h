#pragma once

#include <cstdint>
#include <atomic>

namespace custom {

/// Контекст трассировки: traceId + spanId + parentSpanId
struct TraceContext {
    uint64_t traceId = 0;
    uint64_t spanId = 0;
    uint64_t parentSpanId = 0;

    /// Создать корневой контекст (новый trace)
    static TraceContext CreateRoot() {
        TraceContext ctx;
        ctx.traceId = nextTraceId_.fetch_add(1, std::memory_order_relaxed);
        ctx.spanId = nextSpanId_.fetch_add(1, std::memory_order_relaxed);
        ctx.parentSpanId = 0;
        return ctx;
    }

    /// Создать дочерний контекст (тот же trace, новый span)
    TraceContext CreateChild() const {
        TraceContext ctx;
        ctx.traceId = traceId;
        ctx.spanId = nextSpanId_.fetch_add(1, std::memory_order_relaxed);
        ctx.parentSpanId = spanId;
        return ctx;
    }

    /// Валиден ли контекст
    bool IsValid() const { return traceId != 0; }

    /// Сбросить глобальные счётчики (только для тестов)
    static void ResetCounters() {
        nextTraceId_.store(1, std::memory_order_relaxed);
        nextSpanId_.store(1, std::memory_order_relaxed);
    }

private:
    static std::atomic<uint64_t> nextTraceId_;
    static std::atomic<uint64_t> nextSpanId_;
};

} // namespace custom

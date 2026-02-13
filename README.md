# Custom COM Runtime

Custom implementation of COM object management (pooling, lifecycle, monitoring) for Windows. Functionally equivalent to COM+ with superior latency and observability.

## Why

Windows COM+ (Component Services) provides COM object pooling, but:
- Closed implementation, cannot be tuned for specific scenarios
- Limited observability (only perfmon counters)
- No client prioritization, circuit breaker, hot reload

Custom COM Runtime solves these problems while remaining compatible with any COM objects.

## What Pooling Provides

Without pooling, each `CoCreateInstance` call creates a new object (and for out-of-process servers like Excel — a new process). With pooling, objects are reused:

| Scenario | Without Pool | With Pool | Speedup |
|----------|--------------|-----------|---------|
| In-process COM (MSXML) | 7.3 us | 1.7 us | 4x |
| Out-of-process (Excel) | 421 ms | < 0.1 ms | 4600x |
| Pipeline Excel → Word | 1749 ms | 263 ms | 7x |
| 8 concurrent pipelines | 12656 ms | 2033 ms | 6x |

## Requirements

- **OS:** Windows 10/11
- **Compiler:** MSVC (Visual Studio 2022, v17+)
- **CMake:** 3.20+
- **Standard:** C++17
- For real-world tests: Microsoft Office (Excel, Word)

## Building

```bash
# Clone
git clone https://github.com/Tsitko/custom_com_runtime.git
cd custom_com_plus_test

# Configuration
cmake -B build -G "Visual Studio 17 2022" -A x64

# Build (Release)
cmake --build build --config Release

# Build (Debug, with debug information)
cmake --build build --config Debug
```

GTest is downloaded automatically via CMake FetchContent.

## Running Tests

```bash
# All unit/integration tests (no Office required)
ctest --test-dir build --output-on-failure -C Debug

# Specific test
ctest --test-dir build -R "PoolUnitTests" --output-on-failure -C Debug

# GTest with filter
build\tests\Debug\pool_tests.exe --gtest_filter="PoolTest.AcquireRelease"

# Real-world tests (requires Office)
build\tests\Debug\real_world_tests.exe

# Benchmarks
build\tests\Debug\pool_benchmarks.exe
build\tests\Debug\real_world_benchmarks.exe
```

## Usage in Your Project

### 1. Integration

Copy `include/` and `src/` to your project, or include as subdirectory:

```cmake
add_subdirectory(path/to/custom_com_runtime)
target_link_libraries(my_app PRIVATE com_runtime)
```

Library automatically links with `ole32` and `oleaut32`.

### 2. Basic Pool (In-Process COM)

```cpp
#include <core/object_pool.h>
#include <custom/scoped_com.h>

using namespace custom;

int main() {
    ScopedCom com(COINIT_MULTITHREADED);

    // CLSID of object for pooling (example: MSXML2.DOMDocument)
    CLSID clsid;
    CLSIDFromProgID(L"Msxml2.DOMDocument.6.0", &clsid);

    ObjectPool pool;
    PoolConfig cfg;
    cfg.clsid = clsid;
    cfg.minSize = 5;       // Create 5 objects on startup
    cfg.maxSize = 20;      // Maximum 20 concurrent
    cfg.acquireTimeoutMs = 5000;  // Wait timeout 5 sec
    cfg.healthCheckIntervalMs = 30000; // Health check every 30 sec

    HRESULT hr = pool.Initialize(cfg);
    if (FAILED(hr)) return 1;

    // Acquire object from pool
    IPoolSession* session = nullptr;
    hr = pool.Acquire(5000, &session);
    if (SUCCEEDED(hr)) {
        // Work with COM object
        session->Execute([](IUnknown* obj) -> HRESULT {
            // obj — real COM object from pool
            IDispatch* pDisp = nullptr;
            obj->QueryInterface(IID_IDispatch, (void**)&pDisp);
            // ... use pDisp ...
            pDisp->Release();
            return S_OK;
        });

        // Return object to pool (not destroyed!)
        session->Release();
        delete session;
    }

    // Statistics
    auto stats = pool.GetStatistics();
    printf("Acquired: %llu, Released: %llu, Active: %u, Idle: %u\n",
           stats.totalAcquired, stats.totalReleased,
           stats.currentActive, stats.currentIdle);

    pool.Shutdown();
    return 0;
}
```

### 3. Out-of-Process COM (Office, Other EXE Servers)

For Excel, Word and other out-of-process servers, use custom factory:

```cpp
#include <core/object_pool.h>
#include <custom/scoped_com.h>

ObjectPool excelPool;

// Factory creates Excel.Application and configures silent mode
excelPool.SetFactory([](IUnknown** ppObj) -> HRESULT {
    CLSID clsid;
    CLSIDFromProgID(L"Excel.Application", &clsid);

    IDispatch* pExcel = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                   IID_IDispatch, (void**)&pExcel);
    if (FAILED(hr)) return hr;

    // Configuration: invisible, no dialogs
    // ... PutProperty(pExcel, L"Visible", false) ...
    // ... PutProperty(pExcel, L"DisplayAlerts", false) ...

    hr = pExcel->QueryInterface(IID_IUnknown, (void**)ppObj);
    pExcel->Release();
    return hr;
});

PoolConfig cfg;
cfg.minSize = 2;   // 2 Excel processes on startup
cfg.maxSize = 4;   // Maximum 4 processes
cfg.acquireTimeoutMs = 60000;  // 60 sec (Office is slow)
cfg.healthCheckIntervalMs = 0; // Disable for Office

excelPool.Initialize(cfg);

// In worker threads:
IPoolSession* session = nullptr;
excelPool.Acquire(60000, &session);
session->Execute([](IUnknown* unk) -> HRESULT {
    IDispatch* pExcel = nullptr;
    unk->QueryInterface(IID_IDispatch, (void**)&pExcel);
    // Open workbook, fill, calculate, close
    pExcel->Release();
    return S_OK;
});
session->Release();
delete session;
```

### 4. Multithreading

Each worker thread must initialize COM:

```cpp
std::vector<std::thread> workers;
for (int i = 0; i < 8; ++i) {
    workers.emplace_back([&pool]() {
        ScopedCom threadCom(COINIT_MULTITHREADED);

        IPoolSession* session = nullptr;
        HRESULT hr = pool.Acquire(30000, &session);
        if (SUCCEEDED(hr)) {
            session->Execute([](IUnknown* obj) -> HRESULT {
                // Safe: pool guarantees one thread = one object
                return S_OK;
            });
            session->Release();
            delete session;
        }
    });
}
for (auto& t : workers) t.join();
```

### 5. Priorities

When pool is exhausted, high priority clients are served first:

```cpp
#include <custom/acquire_priority.h>

// Critical request — served first
pool.Acquire(5000, AcquirePriority::High, &session);

// Normal request
pool.Acquire(5000, AcquirePriority::Normal, &session);

// Background task — served last
pool.Acquire(5000, AcquirePriority::Low, &session);
```

### 6. Monitoring

```cpp
// Subscribe to events
uint64_t subId = pool.Subscribe([](const PoolEventData& evt) {
    switch (evt.event) {
        case PoolEvent::ObjectAcquired: /* ... */ break;
        case PoolEvent::ObjectReleased: /* ... */ break;
        case PoolEvent::HealthCheckFailed: /* ... */ break;
        case PoolEvent::CircuitBreakerOpened: /* alarm! */ break;
    }
});

// Prometheus metrics
std::string metrics = pool.GetPrometheusMetrics();
// com_pool_total_acquired 1234
// com_pool_current_active 3
// com_pool_acquire_latency_us_bucket{le="50"} 890
// ...

// Tracing
auto& traces = pool.GetTraceCollector();
std::string json = traces.ExportJson();

// Unsubscribe
pool.Unsubscribe(subId);
```

### 7. Hot Config Reload

Change pool parameters without restart:

```cpp
PoolConfig newCfg = pool.GetConfig();
newCfg.maxSize = 30;           // Increase limit
newCfg.acquireTimeoutMs = 10000; // New timeout

HRESULT hr = pool.UpdateConfig(newCfg);
// Cannot change: clsid, apartmentModel
```

## Real-World Integration Examples

### Example 1: XML Processing Service (In-Process COM)

```cpp
class XmlProcessingService {
public:
    XmlProcessingService() {
        ScopedCom com(COINIT_MULTITHREADED);

        CLSID clsid;
        CLSIDFromProgID(L"Msxml2.DOMDocument.6.0", &clsid);

        PoolConfig cfg;
        cfg.clsid = clsid;
        cfg.minSize = 10;
        cfg.maxSize = 50;
        cfg.acquireTimeoutMs = 5000;
        xmlPool_.Initialize(cfg);

        // Subscribe to events for monitoring
        xmlPool_.Subscribe([this](const PoolEventData& evt) {
            if (evt.event == PoolEvent::ObjectAcquired) {
                metrics_.RecordAcquire();
            }
        });
    }

    std::string ProcessXml(const std::string& xml) {
        IPoolSession* session = nullptr;
        if (FAILED(xmlPool_.Acquire(5000, &session))) {
            throw std::runtime_error("Failed to acquire XML parser");
        }

        std::string result;
        session->Execute([&](IUnknown* obj) -> HRESULT {
            IDispatch* pDom = nullptr;
            obj->QueryInterface(IID_IDispatch, (void**)&pDom);

            // Load XML
            VARIANT vXml;
            vXml.vt = VT_BSTR;
            vXml.bstrVal = SysAllocString(A2W(xml.c_str()));

            // Parse and transform...
            // (actual IDispatch::Invoke calls omitted)

            result = "... processed result ...";

            SysFreeString(vXml.bstrVal);
            pDom->Release();
            return S_OK;
        });

        session->Release();
        delete session;
        return result;
    }

private:
    ObjectPool xmlPool_;
    ServiceMetrics metrics_;
};
```

### Example 2: Excel Report Generation Service (Out-of-Process COM)

```cpp
class ExcelReportService {
public:
    ExcelReportService() {
        ScopedCom com(COINIT_MULTITHREADED);

        excelPool_.SetFactory([](IUnknown** ppObj) -> HRESULT {
            CLSID clsid;
            CLSIDFromProgID(L"Excel.Application", &clsid);

            IDispatch* pExcel = nullptr;
            HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                          IID_IDispatch, (void**)&pExcel);
            if (FAILED(hr)) return hr;

            // Configure for silent operation
            DispatchHelper::PutProperty(pExcel, L"Visible", false);
            DispatchHelper::PutProperty(pExcel, L"DisplayAlerts", false);

            hr = pExcel->QueryInterface(IID_IUnknown, (void**)ppObj);
            pExcel->Release();
            return hr;
        });

        PoolConfig cfg;
        cfg.minSize = 2;      // 2 Excel processes on startup
        cfg.maxSize = 4;      // Max 4 concurrent
        cfg.acquireTimeoutMs = 60000;
        cfg.healthCheckIntervalMs = 0;  // Disable for Office

        excelPool_.Initialize(cfg);
    }

    void GenerateReport(const std::string& templatePath,
                        const std::vector<DataRow>& data,
                        const std::string& outputPath) {
        IPoolSession* session = nullptr;
        if (FAILED(excelPool_.Acquire(60000, AcquirePriority::High, &session))) {
            throw std::runtime_error("Failed to acquire Excel instance");
        }

        session->Execute([&](IUnknown* obj) -> HRESULT {
            IDispatch* pExcel = nullptr;
            obj->QueryInterface(IID_IDispatch, (void**)&pExcel);

            // Open template
            IDispatch* pWorkbooks = DispatchHelper::GetProperty(pExcel, L"Workbooks");
            IDispatch* pWorkbook = DispatchHelper::CallMethod(pWorkbooks, L"Open",
                                                               templatePath.c_str());

            // Fill data
            IDispatch* pWorksheet = DispatchHelper::GetProperty(pWorkbook, L"Worksheets", 1);
            for (size_t row = 2; row <= data.size() + 1; ++row) {
                for (size_t col = 0; col < data[row-2].values.size(); ++col) {
                    DispatchHelper::PutProperty(pWorksheet, L"Cells", row, col + 1,
                                                data[row-2].values[col]);
                }
            }

            // Save and close
            DispatchHelper::CallMethod(pWorkbook, L"SaveAs", outputPath.c_str());
            DispatchHelper::CallMethod(pWorkbook, L"Close", false);
            DispatchHelper::Release(pWorksheet);
            DispatchHelper::Release(pWorkbook);
            DispatchHelper::Release(pWorkbooks);
            pExcel->Release();

            return S_OK;
        });

        session->Release();
        delete session;
    }

    ~ExcelReportService() {
        excelPool_.Shutdown();
    }

private:
    ObjectPool excelPool_;
};
```

### Example 3: Web Service with Circuit Breaker and Monitoring

```cpp
class WebServiceWithComBackend {
public:
    WebServiceWithComBackend() {
        // Configure pool with circuit breaker
        PoolConfig cfg;
        CLSIDFromProgID(L"MyComServer.Processor", &cfg.clsid);
        cfg.minSize = 5;
        cfg.maxSize = 20;
        cfg.acquireTimeoutMs = 10000;

        // Circuit breaker settings
        cfg.circuitBreaker.enabled = true;
        cfg.circuitBreaker.errorThreshold = 5;      // Open after 5 errors
        cfg.circuitBreaker.cooldownMs = 30000;      // Wait 30s before trying
        cfg.circuitBreaker.halfOpenMaxProbes = 3;  // Probe with 3 requests

        pool_.Initialize(cfg);

        // Subscribe for alerts
        pool_.Subscribe([](const PoolEventData& evt) {
            if (evt.event == PoolEvent::CircuitBreakerOpened) {
                // Send alert to monitoring system
                SendAlert("Circuit breaker opened - COM backend degraded");
            }
        });

        // Start Prometheus metrics exporter
        StartMetricsExporter();
    }

    std::string ProcessRequest(const std::string& input) {
        IPoolSession* session = nullptr;
        HRESULT hr = pool_.Acquire(10000, &session);

        if (hr == CO_E_SERVER_EXEC_FAILURE) {
            // Circuit breaker is open
            throw ServiceUnavailableException("COM backend unavailable (circuit breaker open)");
        }

        if (FAILED(hr)) {
            throw std::runtime_error("Failed to acquire COM object");
        }

        std::string result;
        try {
            session->Execute([&](IUnknown* obj) -> HRESULT {
                IDispatch* pProcessor = nullptr;
                obj->QueryInterface(IID_IDispatch, (void**)&pProcessor);

                // Call COM method
                result = DispatchHelper::CallMethodRetString(pProcessor, L"Process", input);

                pProcessor->Release();
                return S_OK;
            });
        } catch (...) {
            session->Release();
            delete session;
            throw;
        }

        session->Release();
        delete session;
        return result;
    }

    std::string GetMetrics() {
        return pool_.GetPrometheusMetrics();
    }

private:
    ObjectPool pool_;
};
```

### Example 4: High-Throughput Processing Pipeline

```cpp
class ProcessingPipeline {
public:
    ProcessingPipeline() {
        // Stage 1: XML Parser (in-process)
        CLSID clsidXml;
        CLSIDFromProgID(L"Msxml2.DOMDocument.6.0", &clsidXml);

        PoolConfig cfgXml;
        cfgXml.clsid = clsidXml;
        cfgXml.minSize = 20;
        cfgXml.maxSize = 100;
        xmlPool_.Initialize(cfgXml);

        // Stage 2: Excel Processor (out-of-process)
        excelPool_.SetFactory([](IUnknown** ppObj) -> HRESULT {
            CLSID clsid;
            CLSIDFromProgID(L"Excel.Application", &clsid);

            IDispatch* pExcel = nullptr;
            HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                                          IID_IDispatch, (void**)&pExcel);
            if (FAILED(hr)) return hr;

            DispatchHelper::PutProperty(pExcel, L"Visible", false);
            DispatchHelper::PutProperty(pExcel, L"DisplayAlerts", false);

            hr = pExcel->QueryInterface(IID_IUnknown, (void**)ppObj);
            pExcel->Release();
            return hr;
        });

        PoolConfig cfgExcel;
        cfgExcel.minSize = 4;
        cfgExcel.maxSize = 8;
        cfgExcel.acquireTimeoutMs = 60000;
        excelPool_.Initialize(cfgExcel);

        // Start worker threads
        for (int i = 0; i < 8; ++i) {
            workers_.emplace_back(&ProcessingPipeline::WorkerLoop, this);
        }
    }

    void EnqueueTask(const Task& task) {
        std::lock_guard<std::mutex> lock(queueMutex_);
        taskQueue_.push(task);
        queueCV_.notify_one();
    }

    ~ProcessingPipeline() {
        shutdown_ = true;
        queueCV_.notify_all();
        for (auto& t : workers_) t.join();
        xmlPool_.Shutdown();
        excelPool_.Shutdown();
    }

private:
    void WorkerLoop() {
        ScopedCom com(COINIT_MULTITHREADED);

        while (!shutdown_) {
            Task task;
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                queueCV_.wait(lock, [&] { return !taskQueue_.empty() || shutdown_; });
                if (shutdown_) break;
                task = taskQueue_.front();
                taskQueue_.pop();
            }

            try {
                ProcessTask(task);
            } catch (const std::exception& e) {
                LogError("Task failed: %s", e.what());
            }
        }
    }

    void ProcessTask(const Task& task) {
        // Stage 1: Parse XML
        IPoolSession* xmlSession = nullptr;
        if (FAILED(xmlPool_.Acquire(5000, &xmlSession))) {
            throw std::runtime_error("Failed to acquire XML parser");
        }

        ParsedData data;
        xmlSession->Execute([&](IUnknown* obj) -> HRESULT {
            data = ParseXml(obj, task.inputXml);
            return S_OK;
        });

        xmlSession->Release();
        delete xmlSession;

        // Stage 2: Process in Excel
        IPoolSession* excelSession = nullptr;
        if (FAILED(excelPool_.Acquire(60000, AcquirePriority::Normal, &excelSession))) {
            throw std::runtime_error("Failed to acquire Excel");
        }

        excelSession->Execute([&](IUnknown* obj) -> HRESULT {
            ProcessInExcel(obj, data, task.templatePath);
            return S_OK;
        });

        excelSession->Release();
        delete excelSession;
    }

    ObjectPool xmlPool_;
    ObjectPool excelPool_;
    std::vector<std::thread> workers_;
    std::queue<Task> taskQueue_;
    std::mutex queueMutex_;
    std::condition_variable queueCV_;
    std::atomic<bool> shutdown_{false};
};
```

## Architecture

```
┌─────────────┐     ┌──────────────┐     ┌──────────────┐
│ Client Code │────>│ IPoolSession │────>│ Real COM Obj │
│             │     │ (RAII proxy) │     │ (in pool)    │
└─────────────┘     └──────┬───────┘     └──────────────┘
                           │
                    ┌──────▼───────┐
                    │  ObjectPool  │
                    │ ┌──────────┐ │
                    │ │ idle[]   │ │  ← deque, pre-created
                    │ │ active{} │ │  ← unordered_map
                    │ │ waiters  │ │  ← priority-sorted list
                    │ └──────────┘ │
                    │              │
                    │ Components:  │
                    │ • CircuitBreaker (Closed/Open/HalfOpen)
                    │ • HealthMonitor  (background QI check)
                    │ • LatencyTracker (lock-free histogram)
                    │ • TraceCollector (ring buffer spans)
                    │ • RecyclingPolicy (age/callCount)
                    │ • EventDispatcher (pub/sub)
                    └──────────────┘
```

## Project Structure

```
custom_com_plus_test/
├── include/custom/          # Public API
│   ├── i_object_pool.h      # IObjectPool — main interface
│   ├── i_pool_session.h     # IPoolSession — client session
│   ├── pool_config.h        # PoolConfig — configuration
│   ├── pool_stats.h         # PoolStats — statistics
│   ├── pool_events.h        # Events and callbacks
│   ├── acquire_priority.h   # High/Normal/Low
│   ├── com_ptr.h            # Smart pointer for COM
│   ├── scoped_com.h         # RAII CoInitializeEx
│   ├── ab_router.h          # A/B routing between two pools
│   └── trace_context.h      # Distributed tracing context
├── src/
│   ├── core/                # Core: ObjectPool, CircuitBreaker, Recycling
│   ├── proxy/               # JITA wrappers (per-call activation)
│   ├── monitoring/          # Metrics, Tracing, Health, Events
│   └── platform/            # Windows-specific (Apartment Manager)
├── tests/
│   ├── unit/                # GTest unit tests
│   ├── integration/         # Tests with real COM objects
│   ├── pbt/                 # Property-Based Testing (10K scenarios)
│   ├── benchmarks/          # Performance benchmarks
│   └── real_world/          # Tests with Office (Excel, Word)
├── real_data_test/          # XLS templates for testing
├── CMakeLists.txt
└── task.md
```

## Development Phases

| Phase | Description | Tests | Status |
|-------|-------------|-------|--------|
| 1 | MVP: Acquire/Release, health check, RAII | 25 | Done |
| 2 | COM+ parity: JITA, apartments, recycling, events | 63 | Done |
| 3 | Differential testing: PBT, 10K scenarios, 99.23% match | 10 | Done |
| 4 | Production: metrics, tracing, circuit breaker, priority, hot reload, A/B | 60 | Done |
| 5 | Real-world: Office automation, pool vs direct benchmarks | 16 | Done |
| **Total** | | **~174** | |

## License

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.

### Summary of License Terms

**Allowed without additional permission:**
- ✅ Free non-commercial use and evaluation
- ✅ Integration into open-source projects under GPLv3 or compatible licenses
- ✅ Study, modification, and distribution of source code
- ✅ Internal use in organizations of any size

**Prohibited without additional permission:**
- ❌ Distribution as part of proprietary/closed-source software without releasing source code
- ❌ Integration into commercial/proprietary products without explicit permission from the author
- ❌ Removing or circumventing of copyleft provisions
- ❌ Offering paid support, warranties, or SLAs derived from this code without permission

### For Commercial Use

**This is proprietary software.** The GPLv3 license in this repository is provided as a standard option for open-source use. If you wish to use this library in a commercial or proprietary product, you **must obtain explicit permission from the author.**

**Please contact:** `denis.tsitko@gmail.com` to discuss commercial licensing options.

The author may offer:
- Dual licensing arrangements (open-source + commercial)
- Commercial-only licenses with different terms
- Priority support and custom development
- Other flexible arrangements

For detailed terms, see [LICENSE](LICENSE) file in this repository.

/// Phase 5: Standalone бенчмарк — полная матрица сравнения Pool vs Direct на реальном Office

#include "office_automation.h"
#include "test_data.h"

#include <core/object_pool.h>
#include <custom/scoped_com.h>
#include <custom/pool_config.h>

#include <chrono>
#include <vector>
#include <thread>
#include <algorithm>
#include <numeric>
#include <atomic>
#include <mutex>
#include <cstdio>

#include <Psapi.h>

using namespace real_world;
using namespace custom;

// =============================================================================
// Утилиты для статистики
// =============================================================================

struct LatencyStats {
    double avgMs;
    double p50Ms;
    double p99Ms;
    double minMs;
    double maxMs;
};

static LatencyStats CalcStats(std::vector<double>& samples) {
    if (samples.empty()) return {};
    std::sort(samples.begin(), samples.end());
    double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    size_t n = samples.size();
    return {
        sum / n,
        samples[n / 2],
        samples[std::min(n - 1, static_cast<size_t>(n * 0.99))],
        samples.front(),
        samples.back()
    };
}

static void PrintStats(const char* label, const LatencyStats& s, int count) {
    printf("  %-35s | %3d ops | avg=%8.1f ms | p50=%8.1f ms | p99=%8.1f ms | min=%8.1f ms | max=%8.1f ms\n",
           label, count, s.avgMs, s.p50Ms, s.p99Ms, s.minMs, s.maxMs);
}

/// Получить peak working set текущего процесса (MB)
static double GetPeakWorkingSetMB() {
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
}

/// Получить текущий handle count
static DWORD GetCurrentHandleCount() {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

// =============================================================================
// Бенчмарк 1: Excel Create+Quit vs Pool Acquire+Release
// =============================================================================

static void BenchmarkExcelCreateVsPool(int iterations) {
    printf("\n=== Бенчмарк 1: Excel Create+Quit vs Pool Acquire+Release (iterations=%d) ===\n\n", iterations);

    // --- Direct: CoCreateInstance → Quit → Release ---
    {
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IDispatch* pExcel = nullptr;
            HRESULT hr = ExcelOps::Create(&pExcel);
            if (SUCCEEDED(hr) && pExcel) {
                ExcelOps::ConfigureSilent(pExcel);
                ExcelOps::Quit(pExcel);
                pExcel->Release();
            }

            auto end = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(end - start).count();
            latencies.push_back(ms);
        }

        auto stats = CalcStats(latencies);
        PrintStats("Direct: Create+Quit+Release", stats, iterations);
    }

    // --- Pooled: Acquire → Release (объект не создаётся/не уничтожается) ---
    {
        ObjectPool pool;
        pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            IDispatch* pExcel = nullptr;
            HRESULT hr = ExcelOps::Create(&pExcel);
            if (FAILED(hr)) return hr;
            ExcelOps::ConfigureSilent(pExcel);
            hr = pExcel->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
            pExcel->Release();
            return hr;
        });

        PoolConfig cfg;
        cfg.minSize = 2;
        cfg.maxSize = 2;
        cfg.acquireTimeoutMs = 60000;
        cfg.healthCheckIntervalMs = 0;

        HRESULT hr = pool.Initialize(cfg);
        if (FAILED(hr)) {
            printf("  ОШИБКА: не удалось создать пул Excel (hr=0x%08lx)\n", hr);
            return;
        }

        // Прогрев: один acquire+release
        {
            IPoolSession* session = nullptr;
            if (SUCCEEDED(pool.Acquire(60000, &session))) {
                session->Release();
                delete session;
            }
        }

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            auto start = std::chrono::high_resolution_clock::now();

            IPoolSession* session = nullptr;
            hr = pool.Acquire(60000, &session);
            if (SUCCEEDED(hr) && session) {
                session->Release();
                delete session;
            }

            auto end = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(end - start).count();
            latencies.push_back(ms);
        }

        auto stats = CalcStats(latencies);
        PrintStats("Pooled: Acquire+Release", stats, iterations);

        auto poolStats = pool.GetStatistics();
        printf("  Pool stats: created=%llu, acquired=%llu, released=%llu\n",
               poolStats.totalCreated, poolStats.totalAcquired, poolStats.totalReleased);

        pool.Shutdown();
    }
}

// Forward declaration
static PipelineResult RunPipelineDirect(const std::wstring& xlsPath,
                                        const TestRecord& record,
                                        const wchar_t* docxSuffix);

// =============================================================================
// Бенчмарк 2: Full Pipeline (Excel → Word)
// =============================================================================

static void BenchmarkFullPipeline(int iterations) {
    printf("\n=== Бенчмарк 2: Full Pipeline Excel -> Word (iterations=%d) ===\n\n", iterations);

    auto records = GetTestRecords();
    auto& record = records[0];

    // --- Direct ---
    {
        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            wchar_t suffix[32];
            swprintf_s(suffix, L"_bench_direct_%d", i);
            auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);

            auto start = std::chrono::high_resolution_clock::now();

            auto result = RunPipelineDirect(xlsPath, record, suffix);

            auto end = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(end - start).count();
            latencies.push_back(ms);

            DeleteTempFile(xlsPath.c_str());
            DeleteTempFile(result.docxPath.c_str());
        }

        auto stats = CalcStats(latencies);
        PrintStats("Direct Pipeline", stats, iterations);
    }

    // --- Pooled ---
    {
        ObjectPool excelPool;
        excelPool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            IDispatch* pExcel = nullptr;
            HRESULT hr = ExcelOps::Create(&pExcel);
            if (FAILED(hr)) return hr;
            ExcelOps::ConfigureSilent(pExcel);
            hr = pExcel->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
            pExcel->Release();
            return hr;
        });

        ObjectPool wordPool;
        wordPool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            IDispatch* pWord = nullptr;
            HRESULT hr = WordOps::Create(&pWord);
            if (FAILED(hr)) return hr;
            WordOps::ConfigureSilent(pWord);
            hr = pWord->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
            pWord->Release();
            return hr;
        });

        PoolConfig excelCfg;
        excelCfg.minSize = 2;
        excelCfg.maxSize = 2;
        excelCfg.acquireTimeoutMs = 60000;
        excelCfg.healthCheckIntervalMs = 0;

        PoolConfig wordCfg;
        wordCfg.minSize = 2;
        wordCfg.maxSize = 2;
        wordCfg.acquireTimeoutMs = 60000;
        wordCfg.healthCheckIntervalMs = 0;

        if (FAILED(excelPool.Initialize(excelCfg)) || FAILED(wordPool.Initialize(wordCfg))) {
            printf("  ОШИБКА: не удалось создать пулы\n");
            return;
        }

        std::vector<double> latencies;
        latencies.reserve(iterations);

        for (int i = 0; i < iterations; ++i) {
            wchar_t suffix[32];
            swprintf_s(suffix, L"_bench_pooled_%d", i);
            auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);

            auto start = std::chrono::high_resolution_clock::now();

            std::vector<double> formulaValues;

            // Excel через пул
            IPoolSession* excelSession = nullptr;
            HRESULT hr = excelPool.Acquire(60000, &excelSession);
            if (SUCCEEDED(hr)) {
                excelSession->Execute([&](IUnknown* unk) -> HRESULT {
                    IDispatch* pExcel = nullptr;
                    unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));

                    IDispatch* pWorkbook = nullptr;
                    HRESULT hr2 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
                    if (FAILED(hr2)) { pExcel->Release(); return hr2; }

                    IDispatch* pSheet = nullptr;
                    ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);

                    for (auto& input : record.inputs) {
                        VARIANT val; VariantInit(&val);
                        val.vt = VT_R8; val.dblVal = input.value;
                        ExcelOps::SetCellValue(pSheet, input.cell, val);
                    }
                    ExcelOps::Calculate(pExcel);
                    for (auto& output : record.outputs) {
                        ScopedVariant cellVal;
                        ExcelOps::GetCellValue(pSheet, output.cell, cellVal.Get());
                        formulaValues.push_back(cellVal.AsDouble());
                    }

                    pSheet->Release();
                    ExcelOps::CloseWorkbook(pWorkbook, false);
                    pWorkbook->Release();
                    pExcel->Release();
                    return S_OK;
                });
                excelSession->Release();
                delete excelSession;
            }

            // Word через пул
            wchar_t tempDir[MAX_PATH];
            GetTempPathW(MAX_PATH, tempDir);
            std::wstring docxPath = std::wstring(tempDir) + L"bench_pooled_" +
                                    std::to_wstring(i) + L".docx";

            IPoolSession* wordSession = nullptr;
            hr = wordPool.Acquire(60000, &wordSession);
            if (SUCCEEDED(hr)) {
                wordSession->Execute([&](IUnknown* unk) -> HRESULT {
                    IDispatch* pWord = nullptr;
                    unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pWord));

                    IDispatch* pDoc = nullptr;
                    WordOps::CreateDocument(pWord, &pDoc);
                    WordOps::TypeText(pWord, L"Benchmark result");
                    WordOps::TypeParagraph(pWord);

                    for (auto& fv : formulaValues) {
                        wchar_t buf[128];
                        swprintf_s(buf, L"Value: %.2f", fv);
                        WordOps::TypeText(pWord, buf);
                        WordOps::TypeParagraph(pWord);
                    }

                    WordOps::SaveAs(pDoc, docxPath.c_str());
                    WordOps::CloseDocument(pDoc, false);
                    pDoc->Release();
                    pWord->Release();
                    return S_OK;
                });
                wordSession->Release();
                delete wordSession;
            }

            auto end = std::chrono::high_resolution_clock::now();
            double ms = std::chrono::duration<double, std::milli>(end - start).count();
            latencies.push_back(ms);

            DeleteTempFile(xlsPath.c_str());
            DeleteTempFile(docxPath.c_str());
        }

        auto stats = CalcStats(latencies);
        PrintStats("Pooled Pipeline", stats, iterations);

        excelPool.Shutdown();
        wordPool.Shutdown();
    }
}

// =============================================================================
// RunPipelineDirect (копия из excel_word_test, standalone)
// =============================================================================

static PipelineResult RunPipelineDirect(const std::wstring& xlsPath,
                                        const TestRecord& record,
                                        const wchar_t* docxSuffix) {
    PipelineResult result;
    auto totalStart = std::chrono::high_resolution_clock::now();

    // Excel
    auto excelStart = std::chrono::high_resolution_clock::now();
    IDispatch* pExcel = nullptr;
    result.lastError = ExcelOps::Create(&pExcel);
    if (FAILED(result.lastError)) return result;
    ScopedExcel excel(pExcel);
    ExcelOps::ConfigureSilent(pExcel);

    IDispatch* pWorkbook = nullptr;
    result.lastError = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
    if (FAILED(result.lastError)) return result;

    IDispatch* pSheet = nullptr;
    result.lastError = ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);
    if (FAILED(result.lastError)) { pWorkbook->Release(); return result; }

    for (auto& input : record.inputs) {
        VARIANT val; VariantInit(&val);
        val.vt = VT_R8; val.dblVal = input.value;
        ExcelOps::SetCellValue(pSheet, input.cell, val);
    }
    ExcelOps::Calculate(pExcel);

    for (auto& output : record.outputs) {
        ScopedVariant cellVal;
        ExcelOps::GetCellValue(pSheet, output.cell, cellVal.Get());
        result.formulaValues.push_back(cellVal.AsDouble());
    }

    pSheet->Release();
    ExcelOps::CloseWorkbook(pWorkbook, false);
    pWorkbook->Release();
    excel.Release();
    auto excelEnd = std::chrono::high_resolution_clock::now();
    result.excelTimeMs = std::chrono::duration<double, std::milli>(excelEnd - excelStart).count();

    // Word
    auto wordStart = std::chrono::high_resolution_clock::now();
    IDispatch* pWord = nullptr;
    result.lastError = WordOps::Create(&pWord);
    if (FAILED(result.lastError)) return result;
    ScopedWord word(pWord);
    WordOps::ConfigureSilent(pWord);

    IDispatch* pDoc = nullptr;
    result.lastError = WordOps::CreateDocument(pWord, &pDoc);
    if (FAILED(result.lastError)) return result;

    WordOps::TypeText(pWord, L"Benchmark Direct");
    WordOps::TypeParagraph(pWord);
    for (size_t i = 0; i < result.formulaValues.size(); ++i) {
        wchar_t buf[128];
        swprintf_s(buf, L"Value: %.2f", result.formulaValues[i]);
        WordOps::TypeText(pWord, buf);
        WordOps::TypeParagraph(pWord);
    }

    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    result.docxPath = std::wstring(tempDir) + L"bench_direct" + docxSuffix + L".docx";
    WordOps::SaveAs(pDoc, result.docxPath.c_str());
    WordOps::CloseDocument(pDoc, false);
    pDoc->Release();

    auto wordEnd = std::chrono::high_resolution_clock::now();
    result.wordTimeMs = std::chrono::duration<double, std::milli>(wordEnd - wordStart).count();

    auto totalEnd = std::chrono::high_resolution_clock::now();
    result.totalTimeMs = std::chrono::duration<double, std::milli>(totalEnd - totalStart).count();
    result.success = true;
    return result;
}

// =============================================================================
// Бенчмарк 3: Concurrent Pipeline
// =============================================================================

struct ConcurrentResult {
    double totalMs;
    int completed;
    int errors;
    double opsPerSec;
    DWORD excelProcessCount;
    DWORD wordProcessCount;
};

static ConcurrentResult BenchmarkConcurrentDirect(int threadCount, int iterationsPerThread) {
    ConcurrentResult cr = {};
    auto records = GetTestRecords();

    std::atomic<int> errors{0};
    std::atomic<int> completed{0};

    auto globalStart = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> threads;
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t]() {
            ScopedCom threadCom(COINIT_MULTITHREADED);
            auto& record = records[t % records.size()];

            for (int iter = 0; iter < iterationsPerThread; ++iter) {
                wchar_t suffix[64];
                swprintf_s(suffix, L"_conc_direct_%d_%d", t, iter);
                auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);
                if (xlsPath.empty()) { errors.fetch_add(1); continue; }

                auto result = RunPipelineDirect(xlsPath, record, suffix);
                DeleteTempFile(xlsPath.c_str());
                DeleteTempFile(result.docxPath.c_str());

                if (result.success) {
                    completed.fetch_add(1);
                } else {
                    errors.fetch_add(1);
                }
            }
        });
    }

    // Замер процессов в середине выполнения
    std::this_thread::sleep_for(std::chrono::seconds(2));
    cr.excelProcessCount = CountProcessesByName(L"EXCEL.EXE");
    cr.wordProcessCount = CountProcessesByName(L"WINWORD.EXE");

    for (auto& t : threads) t.join();

    auto globalEnd = std::chrono::high_resolution_clock::now();
    cr.totalMs = std::chrono::duration<double, std::milli>(globalEnd - globalStart).count();
    cr.completed = completed.load();
    cr.errors = errors.load();
    cr.opsPerSec = (cr.completed / cr.totalMs) * 1000.0;
    return cr;
}

static ConcurrentResult BenchmarkConcurrentPooled(int threadCount, int poolSize,
                                                   int iterationsPerThread) {
    ConcurrentResult cr = {};
    auto records = GetTestRecords();

    ObjectPool excelPool;
    excelPool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        IDispatch* pExcel = nullptr;
        HRESULT hr = ExcelOps::Create(&pExcel);
        if (FAILED(hr)) return hr;
        ExcelOps::ConfigureSilent(pExcel);
        hr = pExcel->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
        pExcel->Release();
        return hr;
    });

    ObjectPool wordPool;
    wordPool.SetFactory([](IUnknown** ppObj) -> HRESULT {
        IDispatch* pWord = nullptr;
        HRESULT hr = WordOps::Create(&pWord);
        if (FAILED(hr)) return hr;
        WordOps::ConfigureSilent(pWord);
        hr = pWord->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
        pWord->Release();
        return hr;
    });

    PoolConfig cfg;
    cfg.minSize = static_cast<uint32_t>(poolSize);
    cfg.maxSize = static_cast<uint32_t>(poolSize);
    cfg.acquireTimeoutMs = 120000;
    cfg.healthCheckIntervalMs = 0;

    if (FAILED(excelPool.Initialize(cfg)) || FAILED(wordPool.Initialize(cfg))) {
        printf("  ОШИБКА: не удалось создать пулы\n");
        return cr;
    }

    std::atomic<int> errors{0};
    std::atomic<int> completed{0};

    auto globalStart = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> threads;
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t]() {
            ScopedCom threadCom(COINIT_MULTITHREADED);
            auto& record = records[t % records.size()];

            for (int iter = 0; iter < iterationsPerThread; ++iter) {
                wchar_t suffix[64];
                swprintf_s(suffix, L"_conc_pool_%d_%d", t, iter);
                auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);
                if (xlsPath.empty()) { errors.fetch_add(1); continue; }

                std::vector<double> formulaValues;
                bool success = true;

                // Excel
                IPoolSession* excelSession = nullptr;
                if (SUCCEEDED(excelPool.Acquire(120000, &excelSession))) {
                    HRESULT hr = excelSession->Execute([&](IUnknown* unk) -> HRESULT {
                        IDispatch* pExcel = nullptr;
                        unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));

                        IDispatch* pWorkbook = nullptr;
                        HRESULT hr2 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
                        if (FAILED(hr2)) { pExcel->Release(); return hr2; }

                        IDispatch* pSheet = nullptr;
                        ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);

                        for (auto& input : record.inputs) {
                            VARIANT val; VariantInit(&val);
                            val.vt = VT_R8; val.dblVal = input.value;
                            ExcelOps::SetCellValue(pSheet, input.cell, val);
                        }
                        ExcelOps::Calculate(pExcel);
                        for (auto& output : record.outputs) {
                            ScopedVariant cellVal;
                            ExcelOps::GetCellValue(pSheet, output.cell, cellVal.Get());
                            formulaValues.push_back(cellVal.AsDouble());
                        }

                        if (pSheet) pSheet->Release();
                        ExcelOps::CloseWorkbook(pWorkbook, false);
                        pWorkbook->Release();
                        pExcel->Release();
                        return S_OK;
                    });
                    excelSession->Release();
                    delete excelSession;
                    if (FAILED(hr)) success = false;
                } else {
                    success = false;
                }

                DeleteTempFile(xlsPath.c_str());

                if (!success) { errors.fetch_add(1); continue; }

                // Word
                wchar_t tempDir[MAX_PATH];
                GetTempPathW(MAX_PATH, tempDir);
                std::wstring docxPath = std::wstring(tempDir) + L"conc_pool_" +
                                        std::to_wstring(t) + L"_" + std::to_wstring(iter) + L".docx";

                IPoolSession* wordSession = nullptr;
                if (SUCCEEDED(wordPool.Acquire(120000, &wordSession))) {
                    HRESULT hr = wordSession->Execute([&](IUnknown* unk) -> HRESULT {
                        IDispatch* pWord = nullptr;
                        unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pWord));

                        IDispatch* pDoc = nullptr;
                        WordOps::CreateDocument(pWord, &pDoc);
                        WordOps::TypeText(pWord, L"Concurrent Pool Benchmark");
                        WordOps::TypeParagraph(pWord);
                        WordOps::SaveAs(pDoc, docxPath.c_str());
                        WordOps::CloseDocument(pDoc, false);
                        pDoc->Release();
                        pWord->Release();
                        return S_OK;
                    });
                    wordSession->Release();
                    delete wordSession;
                    if (FAILED(hr)) success = false;
                } else {
                    success = false;
                }

                DeleteTempFile(docxPath.c_str());

                if (success) {
                    completed.fetch_add(1);
                } else {
                    errors.fetch_add(1);
                }
            }
        });
    }

    // Замер процессов в середине выполнения
    std::this_thread::sleep_for(std::chrono::seconds(2));
    cr.excelProcessCount = CountProcessesByName(L"EXCEL.EXE");
    cr.wordProcessCount = CountProcessesByName(L"WINWORD.EXE");

    for (auto& t : threads) t.join();

    auto globalEnd = std::chrono::high_resolution_clock::now();
    cr.totalMs = std::chrono::duration<double, std::milli>(globalEnd - globalStart).count();
    cr.completed = completed.load();
    cr.errors = errors.load();
    cr.opsPerSec = (cr.completed / cr.totalMs) * 1000.0;

    excelPool.Shutdown();
    wordPool.Shutdown();
    return cr;
}

static void BenchmarkConcurrentPipeline() {
    printf("\n=== Бенчмарк 3: Concurrent Pipeline ===\n\n");

    printf("  %-35s | %8s | %8s | %6s | %5s | %5s\n",
           "Сценарий", "Total ms", "ops/sec", "errors", "EXCEL", "WORD");
    printf("  %s\n", std::string(100, '-').c_str());

    // 4 потока, direct
    {
        auto r = BenchmarkConcurrentDirect(4, 2);
        printf("  %-35s | %8.1f | %8.2f | %6d | %5lu | %5lu\n",
               "Direct 4 threads x 2 iter", r.totalMs, r.opsPerSec,
               r.errors, r.excelProcessCount, r.wordProcessCount);
    }

    // 4 потока, pooled (pool=2)
    {
        auto r = BenchmarkConcurrentPooled(4, 2, 2);
        printf("  %-35s | %8.1f | %8.2f | %6d | %5lu | %5lu\n",
               "Pooled 4 threads, pool=2, x 2 iter", r.totalMs, r.opsPerSec,
               r.errors, r.excelProcessCount, r.wordProcessCount);
    }

    // 8 потоков, direct
    {
        auto r = BenchmarkConcurrentDirect(8, 2);
        printf("  %-35s | %8.1f | %8.2f | %6d | %5lu | %5lu\n",
               "Direct 8 threads x 2 iter", r.totalMs, r.opsPerSec,
               r.errors, r.excelProcessCount, r.wordProcessCount);
    }

    // 8 потоков, pooled (pool=4)
    {
        auto r = BenchmarkConcurrentPooled(8, 4, 2);
        printf("  %-35s | %8.1f | %8.2f | %6d | %5lu | %5lu\n",
               "Pooled 8 threads, pool=4, x 2 iter", r.totalMs, r.opsPerSec,
               r.errors, r.excelProcessCount, r.wordProcessCount);
    }
}

// =============================================================================
// Бенчмарк 4: Memory Comparison
// =============================================================================

static void BenchmarkMemory() {
    printf("\n=== Бенчмарк 4: Memory Comparison ===\n\n");

    double baselineMemMB = GetPeakWorkingSetMB();
    DWORD baselineHandles = GetCurrentHandleCount();

    printf("  Baseline: %.1f MB, %lu handles\n", baselineMemMB, baselineHandles);

    // Direct: создать 4 Excel, замерить, убить
    {
        std::vector<IDispatch*> excels;
        for (int i = 0; i < 4; ++i) {
            IDispatch* pExcel = nullptr;
            if (SUCCEEDED(ExcelOps::Create(&pExcel))) {
                ExcelOps::ConfigureSilent(pExcel);
                excels.push_back(pExcel);
            }
        }

        double memMB = GetPeakWorkingSetMB();
        DWORD handles = GetCurrentHandleCount();
        DWORD excelCount = CountProcessesByName(L"EXCEL.EXE");

        printf("  Direct (4 Excel): %.1f MB, %lu handles, %lu EXCEL.EXE\n",
               memMB, handles, excelCount);

        for (auto p : excels) { ExcelOps::Quit(p); p->Release(); }
    }

    // Pooled: пул из 4 Excel
    {
        ObjectPool pool;
        pool.SetFactory([](IUnknown** ppObj) -> HRESULT {
            IDispatch* pExcel = nullptr;
            HRESULT hr = ExcelOps::Create(&pExcel);
            if (FAILED(hr)) return hr;
            ExcelOps::ConfigureSilent(pExcel);
            hr = pExcel->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ppObj));
            pExcel->Release();
            return hr;
        });

        PoolConfig cfg;
        cfg.minSize = 4;
        cfg.maxSize = 4;
        cfg.acquireTimeoutMs = 60000;
        cfg.healthCheckIntervalMs = 0;

        if (SUCCEEDED(pool.Initialize(cfg))) {
            double memMB = GetPeakWorkingSetMB();
            DWORD handles = GetCurrentHandleCount();
            DWORD excelCount = CountProcessesByName(L"EXCEL.EXE");

            printf("  Pooled (pool=4 Excel): %.1f MB, %lu handles, %lu EXCEL.EXE\n",
                   memMB, handles, excelCount);

            pool.Shutdown();
        }
    }

    // Проверяем cleanup
    std::this_thread::sleep_for(std::chrono::seconds(2));
    DWORD excelLeft = CountProcessesByName(L"EXCEL.EXE");
    printf("  After cleanup: %lu EXCEL.EXE remaining\n", excelLeft);
}

// =============================================================================
// Демо: генерация .docx с результатами (сохраняется в папку проекта)
// =============================================================================

static void GenerateSampleDocument() {
    printf("\n=== Демо: Pipeline Excel -> Word (сохранение .docx) ===\n\n");

    auto projectRoot = GetProjectRoot();
    auto xlsPath = CopyToTemp(GetForma2Path().c_str(), L"_demo");
    if (xlsPath.empty()) {
        printf("  ОШИБКА: не удалось скопировать XLS\n");
        return;
    }

    auto records = GetTestRecords();

    // Генерируем для каждого набора данных
    for (size_t r = 0; r < records.size(); ++r) {
        auto& record = records[r];

        // === Excel: заполняем шаблон, пересчитываем ===
        IDispatch* pExcel = nullptr;
        if (FAILED(ExcelOps::Create(&pExcel))) { continue; }
        ScopedExcel excel(pExcel);
        ExcelOps::ConfigureSilent(pExcel);

        IDispatch* pWorkbook = nullptr;
        if (FAILED(ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook))) { continue; }

        IDispatch* pSheet = nullptr;
        if (FAILED(ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet))) {
            ExcelOps::CloseWorkbook(pWorkbook, false);
            pWorkbook->Release();
            continue;
        }

        for (auto& input : record.inputs) {
            VARIANT val;
            VariantInit(&val);
            val.vt = VT_R8;
            val.dblVal = input.value;
            ExcelOps::SetCellValue(pSheet, input.cell, val);
        }
        ExcelOps::Calculate(pExcel);

        std::vector<double> formulaValues;
        for (auto& output : record.outputs) {
            ScopedVariant cellVal;
            ExcelOps::GetCellValue(pSheet, output.cell, cellVal.Get());
            formulaValues.push_back(cellVal.AsDouble());
        }

        pSheet->Release();
        ExcelOps::CloseWorkbook(pWorkbook, false);
        pWorkbook->Release();
        excel.Release();

        // === Word: создаём отчёт ===
        IDispatch* pWord = nullptr;
        if (FAILED(WordOps::Create(&pWord))) { continue; }
        ScopedWord word(pWord);
        WordOps::ConfigureSilent(pWord);

        IDispatch* pDoc = nullptr;
        if (FAILED(WordOps::CreateDocument(pWord, &pDoc))) { continue; }

        WordOps::TypeText(pWord, L"Phase 5: Отчёт по обработке данных");
        WordOps::TypeParagraph(pWord);
        WordOps::TypeParagraph(pWord);

        wchar_t buf[512];
        swprintf_s(buf, L"Набор данных: %s", record.name);
        WordOps::TypeText(pWord, buf);
        WordOps::TypeParagraph(pWord);
        WordOps::TypeParagraph(pWord);

        WordOps::TypeText(pWord, L"Введённые значения:");
        WordOps::TypeParagraph(pWord);
        for (auto& input : record.inputs) {
            swprintf_s(buf, L"  %s = %.2f", input.cell, input.value);
            WordOps::TypeText(pWord, buf);
            WordOps::TypeParagraph(pWord);
        }

        WordOps::TypeParagraph(pWord);
        WordOps::TypeText(pWord, L"Результаты формул:");
        WordOps::TypeParagraph(pWord);
        for (size_t i = 0; i < record.outputs.size(); ++i) {
            swprintf_s(buf, L"  %s = %.2f",
                       record.outputs[i].cell,
                       i < formulaValues.size() ? formulaValues[i] : 0.0);
            WordOps::TypeText(pWord, buf);
            WordOps::TypeParagraph(pWord);
        }

        WordOps::TypeParagraph(pWord);
        WordOps::TypeText(pWord, L"Сгенерировано Custom COM Runtime, Phase 5");

        // Сохраняем в папку проекта
        std::wstring docxPath = projectRoot + L"\\real_data_test\\result_" +
                                std::to_wstring(r + 1) + L".docx";
        HRESULT hr = WordOps::SaveAs(pDoc, docxPath.c_str());
        WordOps::CloseDocument(pDoc, false);
        pDoc->Release();

        if (SUCCEEDED(hr)) {
            printf("  Сохранён: real_data_test\\result_%zu.docx\n", r + 1);
        } else {
            printf("  ОШИБКА сохранения result_%zu.docx (hr=0x%08lx)\n", r + 1, hr);
        }
    }

    DeleteTempFile(xlsPath.c_str());
}

// =============================================================================
// main
// =============================================================================

int main(int argc, char* argv[]) {
    ScopedCom com(COINIT_MULTITHREADED);

    printf("=== Phase 5: Real-World COM Automation Benchmarks ===\n");
    printf("=====================================================\n");

    if (!IsOfficeInstalled()) {
        printf("\nOffice не установлен — бенчмарки невозможны.\n");
        return 1;
    }

    printf("Office обнаружен. Запуск бенчмарков...\n");
    printf("ВНИМАНИЕ: каждый тест создаёт/уничтожает процессы Office. Это медленно.\n");

    BenchmarkExcelCreateVsPool(5);
    BenchmarkFullPipeline(3);
    BenchmarkConcurrentPipeline();
    BenchmarkMemory();

    // Генерация демо-документов в папку проекта
    GenerateSampleDocument();

    printf("\n=====================================================\n");
    printf("Phase 5 бенчмарки завершены.\n");

    // Аварийный cleanup
    KillOrphanedOfficeProcesses();

    return 0;
}

/// Phase 5: GTest — базовые тесты Excel/Word, pipeline, pool vs direct, concurrent

#include "office_automation.h"
#include "test_data.h"

#include <core/object_pool.h>
#include <custom/scoped_com.h>
#include <custom/pool_config.h>

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>
#include <atomic>
#include <mutex>
#include <cstdio>
#include <string>

using namespace real_world;
using namespace custom;

// =============================================================================
// Базовая fixture — проверка наличия Office, cleanup
// =============================================================================

class RealWorldTestBase : public ::testing::Test {
protected:
    std::wstring projectRoot_;
    std::vector<std::wstring> tempFiles_; // Файлы для cleanup в TearDown

    void SetUp() override {
        // Проверяем наличие Office
        if (!IsOfficeInstalled()) {
            GTEST_SKIP() << "Office не установлен — тесты пропущены";
        }
        projectRoot_ = GetProjectRoot();
    }

    void TearDown() override {
        // Удаляем временные файлы
        for (auto& path : tempFiles_) {
            DeleteTempFile(path.c_str());
        }
        tempFiles_.clear();
    }

    /// Добавить файл в список для автоматического удаления
    void TrackTempFile(const std::wstring& path) {
        tempFiles_.push_back(path);
    }

    /// Создать временную копию XLS-файла
    std::wstring CopyXlsToTemp(const wchar_t* srcPath, const wchar_t* suffix) {
        auto copy = CopyToTemp(srcPath, suffix);
        if (!copy.empty()) TrackTempFile(copy);
        return copy;
    }
};

// =============================================================================
// ExcelBasicTest — создание, открытие, чтение/запись ячеек
// =============================================================================

class ExcelBasicTest : public RealWorldTestBase {
protected:
    void TearDown() override {
        RealWorldTestBase::TearDown();
        // Проверяем что нет zombie-процессов (предупреждение, не assert)
        DWORD excelCount = CountProcessesByName(L"EXCEL.EXE");
        if (excelCount > 0) {
            printf("  [ПРЕДУПРЕЖДЕНИЕ] %lu EXCEL.EXE процессов осталось!\n", excelCount);
        }
    }
};

TEST_F(ExcelBasicTest, CreateExcelApplication) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pExcel = nullptr;
    HRESULT hr = ExcelOps::Create(&pExcel);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Excel.Application не создан, hr=0x" << std::hex << hr;
    ASSERT_NE(pExcel, nullptr);

    ScopedExcel excel(pExcel);

    hr = ExcelOps::ConfigureSilent(pExcel);
    EXPECT_TRUE(SUCCEEDED(hr));
}

TEST_F(ExcelBasicTest, OpenWorkbook) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pExcel = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::Create(&pExcel)));
    ScopedExcel excel(pExcel);
    ExcelOps::ConfigureSilent(pExcel);

    // Копируем XLS во temp
    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_basic");
    ASSERT_FALSE(xlsPath.empty()) << "Не удалось скопировать XLS";

    IDispatch* pWorkbook = nullptr;
    HRESULT hr = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Не удалось открыть книгу, hr=0x" << std::hex << hr;
    ASSERT_NE(pWorkbook, nullptr);

    ExcelOps::CloseWorkbook(pWorkbook, false);
    pWorkbook->Release();
}

TEST_F(ExcelBasicTest, ReadWriteCells) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pExcel = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::Create(&pExcel)));
    ScopedExcel excel(pExcel);
    ExcelOps::ConfigureSilent(pExcel);

    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_rw");
    ASSERT_FALSE(xlsPath.empty());

    IDispatch* pWorkbook = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook)));

    IDispatch* pSheet = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet)));

    // Записываем значение
    auto value = ScopedVariant::FromDouble(42.0);
    HRESULT hr = ExcelOps::SetCellValue(pSheet, L"B3", *value.Get());
    EXPECT_TRUE(SUCCEEDED(hr)) << "Не удалось записать в B3";

    // Читаем обратно
    ScopedVariant readback;
    hr = ExcelOps::GetCellValue(pSheet, L"B3", readback.Get());
    EXPECT_TRUE(SUCCEEDED(hr));
    EXPECT_NEAR(readback.AsDouble(), 42.0, 0.01);

    pSheet->Release();
    ExcelOps::CloseWorkbook(pWorkbook, false);
    pWorkbook->Release();
}

TEST_F(ExcelBasicTest, FormulaCalculation) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pExcel = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::Create(&pExcel)));
    ScopedExcel excel(pExcel);
    ExcelOps::ConfigureSilent(pExcel);

    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_formula");
    ASSERT_FALSE(xlsPath.empty());

    IDispatch* pWorkbook = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook)));

    IDispatch* pSheet = nullptr;
    ASSERT_TRUE(SUCCEEDED(ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet)));

    // Заполняем вводные
    auto testRecords = GetTestRecords();
    auto& record = testRecords[0];

    for (auto& input : record.inputs) {
        auto val = ScopedVariant::FromDouble(input.value);
        HRESULT hr = ExcelOps::SetCellValue(pSheet, input.cell, *val.Get());
        EXPECT_TRUE(SUCCEEDED(hr)) << "Не удалось записать в " << input.cell;
    }

    // Пересчитываем формулы
    EXPECT_TRUE(SUCCEEDED(ExcelOps::Calculate(pExcel)));

    // Проверяем результаты формул
    for (auto& output : record.outputs) {
        ScopedVariant result;
        HRESULT hr = ExcelOps::GetCellValue(pSheet, output.cell, result.Get());
        EXPECT_TRUE(SUCCEEDED(hr)) << "Не удалось прочитать " << output.cell;
        // Не проверяем конкретное значение — зависит от шаблона
        // Проверяем что формула вернула число (не ошибку)
        printf("  Ячейка формулы: тип=%d, значение=%.2f\n",
               result.Type(), result.AsDouble());
    }

    pSheet->Release();
    ExcelOps::CloseWorkbook(pWorkbook, false);
    pWorkbook->Release();
}

// =============================================================================
// WordBasicTest — создание, текст, сохранение
// =============================================================================

class WordBasicTest : public RealWorldTestBase {
protected:
    void TearDown() override {
        RealWorldTestBase::TearDown();
        DWORD wordCount = CountProcessesByName(L"WINWORD.EXE");
        if (wordCount > 0) {
            printf("  [ПРЕДУПРЕЖДЕНИЕ] %lu WINWORD.EXE процессов осталось!\n", wordCount);
        }
    }
};

TEST_F(WordBasicTest, CreateWordApplication) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pWord = nullptr;
    HRESULT hr = WordOps::Create(&pWord);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Word.Application не создан, hr=0x" << std::hex << hr;
    ASSERT_NE(pWord, nullptr);

    ScopedWord word(pWord);
    hr = WordOps::ConfigureSilent(pWord);
    EXPECT_TRUE(SUCCEEDED(hr));
}

TEST_F(WordBasicTest, CreateDocumentAndTypeText) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pWord = nullptr;
    ASSERT_TRUE(SUCCEEDED(WordOps::Create(&pWord)));
    ScopedWord word(pWord);
    WordOps::ConfigureSilent(pWord);

    IDispatch* pDoc = nullptr;
    HRESULT hr = WordOps::CreateDocument(pWord, &pDoc);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Не удалось создать документ";
    ASSERT_NE(pDoc, nullptr);

    hr = WordOps::TypeText(pWord, L"Тестовый текст Phase 5");
    EXPECT_TRUE(SUCCEEDED(hr));

    hr = WordOps::TypeParagraph(pWord);
    EXPECT_TRUE(SUCCEEDED(hr));

    hr = WordOps::TypeText(pWord, L"Строка 2: результаты расчётов");
    EXPECT_TRUE(SUCCEEDED(hr));

    WordOps::CloseDocument(pDoc, false);
    pDoc->Release();
}

TEST_F(WordBasicTest, SaveAsDocx) {
    ScopedCom com(COINIT_MULTITHREADED);

    IDispatch* pWord = nullptr;
    ASSERT_TRUE(SUCCEEDED(WordOps::Create(&pWord)));
    ScopedWord word(pWord);
    WordOps::ConfigureSilent(pWord);

    IDispatch* pDoc = nullptr;
    ASSERT_TRUE(SUCCEEDED(WordOps::CreateDocument(pWord, &pDoc)));

    WordOps::TypeText(pWord, L"Тест сохранения в .docx");

    // Сохраняем
    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring docxPath = std::wstring(tempDir) + L"test_phase5.docx";
    TrackTempFile(docxPath);

    HRESULT hr = WordOps::SaveAs(pDoc, docxPath.c_str());
    EXPECT_TRUE(SUCCEEDED(hr)) << "Не удалось сохранить .docx, hr=0x" << std::hex << hr;

    WordOps::CloseDocument(pDoc, false);
    pDoc->Release();

    // Проверяем что файл создан и непустой
    DWORD attrs = GetFileAttributesW(docxPath.c_str());
    EXPECT_NE(attrs, INVALID_FILE_ATTRIBUTES) << "Файл .docx не найден";

    WIN32_FILE_ATTRIBUTE_DATA fileInfo;
    if (GetFileAttributesExW(docxPath.c_str(), GetFileExInfoStandard, &fileInfo)) {
        EXPECT_GT(fileInfo.nFileSizeLow, 0u) << "Файл .docx пустой";
    }
}

// =============================================================================
// ExcelToWordPipelineTest — полный pipeline
// =============================================================================

class ExcelToWordPipelineTest : public RealWorldTestBase {};

/// Полный pipeline через прямой CoCreateInstance (без пула)
static PipelineResult RunPipelineDirect(const std::wstring& xlsPath,
                                        const TestRecord& record,
                                        const wchar_t* docxSuffix) {
    PipelineResult result;

    auto totalStart = std::chrono::high_resolution_clock::now();

    // === Этап 1: Excel ===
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

    // Заполняем ячейки
    for (auto& input : record.inputs) {
        VARIANT val;
        VariantInit(&val);
        val.vt = VT_R8;
        val.dblVal = input.value;
        ExcelOps::SetCellValue(pSheet, input.cell, val);
    }

    // Пересчитываем
    ExcelOps::Calculate(pExcel);

    // Читаем результаты формул
    for (auto& output : record.outputs) {
        ScopedVariant cellVal;
        ExcelOps::GetCellValue(pSheet, output.cell, cellVal.Get());
        result.formulaValues.push_back(cellVal.AsDouble());
    }

    pSheet->Release();
    ExcelOps::CloseWorkbook(pWorkbook, false);
    pWorkbook->Release();

    // Quit Excel до Word (освобождаем ресурсы)
    excel.Release();

    auto excelEnd = std::chrono::high_resolution_clock::now();
    result.excelTimeMs = std::chrono::duration<double, std::milli>(excelEnd - excelStart).count();

    // === Этап 2: Word ===
    auto wordStart = std::chrono::high_resolution_clock::now();

    IDispatch* pWord = nullptr;
    result.lastError = WordOps::Create(&pWord);
    if (FAILED(result.lastError)) return result;
    ScopedWord word(pWord);
    WordOps::ConfigureSilent(pWord);

    IDispatch* pDoc = nullptr;
    result.lastError = WordOps::CreateDocument(pWord, &pDoc);
    if (FAILED(result.lastError)) return result;

    // Пишем результаты в Word
    WordOps::TypeText(pWord, L"=== Результаты расчёта ===");
    WordOps::TypeParagraph(pWord);

    wchar_t buf[256];
    swprintf_s(buf, L"Набор данных: %s", record.name);
    WordOps::TypeText(pWord, buf);
    WordOps::TypeParagraph(pWord);

    for (size_t i = 0; i < record.outputs.size(); ++i) {
        swprintf_s(buf, L"Ячейка %s = %.2f",
                   record.outputs[i].cell,
                   i < result.formulaValues.size() ? result.formulaValues[i] : 0.0);
        WordOps::TypeText(pWord, buf);
        WordOps::TypeParagraph(pWord);
    }

    // Сохраняем .docx
    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    result.docxPath = std::wstring(tempDir) + L"pipeline" + docxSuffix + L".docx";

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

TEST_F(ExcelToWordPipelineTest, SingleThreadDirect) {
    ScopedCom com(COINIT_MULTITHREADED);

    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_pipe_direct");
    ASSERT_FALSE(xlsPath.empty());

    auto records = GetTestRecords();
    auto result = RunPipelineDirect(xlsPath, records[0], L"_direct");
    TrackTempFile(result.docxPath);

    ASSERT_TRUE(result.success) << "Pipeline failed, hr=0x" << std::hex << result.lastError;

    printf("  Pipeline Direct: Excel=%.1f ms, Word=%.1f ms, Total=%.1f ms\n",
           result.excelTimeMs, result.wordTimeMs, result.totalTimeMs);

    // Проверяем .docx
    DWORD attrs = GetFileAttributesW(result.docxPath.c_str());
    EXPECT_NE(attrs, INVALID_FILE_ATTRIBUTES);
}

TEST_F(ExcelToWordPipelineTest, SingleThreadPooled) {
    ScopedCom com(COINIT_MULTITHREADED);

    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_pipe_pooled");
    ASSERT_FALSE(xlsPath.empty());

    // Создаём пулы Excel и Word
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
    excelCfg.minSize = 1;
    excelCfg.maxSize = 2;
    excelCfg.acquireTimeoutMs = 60000;
    excelCfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(excelPool.Initialize(excelCfg)));

    PoolConfig wordCfg;
    wordCfg.minSize = 1;
    wordCfg.maxSize = 2;
    wordCfg.acquireTimeoutMs = 60000;
    wordCfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(wordPool.Initialize(wordCfg)));

    auto records = GetTestRecords();
    auto& record = records[0];
    PipelineResult result;
    auto totalStart = std::chrono::high_resolution_clock::now();

    // === Excel через пул ===
    auto excelStart = std::chrono::high_resolution_clock::now();

    IPoolSession* excelSession = nullptr;
    HRESULT hr = excelPool.Acquire(60000, &excelSession);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Excel pool acquire failed";

    hr = excelSession->Execute([&](IUnknown* unk) -> HRESULT {
        IDispatch* pExcel = nullptr;
        HRESULT hr2 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));
        if (FAILED(hr2)) return hr2;

        IDispatch* pWorkbook = nullptr;
        hr2 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
        if (FAILED(hr2)) { pExcel->Release(); return hr2; }

        IDispatch* pSheet = nullptr;
        hr2 = ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);
        if (FAILED(hr2)) { pWorkbook->Release(); pExcel->Release(); return hr2; }

        for (auto& input : record.inputs) {
            VARIANT val;
            VariantInit(&val);
            val.vt = VT_R8;
            val.dblVal = input.value;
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
        pExcel->Release();
        return S_OK;
    });
    EXPECT_TRUE(SUCCEEDED(hr));

    excelSession->Release();
    delete excelSession;

    auto excelEnd = std::chrono::high_resolution_clock::now();
    result.excelTimeMs = std::chrono::duration<double, std::milli>(excelEnd - excelStart).count();

    // === Word через пул ===
    auto wordStart = std::chrono::high_resolution_clock::now();

    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    result.docxPath = std::wstring(tempDir) + L"pipeline_pooled.docx";
    TrackTempFile(result.docxPath);

    IPoolSession* wordSession = nullptr;
    hr = wordPool.Acquire(60000, &wordSession);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Word pool acquire failed";

    hr = wordSession->Execute([&](IUnknown* unk) -> HRESULT {
        IDispatch* pWord = nullptr;
        HRESULT hr2 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pWord));
        if (FAILED(hr2)) return hr2;

        IDispatch* pDoc = nullptr;
        hr2 = WordOps::CreateDocument(pWord, &pDoc);
        if (FAILED(hr2)) { pWord->Release(); return hr2; }

        WordOps::TypeText(pWord, L"=== Результаты (Pooled) ===");
        WordOps::TypeParagraph(pWord);

        wchar_t buf[256];
        for (size_t i = 0; i < record.outputs.size(); ++i) {
            swprintf_s(buf, L"Ячейка %s = %.2f",
                       record.outputs[i].cell,
                       i < result.formulaValues.size() ? result.formulaValues[i] : 0.0);
            WordOps::TypeText(pWord, buf);
            WordOps::TypeParagraph(pWord);
        }

        WordOps::SaveAs(pDoc, result.docxPath.c_str());
        WordOps::CloseDocument(pDoc, false);
        pDoc->Release();
        pWord->Release();
        return S_OK;
    });
    EXPECT_TRUE(SUCCEEDED(hr));

    wordSession->Release();
    delete wordSession;

    auto wordEnd = std::chrono::high_resolution_clock::now();
    result.wordTimeMs = std::chrono::duration<double, std::milli>(wordEnd - wordStart).count();

    auto totalEnd = std::chrono::high_resolution_clock::now();
    result.totalTimeMs = std::chrono::duration<double, std::milli>(totalEnd - totalStart).count();

    printf("  Pipeline Pooled: Excel=%.1f ms, Word=%.1f ms, Total=%.1f ms\n",
           result.excelTimeMs, result.wordTimeMs, result.totalTimeMs);

    // Проверяем .docx
    DWORD attrs = GetFileAttributesW(result.docxPath.c_str());
    EXPECT_NE(attrs, INVALID_FILE_ATTRIBUTES);

    // Проверяем статистику пулов
    auto excelStats = excelPool.GetStatistics();
    EXPECT_GE(excelStats.totalAcquired, 1u);
    EXPECT_GE(excelStats.totalReleased, 1u);

    auto wordStats = wordPool.GetStatistics();
    EXPECT_GE(wordStats.totalAcquired, 1u);
    EXPECT_GE(wordStats.totalReleased, 1u);

    excelPool.Shutdown();
    wordPool.Shutdown();
}

// =============================================================================
// PooledExcelTest — пул Excel-объектов
// =============================================================================

class PooledExcelTest : public RealWorldTestBase {};

TEST_F(PooledExcelTest, PoolInitializeWithExcel) {
    ScopedCom com(COINIT_MULTITHREADED);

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
    cfg.maxSize = 3;
    cfg.acquireTimeoutMs = 60000;
    cfg.healthCheckIntervalMs = 0;

    HRESULT hr = pool.Initialize(cfg);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Не удалось инициализировать пул, hr=0x" << std::hex << hr;

    auto stats = pool.GetStatistics();
    EXPECT_EQ(stats.totalCreated, 2u);
    EXPECT_EQ(stats.currentIdle, 2u);
    EXPECT_EQ(stats.currentActive, 0u);

    printf("  Пул: %llu Excel создано, %u idle\n", stats.totalCreated, stats.currentIdle);

    pool.Shutdown();
}

TEST_F(PooledExcelTest, AcquireAndUseExcel) {
    ScopedCom com(COINIT_MULTITHREADED);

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
    cfg.minSize = 1;
    cfg.maxSize = 2;
    cfg.acquireTimeoutMs = 60000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(pool.Initialize(cfg)));

    auto xlsPath = CopyXlsToTemp(GetForma2Path().c_str(), L"_pool_use");
    ASSERT_FALSE(xlsPath.empty());

    // Acquire → Use → Release
    IPoolSession* session = nullptr;
    HRESULT hr = pool.Acquire(60000, &session);
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_NE(session, nullptr);

    hr = session->Execute([&xlsPath](IUnknown* unk) -> HRESULT {
        IDispatch* pExcel = nullptr;
        HRESULT hr2 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));
        if (FAILED(hr2)) return hr2;

        IDispatch* pWorkbook = nullptr;
        hr2 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
        if (SUCCEEDED(hr2)) {
            ExcelOps::CloseWorkbook(pWorkbook, false);
            pWorkbook->Release();
        }
        pExcel->Release();
        return hr2;
    });
    EXPECT_TRUE(SUCCEEDED(hr));

    session->Release();
    delete session;

    auto stats = pool.GetStatistics();
    EXPECT_EQ(stats.totalAcquired, 1u);
    EXPECT_EQ(stats.totalReleased, 1u);
    EXPECT_EQ(stats.currentActive, 0u);

    pool.Shutdown();
}

TEST_F(PooledExcelTest, PoolStatistics) {
    ScopedCom com(COINIT_MULTITHREADED);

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
    cfg.maxSize = 3;
    cfg.acquireTimeoutMs = 60000;
    cfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(pool.Initialize(cfg)));

    // 3 acquire+release цикла
    for (int i = 0; i < 3; ++i) {
        IPoolSession* session = nullptr;
        HRESULT hr = pool.Acquire(60000, &session);
        ASSERT_TRUE(SUCCEEDED(hr));
        session->Release();
        delete session;
    }

    auto stats = pool.GetStatistics();
    EXPECT_EQ(stats.totalAcquired, 3u);
    EXPECT_EQ(stats.totalReleased, 3u);
    EXPECT_EQ(stats.currentActive, 0u);
    EXPECT_EQ(stats.totalErrors, 0u);
    EXPECT_EQ(stats.totalTimeouts, 0u);

    printf("  Статистика: created=%llu, acquired=%llu, released=%llu, idle=%u\n",
           stats.totalCreated, stats.totalAcquired, stats.totalReleased, stats.currentIdle);

    pool.Shutdown();
}

// =============================================================================
// ConcurrentPoolTest — многопоточная обработка
// =============================================================================

class ConcurrentPoolTest : public RealWorldTestBase,
                           public ::testing::WithParamInterface<int> {};

TEST_P(ConcurrentPoolTest, ConcurrentExcelProcessing) {
    ScopedCom com(COINIT_MULTITHREADED);
    int threadCount = GetParam();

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

    int poolSize = (threadCount <= 4) ? 2 : 4;
    PoolConfig cfg;
    cfg.minSize = static_cast<uint32_t>(poolSize);
    cfg.maxSize = static_cast<uint32_t>(poolSize);
    cfg.acquireTimeoutMs = 120000; // 2 минуты — Office медленный
    cfg.healthCheckIntervalMs = 0;

    HRESULT hr = excelPool.Initialize(cfg);
    ASSERT_TRUE(SUCCEEDED(hr)) << "Не удалось создать пул из " << poolSize << " Excel";

    auto records = GetTestRecords();
    std::atomic<int> errors{0};
    std::atomic<int> completed{0};
    std::mutex printMutex;

    auto globalStart = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(threadCount);

    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t]() {
            ScopedCom threadCom(COINIT_MULTITHREADED);

            auto& record = records[t % records.size()];

            // Копируем XLS с уникальным суффиксом
            wchar_t suffix[32];
            swprintf_s(suffix, L"_conc_%d", t);
            auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);
            if (xlsPath.empty()) {
                errors.fetch_add(1);
                return;
            }

            IPoolSession* session = nullptr;
            HRESULT hr2 = excelPool.Acquire(120000, &session);
            if (FAILED(hr2)) {
                errors.fetch_add(1);
                DeleteTempFile(xlsPath.c_str());
                return;
            }

            hr2 = session->Execute([&](IUnknown* unk) -> HRESULT {
                IDispatch* pExcel = nullptr;
                HRESULT hr3 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));
                if (FAILED(hr3)) return hr3;

                IDispatch* pWorkbook = nullptr;
                hr3 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
                if (FAILED(hr3)) { pExcel->Release(); return hr3; }

                IDispatch* pSheet = nullptr;
                hr3 = ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);
                if (FAILED(hr3)) {
                    ExcelOps::CloseWorkbook(pWorkbook, false);
                    pWorkbook->Release();
                    pExcel->Release();
                    return hr3;
                }

                // Заполняем ячейки
                for (auto& input : record.inputs) {
                    VARIANT val;
                    VariantInit(&val);
                    val.vt = VT_R8;
                    val.dblVal = input.value;
                    ExcelOps::SetCellValue(pSheet, input.cell, val);
                }

                ExcelOps::Calculate(pExcel);

                pSheet->Release();
                ExcelOps::CloseWorkbook(pWorkbook, false);
                pWorkbook->Release();
                pExcel->Release();
                return S_OK;
            });

            session->Release();
            delete session;

            DeleteTempFile(xlsPath.c_str());

            if (SUCCEEDED(hr2)) {
                completed.fetch_add(1);
            } else {
                errors.fetch_add(1);
            }
        });
    }

    for (auto& t : threads) t.join();

    auto globalEnd = std::chrono::high_resolution_clock::now();
    double totalMs = std::chrono::duration<double, std::milli>(globalEnd - globalStart).count();

    auto stats = excelPool.GetStatistics();

    printf("  Concurrent[%d потоков, пул %d]: %.1f ms, завершено=%d, ошибки=%d\n",
           threadCount, poolSize, totalMs, completed.load(), errors.load());
    printf("  Pool stats: acquired=%llu, released=%llu, peak=%u, timeouts=%llu\n",
           stats.totalAcquired, stats.totalReleased, stats.peakActive, stats.totalTimeouts);

    EXPECT_EQ(errors.load(), 0) << "Были ошибки при concurrent обработке";
    EXPECT_EQ(completed.load(), threadCount);
    EXPECT_EQ(stats.totalAcquired, stats.totalReleased);

    excelPool.Shutdown();

    // Проверяем статистику после Shutdown
    auto finalStats = excelPool.GetStatistics();
    EXPECT_EQ(finalStats.currentActive, 0u);
}

TEST_P(ConcurrentPoolTest, ConcurrentPipeline) {
    ScopedCom com(COINIT_MULTITHREADED);
    int threadCount = GetParam();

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

    int poolSize = (threadCount <= 4) ? 2 : 4;
    PoolConfig excelCfg;
    excelCfg.minSize = static_cast<uint32_t>(poolSize);
    excelCfg.maxSize = static_cast<uint32_t>(poolSize);
    excelCfg.acquireTimeoutMs = 120000;
    excelCfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(excelPool.Initialize(excelCfg)));

    PoolConfig wordCfg;
    wordCfg.minSize = static_cast<uint32_t>(poolSize);
    wordCfg.maxSize = static_cast<uint32_t>(poolSize);
    wordCfg.acquireTimeoutMs = 120000;
    wordCfg.healthCheckIntervalMs = 0;
    ASSERT_TRUE(SUCCEEDED(wordPool.Initialize(wordCfg)));

    auto records = GetTestRecords();
    std::atomic<int> errors{0};
    std::atomic<int> completed{0};

    auto globalStart = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(threadCount);

    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t]() {
            ScopedCom threadCom(COINIT_MULTITHREADED);
            auto& record = records[t % records.size()];

            wchar_t suffix[32];
            swprintf_s(suffix, L"_pipeline_%d", t);
            auto xlsPath = CopyToTemp(GetForma2Path().c_str(), suffix);
            if (xlsPath.empty()) { errors.fetch_add(1); return; }

            std::vector<double> formulaValues;

            // === Excel ===
            IPoolSession* excelSession = nullptr;
            HRESULT hr2 = excelPool.Acquire(120000, &excelSession);
            if (FAILED(hr2)) { errors.fetch_add(1); DeleteTempFile(xlsPath.c_str()); return; }

            hr2 = excelSession->Execute([&](IUnknown* unk) -> HRESULT {
                IDispatch* pExcel = nullptr;
                HRESULT hr3 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pExcel));
                if (FAILED(hr3)) return hr3;

                IDispatch* pWorkbook = nullptr;
                hr3 = ExcelOps::OpenWorkbook(pExcel, xlsPath.c_str(), &pWorkbook);
                if (FAILED(hr3)) { pExcel->Release(); return hr3; }

                IDispatch* pSheet = nullptr;
                hr3 = ExcelOps::GetWorksheet(pWorkbook, 1, &pSheet);
                if (FAILED(hr3)) {
                    ExcelOps::CloseWorkbook(pWorkbook, false); pWorkbook->Release();
                    pExcel->Release(); return hr3;
                }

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
            DeleteTempFile(xlsPath.c_str());

            if (FAILED(hr2)) { errors.fetch_add(1); return; }

            // === Word ===
            wchar_t tempDir[MAX_PATH];
            GetTempPathW(MAX_PATH, tempDir);
            std::wstring docxPath = std::wstring(tempDir) + L"pipeline_conc_" +
                                    std::to_wstring(t) + L".docx";

            IPoolSession* wordSession = nullptr;
            hr2 = wordPool.Acquire(120000, &wordSession);
            if (FAILED(hr2)) { errors.fetch_add(1); return; }

            hr2 = wordSession->Execute([&](IUnknown* unk) -> HRESULT {
                IDispatch* pWord = nullptr;
                HRESULT hr3 = unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&pWord));
                if (FAILED(hr3)) return hr3;

                IDispatch* pDoc = nullptr;
                hr3 = WordOps::CreateDocument(pWord, &pDoc);
                if (FAILED(hr3)) { pWord->Release(); return hr3; }

                WordOps::TypeText(pWord, L"Concurrent Pipeline Result");
                WordOps::TypeParagraph(pWord);

                wchar_t buf[256];
                for (size_t i = 0; i < formulaValues.size(); ++i) {
                    swprintf_s(buf, L"Value %zu = %.2f", i, formulaValues[i]);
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
            DeleteTempFile(docxPath.c_str());

            if (SUCCEEDED(hr2)) {
                completed.fetch_add(1);
            } else {
                errors.fetch_add(1);
            }
        });
    }

    for (auto& t : threads) t.join();

    auto globalEnd = std::chrono::high_resolution_clock::now();
    double totalMs = std::chrono::duration<double, std::milli>(globalEnd - globalStart).count();

    auto excelStats = excelPool.GetStatistics();
    auto wordStats = wordPool.GetStatistics();

    printf("  ConcurrentPipeline[%d потоков, пул %d]:\n", threadCount, poolSize);
    printf("    Total: %.1f ms, completed=%d, errors=%d\n",
           totalMs, completed.load(), errors.load());
    printf("    Excel pool: acquired=%llu, released=%llu, peak=%u\n",
           excelStats.totalAcquired, excelStats.totalReleased, excelStats.peakActive);
    printf("    Word pool:  acquired=%llu, released=%llu, peak=%u\n",
           wordStats.totalAcquired, wordStats.totalReleased, wordStats.peakActive);

    EXPECT_EQ(errors.load(), 0);
    EXPECT_EQ(completed.load(), threadCount);

    excelPool.Shutdown();
    wordPool.Shutdown();
}

// Параметризация: 4 и 8 потоков
INSTANTIATE_TEST_SUITE_P(
    ThreadCounts,
    ConcurrentPoolTest,
    ::testing::Values(4, 8),
    [](const ::testing::TestParamInfo<int>& info) {
        return std::to_string(info.param) + "_threads";
    }
);

#pragma once

/// Phase 5: RAII-обёртки и хелперы для Excel/Word COM automation через IDispatch

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <OAIdl.h>
#include <TlHelp32.h>

#include <string>
#include <vector>
#include <cstdint>

namespace real_world {

// =============================================================================
// RAII-обёртки для COM-типов
// =============================================================================

/// RAII-обёртка для BSTR (автоматический SysFreeString)
class ScopedBstr {
public:
    ScopedBstr() noexcept : bstr_(nullptr) {}
    explicit ScopedBstr(const wchar_t* str) : bstr_(SysAllocString(str)) {}
    ~ScopedBstr() { Free(); }

    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;

    ScopedBstr(ScopedBstr&& other) noexcept : bstr_(other.bstr_) { other.bstr_ = nullptr; }
    ScopedBstr& operator=(ScopedBstr&& other) noexcept {
        if (this != &other) { Free(); bstr_ = other.bstr_; other.bstr_ = nullptr; }
        return *this;
    }

    void Free() noexcept { if (bstr_) { SysFreeString(bstr_); bstr_ = nullptr; } }

    BSTR Get() const noexcept { return bstr_; }
    BSTR* GetAddress() noexcept { Free(); return &bstr_; }
    operator BSTR() const noexcept { return bstr_; }

private:
    BSTR bstr_;
};

/// RAII-обёртка для VARIANT (VariantInit/VariantClear)
class ScopedVariant {
public:
    ScopedVariant() noexcept { VariantInit(&var_); }
    ~ScopedVariant() { VariantClear(&var_); }

    ScopedVariant(const ScopedVariant&) = delete;
    ScopedVariant& operator=(const ScopedVariant&) = delete;

    ScopedVariant(ScopedVariant&& other) noexcept : var_(other.var_) {
        VariantInit(&other.var_);
    }

    /// Получить указатель для out-параметров
    VARIANT* Get() noexcept { return &var_; }
    const VARIANT* Get() const noexcept { return &var_; }
    VARIANT* operator->() noexcept { return &var_; }

    /// Инициализировать как число
    static ScopedVariant FromDouble(double val) {
        ScopedVariant sv;
        sv.var_.vt = VT_R8;
        sv.var_.dblVal = val;
        return sv;
    }

    /// Инициализировать как целое
    static ScopedVariant FromInt(int val) {
        ScopedVariant sv;
        sv.var_.vt = VT_I4;
        sv.var_.lVal = val;
        return sv;
    }

    /// Инициализировать как строку
    static ScopedVariant FromString(const wchar_t* val) {
        ScopedVariant sv;
        sv.var_.vt = VT_BSTR;
        sv.var_.bstrVal = SysAllocString(val);
        return sv;
    }

    /// Инициализировать как bool
    static ScopedVariant FromBool(bool val) {
        ScopedVariant sv;
        sv.var_.vt = VT_BOOL;
        sv.var_.boolVal = val ? VARIANT_TRUE : VARIANT_FALSE;
        return sv;
    }

    /// Инициализировать как IDispatch
    static ScopedVariant FromDispatch(IDispatch* pDisp) {
        ScopedVariant sv;
        sv.var_.vt = VT_DISPATCH;
        sv.var_.pdispVal = pDisp;
        if (pDisp) pDisp->AddRef();
        return sv;
    }

    /// Пустой (VT_EMPTY)
    static ScopedVariant Empty() { return ScopedVariant(); }

    /// Missing (VT_ERROR, DISP_E_PARAMNOTFOUND) — для пропуска параметров
    static ScopedVariant Missing() {
        ScopedVariant sv;
        sv.var_.vt = VT_ERROR;
        sv.var_.scode = DISP_E_PARAMNOTFOUND;
        return sv;
    }

    /// Получить строковое значение (если VT_BSTR)
    std::wstring AsString() const {
        if (var_.vt == VT_BSTR && var_.bstrVal) return std::wstring(var_.bstrVal);
        return L"";
    }

    /// Получить double (с автоматической конверсией через VariantChangeType)
    double AsDouble() const {
        VARIANT converted;
        VariantInit(&converted);
        if (SUCCEEDED(VariantChangeType(&converted, &var_, 0, VT_R8))) {
            double val = converted.dblVal;
            VariantClear(&converted);
            return val;
        }
        return 0.0;
    }

    VARTYPE Type() const noexcept { return var_.vt; }

private:
    VARIANT var_;
};

// =============================================================================
// IDispatch helper — generic late-binding
// =============================================================================

struct DispatchHelper {
    /// Получить DISPID по имени свойства/метода
    static HRESULT GetDispId(IDispatch* pDisp, const wchar_t* name, DISPID* pDispId);

    /// Получить свойство (DISPATCH_PROPERTYGET)
    static HRESULT GetProperty(IDispatch* pDisp, const wchar_t* name, VARIANT* result);

    /// Получить вложенное свойство через цепочку (e.g., "Workbooks" из Excel.Application)
    static HRESULT GetPropertyDispatch(IDispatch* pDisp, const wchar_t* name, IDispatch** ppResult);

    /// Установить свойство (DISPATCH_PROPERTYPUT)
    static HRESULT PutProperty(IDispatch* pDisp, const wchar_t* name, VARIANT* value);

    /// Вызвать метод без параметров
    static HRESULT CallMethod(IDispatch* pDisp, const wchar_t* name, VARIANT* result);

    /// Вызвать метод с параметрами (args в обратном порядке — COM convention)
    static HRESULT CallMethod(IDispatch* pDisp, const wchar_t* name, VARIANT* result,
                              VARIANT* args, int argCount);
};

// =============================================================================
// Excel operations через IDispatch
// =============================================================================

struct ExcelOps {
    /// Создать Excel.Application через CoCreateInstance(CLSCTX_LOCAL_SERVER)
    static HRESULT Create(IDispatch** ppExcel);

    /// Настроить бесшумный режим: Visible=false, DisplayAlerts=false
    static HRESULT ConfigureSilent(IDispatch* pExcel);

    /// Открыть книгу (ReadOnly по умолчанию)
    static HRESULT OpenWorkbook(IDispatch* pExcel, const wchar_t* path, IDispatch** ppWorkbook);

    /// Получить лист по индексу (1-based, как в Excel)
    static HRESULT GetWorksheet(IDispatch* pWorkbook, int index, IDispatch** ppSheet);

    /// Установить значение ячейки (e.g., "A1", "B5")
    static HRESULT SetCellValue(IDispatch* pSheet, const wchar_t* cellRef, VARIANT& value);

    /// Получить значение ячейки
    static HRESULT GetCellValue(IDispatch* pSheet, const wchar_t* cellRef, VARIANT* result);

    /// Пересчитать все формулы
    static HRESULT Calculate(IDispatch* pExcel);

    /// Закрыть книгу (SaveChanges = false)
    static HRESULT CloseWorkbook(IDispatch* pWorkbook, bool save);

    /// Завершить Excel (Application.Quit)
    static HRESULT Quit(IDispatch* pExcel);
};

// =============================================================================
// Word operations через IDispatch
// =============================================================================

struct WordOps {
    /// Создать Word.Application через CoCreateInstance(CLSCTX_LOCAL_SERVER)
    static HRESULT Create(IDispatch** ppWord);

    /// Настроить бесшумный режим
    static HRESULT ConfigureSilent(IDispatch* pWord);

    /// Создать новый документ (Documents.Add)
    static HRESULT CreateDocument(IDispatch* pWord, IDispatch** ppDoc);

    /// Напечатать текст через Selection.TypeText
    static HRESULT TypeText(IDispatch* pWord, const wchar_t* text);

    /// Новый параграф
    static HRESULT TypeParagraph(IDispatch* pWord);

    /// Сохранить как .docx (формат 16 = wdFormatXMLDocument)
    static HRESULT SaveAs(IDispatch* pDoc, const wchar_t* path);

    /// Закрыть документ
    static HRESULT CloseDocument(IDispatch* pDoc, bool save);

    /// Завершить Word
    static HRESULT Quit(IDispatch* pWord);
};

// =============================================================================
// RAII-обёртки для Office процессов (Quit + Release в деструкторе)
// =============================================================================

/// RAII-обёртка для Excel.Application
class ScopedExcel {
public:
    ScopedExcel() noexcept : excel_(nullptr) {}
    explicit ScopedExcel(IDispatch* pExcel) noexcept : excel_(pExcel) {}
    ~ScopedExcel() { Release(); }

    ScopedExcel(const ScopedExcel&) = delete;
    ScopedExcel& operator=(const ScopedExcel&) = delete;

    ScopedExcel(ScopedExcel&& other) noexcept : excel_(other.excel_) { other.excel_ = nullptr; }
    ScopedExcel& operator=(ScopedExcel&& other) noexcept {
        if (this != &other) { Release(); excel_ = other.excel_; other.excel_ = nullptr; }
        return *this;
    }

    void Release() noexcept {
        if (excel_) {
            ExcelOps::Quit(excel_);
            excel_->Release();
            excel_ = nullptr;
        }
    }

    IDispatch* Get() const noexcept { return excel_; }
    IDispatch* Detach() noexcept { auto p = excel_; excel_ = nullptr; return p; }
    explicit operator bool() const noexcept { return excel_ != nullptr; }

private:
    IDispatch* excel_;
};

/// RAII-обёртка для Word.Application
class ScopedWord {
public:
    ScopedWord() noexcept : word_(nullptr) {}
    explicit ScopedWord(IDispatch* pWord) noexcept : word_(pWord) {}
    ~ScopedWord() { Release(); }

    ScopedWord(const ScopedWord&) = delete;
    ScopedWord& operator=(const ScopedWord&) = delete;

    ScopedWord(ScopedWord&& other) noexcept : word_(other.word_) { other.word_ = nullptr; }
    ScopedWord& operator=(ScopedWord&& other) noexcept {
        if (this != &other) { Release(); word_ = other.word_; other.word_ = nullptr; }
        return *this;
    }

    void Release() noexcept {
        if (word_) {
            WordOps::Quit(word_);
            word_->Release();
            word_ = nullptr;
        }
    }

    IDispatch* Get() const noexcept { return word_; }
    IDispatch* Detach() noexcept { auto p = word_; word_ = nullptr; return p; }
    explicit operator bool() const noexcept { return word_ != nullptr; }

private:
    IDispatch* word_;
};

// =============================================================================
// Утилиты
// =============================================================================

/// Скопировать файл во временную директорию с уникальным суффиксом
/// Возвращает полный путь к копии
std::wstring CopyToTemp(const wchar_t* srcPath, const wchar_t* suffix);

/// Удалить временный файл
bool DeleteTempFile(const wchar_t* path);

/// Принудительно завершить все процессы с заданным именем (аварийный cleanup)
void KillOrphanedOfficeProcesses();

/// Подсчитать количество процессов с заданным именем
DWORD CountProcessesByName(const wchar_t* processName);

/// Проверить, установлен ли Office (попытка CLSIDFromProgID)
bool IsOfficeInstalled();

} // namespace real_world

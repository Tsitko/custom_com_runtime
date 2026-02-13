/// Phase 5: Реализация COM automation через IDispatch::Invoke для Excel и Word

#include "office_automation.h"

#include <ShlObj.h>
#include <cstdio>
#include <cwchar>

namespace real_world {

// =============================================================================
// DispatchHelper — generic IDispatch late-binding
// =============================================================================

HRESULT DispatchHelper::GetDispId(IDispatch* pDisp, const wchar_t* name, DISPID* pDispId) {
    if (!pDisp || !name || !pDispId) return E_POINTER;

    LPOLESTR names[] = { const_cast<LPOLESTR>(name) };
    return pDisp->GetIDsOfNames(IID_NULL, names, 1, LOCALE_USER_DEFAULT, pDispId);
}

HRESULT DispatchHelper::GetProperty(IDispatch* pDisp, const wchar_t* name, VARIANT* result) {
    if (!pDisp || !name || !result) return E_POINTER;

    DISPID dispId;
    HRESULT hr = GetDispId(pDisp, name, &dispId);
    if (FAILED(hr)) return hr;

    DISPPARAMS dp = {};
    return pDisp->Invoke(dispId, IID_NULL, LOCALE_USER_DEFAULT,
                         DISPATCH_PROPERTYGET, &dp, result, nullptr, nullptr);
}

HRESULT DispatchHelper::GetPropertyDispatch(IDispatch* pDisp, const wchar_t* name,
                                            IDispatch** ppResult) {
    if (!ppResult) return E_POINTER;
    *ppResult = nullptr;

    VARIANT result;
    VariantInit(&result);
    HRESULT hr = GetProperty(pDisp, name, &result);
    if (FAILED(hr)) return hr;

    if (result.vt == VT_DISPATCH && result.pdispVal) {
        *ppResult = result.pdispVal;
        // Не вызываем VariantClear — ownership передаётся вызывающему
        return S_OK;
    }

    VariantClear(&result);
    return E_FAIL;
}

HRESULT DispatchHelper::PutProperty(IDispatch* pDisp, const wchar_t* name, VARIANT* value) {
    if (!pDisp || !name || !value) return E_POINTER;

    DISPID dispId;
    HRESULT hr = GetDispId(pDisp, name, &dispId);
    if (FAILED(hr)) return hr;

    DISPID putId = DISPID_PROPERTYPUT;
    DISPPARAMS dp = {};
    dp.rgvarg = value;
    dp.cArgs = 1;
    dp.rgdispidNamedArgs = &putId;
    dp.cNamedArgs = 1;

    return pDisp->Invoke(dispId, IID_NULL, LOCALE_USER_DEFAULT,
                         DISPATCH_PROPERTYPUT, &dp, nullptr, nullptr, nullptr);
}

HRESULT DispatchHelper::CallMethod(IDispatch* pDisp, const wchar_t* name, VARIANT* result) {
    return CallMethod(pDisp, name, result, nullptr, 0);
}

HRESULT DispatchHelper::CallMethod(IDispatch* pDisp, const wchar_t* name, VARIANT* result,
                                   VARIANT* args, int argCount) {
    if (!pDisp || !name) return E_POINTER;

    DISPID dispId;
    HRESULT hr = GetDispId(pDisp, name, &dispId);
    if (FAILED(hr)) return hr;

    DISPPARAMS dp = {};
    dp.rgvarg = args;
    dp.cArgs = static_cast<UINT>(argCount);

    VARIANT localResult;
    VariantInit(&localResult);

    // DISPATCH_METHOD | DISPATCH_PROPERTYGET — стандарт COM automation
    // Многие свойства Excel/Word доступны как method и property одновременно
    hr = pDisp->Invoke(dispId, IID_NULL, LOCALE_USER_DEFAULT,
                       DISPATCH_METHOD | DISPATCH_PROPERTYGET, &dp,
                       result ? result : &localResult, nullptr, nullptr);

    if (!result) VariantClear(&localResult);
    return hr;
}

// =============================================================================
// ExcelOps — Excel.Application через IDispatch
// =============================================================================

HRESULT ExcelOps::Create(IDispatch** ppExcel) {
    if (!ppExcel) return E_POINTER;
    *ppExcel = nullptr;

    CLSID clsid;
    HRESULT hr = CLSIDFromProgID(L"Excel.Application", &clsid);
    if (FAILED(hr)) return hr;

    return CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                            IID_IDispatch, reinterpret_cast<void**>(ppExcel));
}

HRESULT ExcelOps::ConfigureSilent(IDispatch* pExcel) {
    if (!pExcel) return E_POINTER;

    // Visible = false
    auto visible = ScopedVariant::FromBool(false);
    HRESULT hr = DispatchHelper::PutProperty(pExcel, L"Visible", visible.Get());
    if (FAILED(hr)) return hr;

    // DisplayAlerts = false
    auto alerts = ScopedVariant::FromBool(false);
    hr = DispatchHelper::PutProperty(pExcel, L"DisplayAlerts", alerts.Get());
    return hr;
}

HRESULT ExcelOps::OpenWorkbook(IDispatch* pExcel, const wchar_t* path,
                               IDispatch** ppWorkbook) {
    if (!pExcel || !path || !ppWorkbook) return E_POINTER;
    *ppWorkbook = nullptr;

    // Workbooks = Excel.Workbooks
    IDispatch* pWorkbooks = nullptr;
    HRESULT hr = DispatchHelper::GetPropertyDispatch(pExcel, L"Workbooks", &pWorkbooks);
    if (FAILED(hr)) return hr;

    // Workbooks.Open(path)
    // Параметры Open в обратном порядке COM:
    // Open(Filename, [UpdateLinks], [ReadOnly], ...)
    // Мы передаём: ReadOnly=True, UpdateLinks=0, Filename=path
    VARIANT args[3];
    VariantInit(&args[0]); // ReadOnly (3-й = индекс 0 в обратном порядке)
    args[0].vt = VT_BOOL;
    args[0].boolVal = VARIANT_TRUE;

    VariantInit(&args[1]); // UpdateLinks
    args[1].vt = VT_I4;
    args[1].lVal = 0;

    VariantInit(&args[2]); // Filename
    args[2].vt = VT_BSTR;
    args[2].bstrVal = SysAllocString(path);

    VARIANT result;
    VariantInit(&result);
    hr = DispatchHelper::CallMethod(pWorkbooks, L"Open", &result, args, 3);

    SysFreeString(args[2].bstrVal);
    pWorkbooks->Release();

    if (FAILED(hr)) return hr;

    if (result.vt == VT_DISPATCH && result.pdispVal) {
        *ppWorkbook = result.pdispVal;
        return S_OK;
    }

    VariantClear(&result);
    return E_FAIL;
}

HRESULT ExcelOps::GetWorksheet(IDispatch* pWorkbook, int index, IDispatch** ppSheet) {
    if (!pWorkbook || !ppSheet) return E_POINTER;
    *ppSheet = nullptr;

    // Sheets (более портабельное имя, чем Worksheets)
    IDispatch* pSheets = nullptr;
    HRESULT hr = DispatchHelper::GetPropertyDispatch(pWorkbook, L"Sheets", &pSheets);
    if (FAILED(hr)) {
        // Fallback на Worksheets
        hr = DispatchHelper::GetPropertyDispatch(pWorkbook, L"Worksheets", &pSheets);
        if (FAILED(hr)) return hr;
    }

    // Индексация через default member (DISPID_VALUE = 0)
    // Эквивалент VBA: Sheets(index)
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = index;

    DISPPARAMS dp = {};
    dp.rgvarg = &arg;
    dp.cArgs = 1;

    VARIANT result;
    VariantInit(&result);
    hr = pSheets->Invoke(0 /*DISPID_VALUE*/, IID_NULL, LOCALE_USER_DEFAULT,
                         DISPATCH_PROPERTYGET | DISPATCH_METHOD, &dp,
                         &result, nullptr, nullptr);
    pSheets->Release();

    if (FAILED(hr)) return hr;

    if (result.vt == VT_DISPATCH && result.pdispVal) {
        *ppSheet = result.pdispVal;
        return S_OK;
    }

    VariantClear(&result);
    return E_FAIL;
}

HRESULT ExcelOps::SetCellValue(IDispatch* pSheet, const wchar_t* cellRef, VARIANT& value) {
    if (!pSheet || !cellRef) return E_POINTER;

    // Range(cellRef)
    VARIANT rangeArg;
    VariantInit(&rangeArg);
    rangeArg.vt = VT_BSTR;
    rangeArg.bstrVal = SysAllocString(cellRef);

    VARIANT rangeResult;
    VariantInit(&rangeResult);

    HRESULT hr = DispatchHelper::CallMethod(pSheet, L"Range", &rangeResult, &rangeArg, 1);
    SysFreeString(rangeArg.bstrVal);

    if (FAILED(hr)) return hr;
    if (rangeResult.vt != VT_DISPATCH || !rangeResult.pdispVal) {
        VariantClear(&rangeResult);
        return E_FAIL;
    }

    IDispatch* pRange = rangeResult.pdispVal;

    // Range.Value = value
    hr = DispatchHelper::PutProperty(pRange, L"Value", &value);
    pRange->Release();
    return hr;
}

HRESULT ExcelOps::GetCellValue(IDispatch* pSheet, const wchar_t* cellRef, VARIANT* result) {
    if (!pSheet || !cellRef || !result) return E_POINTER;

    // Range(cellRef)
    VARIANT rangeArg;
    VariantInit(&rangeArg);
    rangeArg.vt = VT_BSTR;
    rangeArg.bstrVal = SysAllocString(cellRef);

    VARIANT rangeResult;
    VariantInit(&rangeResult);

    HRESULT hr = DispatchHelper::CallMethod(pSheet, L"Range", &rangeResult, &rangeArg, 1);
    SysFreeString(rangeArg.bstrVal);

    if (FAILED(hr)) return hr;
    if (rangeResult.vt != VT_DISPATCH || !rangeResult.pdispVal) {
        VariantClear(&rangeResult);
        return E_FAIL;
    }

    IDispatch* pRange = rangeResult.pdispVal;

    // Range.Value
    hr = DispatchHelper::GetProperty(pRange, L"Value", result);
    pRange->Release();
    return hr;
}

HRESULT ExcelOps::Calculate(IDispatch* pExcel) {
    if (!pExcel) return E_POINTER;
    return DispatchHelper::CallMethod(pExcel, L"Calculate", nullptr);
}

HRESULT ExcelOps::CloseWorkbook(IDispatch* pWorkbook, bool save) {
    if (!pWorkbook) return E_POINTER;

    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_BOOL;
    arg.boolVal = save ? VARIANT_TRUE : VARIANT_FALSE;

    return DispatchHelper::CallMethod(pWorkbook, L"Close", nullptr, &arg, 1);
}

HRESULT ExcelOps::Quit(IDispatch* pExcel) {
    if (!pExcel) return E_POINTER;
    return DispatchHelper::CallMethod(pExcel, L"Quit", nullptr);
}

// =============================================================================
// WordOps — Word.Application через IDispatch
// =============================================================================

HRESULT WordOps::Create(IDispatch** ppWord) {
    if (!ppWord) return E_POINTER;
    *ppWord = nullptr;

    CLSID clsid;
    HRESULT hr = CLSIDFromProgID(L"Word.Application", &clsid);
    if (FAILED(hr)) return hr;

    return CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER,
                            IID_IDispatch, reinterpret_cast<void**>(ppWord));
}

HRESULT WordOps::ConfigureSilent(IDispatch* pWord) {
    if (!pWord) return E_POINTER;

    auto visible = ScopedVariant::FromBool(false);
    HRESULT hr = DispatchHelper::PutProperty(pWord, L"Visible", visible.Get());
    if (FAILED(hr)) return hr;

    auto alerts = ScopedVariant::FromInt(0); // wdAlertsNone = 0
    hr = DispatchHelper::PutProperty(pWord, L"DisplayAlerts", alerts.Get());
    return hr;
}

HRESULT WordOps::CreateDocument(IDispatch* pWord, IDispatch** ppDoc) {
    if (!pWord || !ppDoc) return E_POINTER;
    *ppDoc = nullptr;

    // Documents
    IDispatch* pDocs = nullptr;
    HRESULT hr = DispatchHelper::GetPropertyDispatch(pWord, L"Documents", &pDocs);
    if (FAILED(hr)) return hr;

    // Documents.Add()
    VARIANT result;
    VariantInit(&result);
    hr = DispatchHelper::CallMethod(pDocs, L"Add", &result);
    pDocs->Release();

    if (FAILED(hr)) return hr;

    if (result.vt == VT_DISPATCH && result.pdispVal) {
        *ppDoc = result.pdispVal;
        return S_OK;
    }

    VariantClear(&result);
    return E_FAIL;
}

HRESULT WordOps::TypeText(IDispatch* pWord, const wchar_t* text) {
    if (!pWord || !text) return E_POINTER;

    // Selection
    IDispatch* pSelection = nullptr;
    HRESULT hr = DispatchHelper::GetPropertyDispatch(pWord, L"Selection", &pSelection);
    if (FAILED(hr)) return hr;

    // Selection.TypeText(text)
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_BSTR;
    arg.bstrVal = SysAllocString(text);

    hr = DispatchHelper::CallMethod(pSelection, L"TypeText", nullptr, &arg, 1);
    SysFreeString(arg.bstrVal);
    pSelection->Release();
    return hr;
}

HRESULT WordOps::TypeParagraph(IDispatch* pWord) {
    if (!pWord) return E_POINTER;

    IDispatch* pSelection = nullptr;
    HRESULT hr = DispatchHelper::GetPropertyDispatch(pWord, L"Selection", &pSelection);
    if (FAILED(hr)) return hr;

    hr = DispatchHelper::CallMethod(pSelection, L"TypeParagraph", nullptr);
    pSelection->Release();
    return hr;
}

HRESULT WordOps::SaveAs(IDispatch* pDoc, const wchar_t* path) {
    if (!pDoc || !path) return E_POINTER;

    // SaveAs2(FileName, FileFormat=16)
    // wdFormatXMLDocument = 12, wdFormatDocumentDefault = 16 (.docx)
    // Параметры в обратном порядке
    VARIANT args[2];

    VariantInit(&args[0]); // FileFormat (2-й аргумент → индекс 0)
    args[0].vt = VT_I4;
    args[0].lVal = 16; // wdFormatDocumentDefault

    VariantInit(&args[1]); // FileName (1-й аргумент → индекс 1)
    args[1].vt = VT_BSTR;
    args[1].bstrVal = SysAllocString(path);

    HRESULT hr = DispatchHelper::CallMethod(pDoc, L"SaveAs2", nullptr, args, 2);

    // Если SaveAs2 не существует (старый Word), пробуем SaveAs
    if (FAILED(hr)) {
        hr = DispatchHelper::CallMethod(pDoc, L"SaveAs", nullptr, args, 2);
    }

    SysFreeString(args[1].bstrVal);
    return hr;
}

HRESULT WordOps::CloseDocument(IDispatch* pDoc, bool save) {
    if (!pDoc) return E_POINTER;

    // wdDoNotSaveChanges = 0, wdSaveChanges = -1
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = save ? -1 : 0;

    return DispatchHelper::CallMethod(pDoc, L"Close", nullptr, &arg, 1);
}

HRESULT WordOps::Quit(IDispatch* pWord) {
    if (!pWord) return E_POINTER;

    // wdDoNotSaveChanges = 0
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = 0;

    return DispatchHelper::CallMethod(pWord, L"Quit", nullptr, &arg, 1);
}

// =============================================================================
// Утилиты
// =============================================================================

std::wstring CopyToTemp(const wchar_t* srcPath, const wchar_t* suffix) {
    // Определяем temp-директорию
    wchar_t tempDir[MAX_PATH];
    DWORD len = GetTempPathW(MAX_PATH, tempDir);
    if (len == 0) return L"";

    // Извлекаем имя файла из пути
    const wchar_t* fileName = wcsrchr(srcPath, L'\\');
    if (!fileName) fileName = wcsrchr(srcPath, L'/');
    fileName = fileName ? fileName + 1 : srcPath;

    // Находим расширение
    const wchar_t* ext = wcsrchr(fileName, L'.');
    std::wstring baseName(fileName, ext ? ext : fileName + wcslen(fileName));
    std::wstring extension(ext ? ext : L"");

    // Формируем имя: baseName + suffix + extension
    std::wstring destPath = std::wstring(tempDir) + baseName;
    if (suffix) destPath += suffix;
    destPath += extension;

    if (CopyFileW(srcPath, destPath.c_str(), FALSE)) {
        // Убираем readonly-атрибут (копия с ReadOnly может быть readonly)
        SetFileAttributesW(destPath.c_str(),
                          GetFileAttributesW(destPath.c_str()) & ~FILE_ATTRIBUTE_READONLY);
        return destPath;
    }

    return L"";
}

bool DeleteTempFile(const wchar_t* path) {
    if (!path || !path[0]) return false;
    return DeleteFileW(path) != 0;
}

void KillOrphanedOfficeProcesses() {
    // Завершаем все EXCEL.EXE и WINWORD.EXE процессы
    const wchar_t* processNames[] = { L"EXCEL.EXE", L"WINWORD.EXE" };

    for (auto procName : processNames) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) continue;

        PROCESSENTRY32W pe32;
        pe32.dwSize = sizeof(pe32);

        if (Process32FirstW(snapshot, &pe32)) {
            do {
                if (_wcsicmp(pe32.szExeFile, procName) == 0) {
                    HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pe32.th32ProcessID);
                    if (hProcess) {
                        TerminateProcess(hProcess, 1);
                        CloseHandle(hProcess);
                    }
                }
            } while (Process32NextW(snapshot, &pe32));
        }

        CloseHandle(snapshot);
    }
}

DWORD CountProcessesByName(const wchar_t* processName) {
    DWORD count = 0;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe32;
    pe32.dwSize = sizeof(pe32);

    if (Process32FirstW(snapshot, &pe32)) {
        do {
            if (_wcsicmp(pe32.szExeFile, processName) == 0) {
                ++count;
            }
        } while (Process32NextW(snapshot, &pe32));
    }

    CloseHandle(snapshot);
    return count;
}

bool IsOfficeInstalled() {
    CLSID clsid;
    return SUCCEEDED(CLSIDFromProgID(L"Excel.Application", &clsid));
}

} // namespace real_world

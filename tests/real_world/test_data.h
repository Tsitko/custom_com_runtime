#pragma once

/// Phase 5: Test data - paths to XLS files, TestRecord structure, GetTestRecords()

#include <string>
#include <vector>
#include <Windows.h>

namespace real_world {

// =============================================================================
// Path constants to test files
// =============================================================================

/// Determine project root (look for CLAUDE.md going up from EXE)
inline std::wstring GetProjectRoot() {
    // Get path to EXE
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);

    std::wstring dir(exePath);
    // Look up directories until we find CLAUDE.md
    while (!dir.empty()) {
        auto pos = dir.find_last_of(L"\\/");
        if (pos == std::wstring::npos) break;
        dir = dir.substr(0, pos);

        std::wstring marker = dir + L"\\CLAUDE.md";
        DWORD attrs = GetFileAttributesW(marker.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            return dir;
        }
    }

    // Fallback: current working directory
    wchar_t cwd[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    return std::wstring(cwd);
}

/// Path to forma2_en.XLS (translated version, 10KB)
inline std::wstring GetForma2Path() {
    return GetProjectRoot() + L"\\real_data_test\\forma2_en.XLS";
}

/// Path to otchet-fin-rezult-obrazec_en.xls (translated version, 14KB)
inline std::wstring GetOtchetPath() {
    return GetProjectRoot() + L"\\real_data_test\\otchet-fin-rezult-obrazec_en.xls";
}

// =============================================================================
// Test records - data for filling cells
// =============================================================================

/// Single input record: cell + numeric value
struct CellInput {
    const wchar_t* cell;    ///< Cell address, e.g., "B5"
    double value;           ///< Value to input
};

/// Single output record: cell with formula (result for verification)
struct CellOutput {
    const wchar_t* cell;    ///< Cell address with formula, e.g., "D10"
};

/// Test data set for single run
struct TestRecord {
    const wchar_t* name;                ///< Set name
    std::vector<CellInput> inputs;      ///< Cells to fill
    std::vector<CellOutput> outputs;    ///< Cells with formulas to read
};

/// Get 4 test data sets for concurrent tests
/// Data selected for typical financial calculations
inline std::vector<TestRecord> GetTestRecords() {
    return {
        {
            L"Set 1 — Basic",
            {{L"B3", 1000.0}, {L"B4", 2000.0}, {L"B5", 500.0}},
            {{L"B6"}}
        },
        {
            L"Set 2 — Increased",
            {{L"B3", 5000.0}, {L"B4", 3000.0}, {L"B5", 1500.0}},
            {{L"B6"}}
        },
        {
            L"Set 3 — Minimal",
            {{L"B3", 100.0}, {L"B4", 200.0}, {L"B5", 50.0}},
            {{L"B6"}}
        },
        {
            L"Set 4 — Large numbers",
            {{L"B3", 50000.0}, {L"B4", 30000.0}, {L"B5", 15000.0}},
            {{L"B6"}}
        }
    };
}

/// Pipeline processing result (Excel → Word)
struct PipelineResult {
    bool success = false;
    std::wstring docxPath;              ///< Path to generated .docx
    std::vector<double> formulaValues;  ///< Formula values from Excel
    double excelTimeMs = 0.0;           ///< Excel working time (ms)
    double wordTimeMs = 0.0;            ///< Word working time (ms)
    double totalTimeMs = 0.0;           ///< Total time (ms)
    HRESULT lastError = S_OK;           ///< Last error
};

} // namespace real_world

#pragma once

#include <Unknwn.h>
#include <chrono>
#include <cstdint>
#include <atomic>

namespace custom {

/// Метаданные объекта в пуле
struct ObjectMetadata {
    IUnknown* obj = nullptr;                    ///< COM-объект
    uint64_t objectId = 0;                      ///< Уникальный ID объекта
    std::chrono::steady_clock::time_point createdAt;     ///< Время создания
    std::chrono::steady_clock::time_point lastAccessAt;  ///< Время последнего доступа
    std::chrono::steady_clock::time_point callStartedAt; ///< Начало текущего вызова (для hung detection)
    uint64_t callCount = 0;                     ///< Количество вызовов
    bool markedForRecycle = false;              ///< Помечен для утилизации
};

} // namespace custom

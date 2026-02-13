#pragma once

#include <functional>
#include <Unknwn.h>

namespace custom {

/// Тип compensation handler — вызывается при ошибке в Execute()
/// @param hr — HRESULT ошибки из пользовательской функции
using CompensationHandler = std::function<void(HRESULT)>;

} // namespace custom

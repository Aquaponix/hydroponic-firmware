#pragma once
#include <stddef.h>

namespace dosing_diagnostics {
enum class Status { NotDiagnostic, Invalid, OutsideTrainingRange, Ok };
Status predict(const char* command, float& after);
bool formatResponse(const char* command, char* response, size_t capacity, int& length);
}

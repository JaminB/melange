#pragma once
#include <string>

namespace melange::launcher::phone {
// Appends to <dir>\phone.log (SetLogDir first; before that, nowhere). Never given secrets or pairing links; launch
// tokens are masked anyway. Thread-safe.
void SetLogDir(const std::wstring& dir);
void Log(const std::string& line);
}  // namespace melange::launcher::phone

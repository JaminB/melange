#pragma once
// Reading the array part of a Lua table without one API call per element (Lua 5.4.7 internals, one translation unit).
#include <cstddef>

#include "lua.h"

namespace melange::sandbox {
// Copies the leading numeric elements t[1..k] of the table at stack index `idx` (k <= n) into out[], straight from its
// array part, and returns k. Integers become doubles. It stops at the first element that is not a plain number (or past
// the array part), so the caller reads the rest, and reports any error, through the API. 0 for anything but a table.
size_t FastNumberPrefix(lua_State* L, int idx, size_t n, double* out);
}  // namespace melange::sandbox

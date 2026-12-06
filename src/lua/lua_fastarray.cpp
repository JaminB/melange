// The only place that includes Lua's internal headers: kept in its own translation unit so their macros stay out of the
// rest of the sandbox. The Lua version is pinned in CMakeLists.txt (v5.4.7); the static_assert below guards a bump.
#include "lua/lua_fastarray.h"

#include <algorithm>

#include "lobject.h"

static_assert(LUA_VERSION_NUM == 504, "lua_fastarray.cpp reads the Lua 5.4 Table layout: review it for a new Lua version");

namespace melange::sandbox {
size_t FastNumberPrefix(lua_State* L, int idx, size_t n, double* out) {
    if (lua_type(L, idx) != LUA_TTABLE) return 0;
    const Table* t = static_cast<const Table*>(lua_topointer(L, idx));
    if (!t || !t->array) return 0;
    // alimit never exceeds the real size of the array part, so every index below it is a valid slot.
    const size_t lim = std::min<size_t>(n, t->alimit);
    const TValue* a = t->array;
    size_t i = 0;
    for (; i < lim; ++i) {
        const TValue* o = &a[i];
        if (ttisfloat(o)) out[i] = fltvalue(o);
        else if (ttisinteger(o)) out[i] = static_cast<double>(ivalue(o));
        else break;
    }
    return i;
}
}  // namespace melange::sandbox

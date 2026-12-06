# sandbox_selftest additions for wum.web.tool (Melange 0.18): the binding and the registry are real, Oasis is faked
# (tests/sandbox_fakes_mcp.inc). The registry itself (src/mcp/registry.cpp) is linked for every case; tests/mcp_selftest.cpp
# covers it without any Lua.
target_sources(sandbox_selftest PRIVATE src/lua/wum_web.cpp)

# sandbox_selftest additions for wum.ai (Melange 0.18): the binding is real, the host (src/ai/ai.cpp) is faked
# (tests/sandbox_fakes_ai.inc). The host's pure logic is covered by ai_selftest.
target_sources(sandbox_selftest PRIVATE src/lua/wum_ai.cpp)

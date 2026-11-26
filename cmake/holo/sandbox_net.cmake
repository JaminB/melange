# sandbox_selftest additions for wum.net (Melange 0.18.0): the binding is real, netfeed's host is faked
# (tests/sandbox_fakes_net.inc).
target_sources(sandbox_selftest PRIVATE src/lua/wum_net.cpp)

# sandbox_selftest additions for wum.net (Melange 0.18.0): the binding is real, netfeed's host is faked
# (tests/sandbox_fakes_net.inc) over the real engine and decoders with a fake transport.
target_sources(sandbox_selftest PRIVATE src/lua/wum_net.cpp src/netfeed/engine.cpp src/netfeed/decode.cpp src/tools/hash.cpp)
target_link_libraries(sandbox_selftest PRIVATE bcrypt)

# sandbox_selftest additions for wum.game.turn/ui and the melange.turn/ui events (owner: C1). Fakes go in
# tests/sandbox_fakes_game.inc.
# Melange 0.21: wum.game.nav's Lua face; nav::Get is faked in tests/sandbox_fakes_game.inc.
target_sources(sandbox_selftest PRIVATE src/lua/wum_game_nav.cpp)
# Melange 0.21 (core-reads): the world reads' Lua face and their pure half; the engine half is faked in
# tests/sandbox_fakes_reads.inc.
target_sources(sandbox_selftest PRIVATE src/lua/wum_game_reads.cpp src/game/state/reads_logic.cpp)

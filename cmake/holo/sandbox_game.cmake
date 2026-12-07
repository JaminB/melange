# sandbox_selftest additions for wum.game.turn/ui and the melange.turn/ui events (owner: C1). Fakes go in
# tests/sandbox_fakes_game.inc.
# Melange 0.21: wum.game.nav's Lua face; nav::Get is faked in tests/sandbox_fakes_game.inc.
target_sources(sandbox_selftest PRIVATE src/lua/wum_game_nav.cpp)

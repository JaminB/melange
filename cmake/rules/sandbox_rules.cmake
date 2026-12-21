# sandbox_selftest additions for wum.rules, wum.config.getFor/setFor (Melange 0.18, ld-07). The Rules code itself is real
# (document, registry, draft file, presets, report); the game side (the live registry, the draft's holder, the lobby, the
# frozen document) is faked in tests/sandbox_fakes_rules.inc.
target_sources(sandbox_selftest PRIVATE src/lua/wum_rules.cpp src/lua/wum_rules_start.cpp src/rules/doc.cpp src/rules/fields.cpp src/rules/registry.cpp
    src/rules/draft.cpp src/rules/presets.cpp src/rules/report.cpp src/rules/teams_plan.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/hash.cpp)
target_link_libraries(sandbox_selftest PRIVATE melange_xom bcrypt)

cmake_minimum_required(VERSION 3.25)
project(Melange VERSION 0.20.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Melange must be built for 32-bit x86 (WormsMayhem.exe is a 32-bit process). Use build.ps1.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT so the .asi has no runtime DLL dependencies on players' machines.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
set(SAFETYHOOK_FETCH_ZYDIS ON CACHE BOOL "" FORCE)
set(SAFETYHOOK_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG v0.7.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(safetyhook)

# Dear ImGui has no CMakeLists; the bogus SOURCE_SUBDIR stops FetchContent from add_subdirectory()-ing it.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.92.9b
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(imgui)
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl2.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
target_link_libraries(imgui PUBLIC opengl32)

FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 3.1.2
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(miniz)

# Header-only stb_image for PNG loading.
FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/2c980bb59875b0d32144a71867fbdebb2f77cd20.tar.gz)
FetchContent_MakeAvailable(stb)

# Header-only minimp3 (CC0) for wum.audio.voice: decodes the MPEG samples of the game's speech banks (Melange 0.17).
FetchContent_Declare(minimp3
    URL https://github.com/lieff/minimp3/archive/142823796ab8efa55e1bf11406028f3be77ecceb.tar.gz
    URL_HASH SHA256=266aceab9143e80e06a3a5312bde60636b1252ce2c36cb07ae457305ddca8f6b
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(minimp3)

# Lua 5.4.7 for the Sandbox VM, compiled as C++ so that lua_error throws and destructors in bindings run.
FetchContent_Declare(lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG v5.4.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(lua)
file(GLOB LUA_SOURCES ${lua_SOURCE_DIR}/*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac|onelua)\\.c$")
set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(lua54 STATIC ${LUA_SOURCES})
# Upstream lua.hpp wraps the headers in extern "C", which does not match a C++ build of Lua.
file(WRITE ${CMAKE_BINARY_DIR}/lua-include/lua.hpp
    "#pragma once\n#include \"lua.h\"\n#include \"lualib.h\"\n#include \"lauxlib.h\"\n")
target_include_directories(lua54 PUBLIC ${lua_SOURCE_DIR} ${CMAKE_BINARY_DIR}/lua-include)
target_compile_options(lua54 PRIVATE /TP /EHsc /W1 /wd4244 /wd4267 /wd4334)

# civetweb (MIT) for the Oasis server: C, x86, no TLS, no CGI/Lua/Duktape, no file serving (NO_FILES). The patch makes the
# parser reject obs-fold and oversized header sets and the WebSocket reader reject unmasked or oversized frames.
FetchContent_Declare(civetweb
    URL https://github.com/civetweb/civetweb/archive/refs/tags/v1.16.tar.gz
    URL_HASH SHA256=f0e471c1bf4e7804a6cfb41ea9d13e7d623b2bcc7bc1e2a4dd54951a24d60285
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PATCH_COMMAND ${CMAKE_COMMAND} -DSRC=<SOURCE_DIR> -P ${CMAKE_SOURCE_DIR}/cmake/civetweb_patch.cmake
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(civetweb)
add_library(civetweb STATIC ${civetweb_SOURCE_DIR}/src/civetweb.c)
target_include_directories(civetweb PUBLIC ${civetweb_SOURCE_DIR}/include)
target_compile_definitions(civetweb PRIVATE NO_SSL USE_WEBSOCKET NO_CGI NO_FILES NO_THREAD_NAME NO_CACHING
    MG_MAX_UNANSWERED_PING=1 MG_OASIS_MAX_FRAME=1048576 _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)
target_compile_options(civetweb PRIVATE /W0)
target_link_libraries(civetweb PUBLIC ws2_32)

# The Oasis server core (no game dependency). Users also link src/tools/json_read.cpp and src/core/log.cpp.
add_library(oasis_core STATIC
    src/oasis/core/server.cpp src/oasis/core/router.cpp src/oasis/core/http.cpp src/oasis/core/ws.cpp
    src/oasis/core/queue.cpp src/oasis/core/files_zip.cpp src/oasis/core/files_dir.cpp)
target_include_directories(oasis_core PUBLIC src src/sdk)
target_compile_definitions(oasis_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_core PRIVATE /W4 /utf-8 /permissive- /Zi)
target_link_libraries(oasis_core PUBLIC civetweb miniz ws2_32)

# The web bundle: scripts/web/build.ps1 (tsc + esbuild from tools\) into a deterministic zip, embedded as RCDATA.
# Without the toolchain (scripts\web\fetch.ps1) or with -DMELANGE_WEB=OFF, a placeholder page is embedded.
option(MELANGE_WEB "Build the Oasis web app into melange.asi" ON)
add_executable(oasis_pack src/oasis/pack/main.cpp)
target_compile_options(oasis_pack PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(oasis_pack PRIVATE miniz)
set(OASIS_WEB_ZIP ${CMAKE_BINARY_DIR}/oasis-web.zip)
set(OASIS_WEB_READY ${MELANGE_WEB})
foreach(f tools/node/node.exe tools/esbuild/esbuild.exe web/node_modules/typescript/package.json web/node_modules/preact/package.json)
    if(NOT EXISTS ${CMAKE_SOURCE_DIR}/${f})
        set(OASIS_WEB_READY OFF)
    endif()
endforeach()
if(OASIS_WEB_READY)
    file(GLOB_RECURSE OASIS_WEB_SOURCES CONFIGURE_DEPENDS web/src/* web/public/*)
    add_custom_command(OUTPUT ${OASIS_WEB_ZIP}
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/scripts/web/build.ps1
                -Out ${CMAKE_BINARY_DIR}/web-dist
        COMMAND oasis_pack ${CMAKE_BINARY_DIR}/web-dist ${OASIS_WEB_ZIP}
        DEPENDS oasis_pack ${OASIS_WEB_SOURCES} ${CMAKE_SOURCE_DIR}/web/web.lock.json ${CMAKE_SOURCE_DIR}/web/tsconfig.json
                ${CMAKE_SOURCE_DIR}/scripts/web/build.ps1 ${CMAKE_SOURCE_DIR}/THIRD_PARTY.md
        COMMENT "Building the Oasis web app" VERBATIM)
else()
    message(STATUS "Oasis web app: toolchain not fetched or MELANGE_WEB=OFF, embedding the placeholder page")
    add_custom_command(OUTPUT ${OASIS_WEB_ZIP}
        COMMAND oasis_pack ${CMAKE_SOURCE_DIR}/web/placeholder ${OASIS_WEB_ZIP}
        DEPENDS oasis_pack ${CMAKE_SOURCE_DIR}/web/placeholder/index.html ${CMAKE_SOURCE_DIR}/web/placeholder/build.txt
        COMMENT "Packing the Oasis placeholder page" VERBATIM)
endif()
add_custom_target(oasis_web DEPENDS ${OASIS_WEB_ZIP})
set(OASIS_WEB_BUNDLED ${OASIS_WEB_READY} CACHE INTERNAL "The web app, not the placeholder, is embedded")
file(TO_NATIVE_PATH ${OASIS_WEB_ZIP} OASIS_WEB_ZIP_NATIVE)
string(REPLACE "\\" "\\\\" OASIS_WEB_ZIP_RC "${OASIS_WEB_ZIP_NATIVE}")
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/generated/oasis_web.rc CONTENT "OASIS_WEB RCDATA \"${OASIS_WEB_ZIP_RC}\"\n")
set_source_files_properties(${CMAKE_BINARY_DIR}/generated/oasis_web.rc PROPERTIES OBJECT_DEPENDS ${OASIS_WEB_ZIP})

# The Erg level service (scene load/build over src/xom, the project store, the registry bank), shared by the plugin's
# Oasis, Melange.exe, xomtool and the self-tests.
set(ERG_SERVICE_SOURCES
    src/erg/scene.cpp src/erg/patch.cpp src/erg/names.cpp src/erg/jsonio.cpp src/erg/xomutil.cpp src/erg/load.cpp
    src/erg/build.cpp src/erg/bank.cpp src/erg/install.cpp src/erg/project.cpp src/erg/service.cpp src/erg/pack.cpp src/erg/luagen.cpp src/erg/voxels.cpp src/erg/objects.cpp src/erg/hmp.cpp
    src/erg/preview.cpp src/erg/stamp.cpp src/levels/manifest.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp
    src/core/log.cpp)

# Every .cpp under src/ is compiled into the plugin.
file(GLOB_RECURSE MELANGE_SOURCES CONFIGURE_DEPENDS src/*.cpp)
list(FILTER MELANGE_SOURCES EXCLUDE REGEX "/src/xom/")
list(FILTER MELANGE_SOURCES EXCLUDE REGEX "/src/oasis/(core|pack|standalone)/")
list(FILTER MELANGE_SOURCES EXCLUDE REGEX "/src/launcher/")
list(FILTER MELANGE_SOURCES EXCLUDE REGEX "/src/import/")

# Optional out-of-tree modules (<dir>/modules/*.cpp), e.g. build.ps1 -PrivateDir <dir>.
set(MELANGE_PRIVATE_DIR "" CACHE PATH "Optional folder with extra modules (modules/*.cpp)")
if(MELANGE_PRIVATE_DIR)
    file(GLOB_RECURSE MELANGE_PRIVATE_SOURCES CONFIGURE_DEPENDS ${MELANGE_PRIVATE_DIR}/modules/*.cpp)
    list(FILTER MELANGE_PRIVATE_SOURCES EXCLUDE REGEX "/overlay_tests/")
    list(APPEND MELANGE_SOURCES ${MELANGE_PRIVATE_SOURCES})
endif()
# The release's built-in Spotify app (wum.spotify, Melange 0.14): its Client ID, compiled into spotify.cpp through
# generated/spotify_builtin_id.h. Empty = none (dev builds, forks). build.ps1 -SpotifyClientId or env
# MELANGE_SPOTIFY_CLIENT_ID; the release workflow passes the repository variable SPOTIFY_CLIENT_ID. Not a secret.
set(MELANGE_SPOTIFY_CLIENT_ID "" CACHE STRING "Built-in Spotify Client ID (32 letters/digits); empty = none")
string(LENGTH "${MELANGE_SPOTIFY_CLIENT_ID}" _spl)
if(NOT _spl EQUAL 0 AND (NOT _spl EQUAL 32 OR NOT MELANGE_SPOTIFY_CLIENT_ID MATCHES "^[0-9A-Za-z]+$"))
    message(FATAL_ERROR "MELANGE_SPOTIFY_CLIENT_ID must be 32 letters and digits")
endif()
configure_file(src/spotify/builtin_id.h.in ${CMAKE_BINARY_DIR}/generated/spotify_builtin_id.h @ONLY)
add_subdirectory(src/xom EXCLUDE_FROM_ALL)
configure_file(src/core/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

add_library(melange SHARED ${MELANGE_SOURCES} src/core/version.rc res/theme.rc ${CMAKE_BINARY_DIR}/generated/oasis_web.rc)
set_source_files_properties(res/theme.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/web/public/app/fonts/LilitaOne-Regular.ttf)
add_dependencies(melange oasis_web)
set_target_properties(melange PROPERTIES SUFFIX ".asi" PREFIX "")
# src/sdk is on the include path so public headers include as "melange/<name>.h".
target_include_directories(melange PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated ${stb_SOURCE_DIR} ${minimp3_SOURCE_DIR})
target_compile_definitions(melange PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
# A build with the private modules (build.ps1 -PrivateDir) is a test build: wum.ai reads [AI] DevApiBase only there.
if(MELANGE_PRIVATE_DIR)
    target_compile_definitions(melange PRIVATE MELANGE_PRIVATE_BUILD=1)
endif()
target_compile_options(melange PRIVATE /W4 /utf-8 /permissive- /Zi /wd4100)
target_link_options(melange PRIVATE /DEBUG /OPT:REF /OPT:ICF /SAFESEH:NO)
# wintrust/crypt32: the media helper's Authenticode check; advapi32/userenv: its Low-integrity token and environment.
target_link_libraries(melange PRIVATE safetyhook::safetyhook dbghelp bcrypt ws2_32 shell32 winmm winhttp imgui miniz lua54
    oasis_core melange_xom wintrust crypt32 advapi32 userenv)

# Oasis core without the game: HTTP/WS corpus against a live server on 127.0.0.1, protocol and queue cases.
add_executable(oasis_core_selftest tests/oasis_core_selftest.cpp src/oasis/auth.cpp src/oasis/webpanels.cpp
    src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(oasis_core_selftest PRIVATE src src/sdk)
target_compile_definitions(oasis_core_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_core_selftest PRIVATE /W4 /utf-8 /permissive- /Zi)
target_link_options(oasis_core_selftest PRIVATE /DEBUG)
target_link_libraries(oasis_core_selftest PRIVATE oasis_core bcrypt)

# A: the full Auth (token, per-port cookie, Host/Origin, the failure rate limiter), driven directly with
# synthetic Request/Response values -- no live server needed.
add_executable(oasis_auth_selftest tests/oasis_auth_selftest.cpp src/oasis/auth.cpp src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(oasis_auth_selftest PRIVATE src src/sdk)
target_compile_definitions(oasis_auth_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_auth_selftest PRIVATE /W4 /utf-8 /permissive- /Zi)
target_link_libraries(oasis_auth_selftest PRIVATE oasis_core bcrypt)

# The 32-worm storage layer (src/teams/w32) as the offline self-tests link it: w32_state.cpp, whose ForTestsForce sets the
# mode. Self-tests that walk Slots() (sim API, game state, Wormsign) take it from here, so one line repoints them all.
set(W32_TEST_SOURCES src/teams/w32/w32_state.cpp)

# Game-state readers without the game: fake containers, descriptors, RTTI and task table; JSON and Oasis parameters.
add_executable(gamestate_selftest tests/gamestate_selftest.cpp tests/gamestate_v020_reader.cpp src/game/state/gamestate_logic.cpp src/game/state/reads_logic.cpp
    src/game/state/gamestate_json.cpp src/tools/json_read.cpp ${W32_TEST_SOURCES})
target_include_directories(gamestate_selftest PRIVATE src src/sdk)
target_compile_definitions(gamestate_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(gamestate_selftest PRIVATE /W4 /utf-8 /permissive-)

# Oasis panel RPCs without the game: the Melange.ini editor (ini.get/ini.set) and the lua.* parameter rules.
add_executable(oasis_rpc_selftest tests/oasis_rpc_selftest.cpp src/oasis/rpc/ini.cpp src/oasis/rpc/ini_edit.cpp
    src/core/config.cpp src/core/config_schema.cpp src/core/log.cpp src/core/secrets.cpp src/tools/json_read.cpp)
target_include_directories(oasis_rpc_selftest PRIVATE src src/sdk)
target_compile_definitions(oasis_rpc_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_rpc_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(oasis_rpc_selftest PRIVATE oasis_core crypt32)

# melange::secrets without the game: the DPAPI round trip, the secret-key predicate, the redactor and the log sink.
add_executable(secrets_selftest tests/secrets_selftest.cpp src/core/secrets.cpp src/core/log.cpp)
target_include_directories(secrets_selftest PRIVATE src src/sdk)
target_compile_definitions(secrets_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(secrets_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(secrets_selftest PRIVATE crypt32)

# Offline self-test for the standalone-only file logic (ini editing, mods.list/setEnabled, wormsign.library): no
# game, no server.
add_executable(oasis_standalone_selftest
    tests/oasis_standalone_selftest.cpp
    src/oasis/standalone/ini_edit.cpp src/oasis/standalone/mods_provider.cpp src/oasis/standalone/json_write.cpp
    src/oasis/standalone/wormsign_provider.cpp src/wormsign/format.cpp src/wormsign/records.cpp src/store/compat.cpp
    src/oasis/standalone/lua_check.cpp src/oasis/standalone/water_sim.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(oasis_standalone_selftest PRIVATE src src/sdk)
target_compile_definitions(oasis_standalone_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_standalone_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(oasis_standalone_selftest PRIVATE miniz lua50_ref)

# Melange.exe's setup logic without a window: detection, validation, loader identity, the install engine, plugin
# settings. Shared by the launcher and its self-test.
set(LAUNCHER_CORE_SOURCES
    src/launcher/util.cpp src/launcher/settings.cpp src/launcher/plugin_settings.cpp src/launcher/recommended.cpp
    src/launcher/setup/vdf.cpp src/launcher/setup/detect.cpp src/launcher/setup/exe_check.cpp src/launcher/setup/dll_id.cpp
    src/launcher/setup/running.cpp src/launcher/setup/ini_merge.cpp src/launcher/setup/engine.cpp src/launcher/setup/vanilla.cpp
    src/launcher/updater.cpp src/launcher/setup/laa.cpp src/core/pe_laa.cpp
    src/update/release.cpp
    src/oasis/standalone/game_lock.cpp src/oasis/rpc/ini_edit.cpp)
# Stand-ins for third-party DLLs and melange.asi builds: read from disk by the self-test, never loaded.
foreach(fx reshade microsoft)
    add_library(fake_dinput8_${fx} SHARED tests/fixtures/launcher/fake_dll.c tests/fixtures/launcher/fake_${fx}.rc)
endforeach()
add_library(fake_dinput8_other SHARED tests/fixtures/launcher/fake_dll.c)
foreach(v 0_4_0 0_3_1 9_0_0)
    add_library(fake_asi_${v} SHARED tests/fixtures/launcher/fake_dll.c tests/fixtures/launcher/fake_asi_${v}.rc)
endforeach()
add_executable(launcher_selftest tests/launcher_selftest.cpp ${LAUNCHER_CORE_SOURCES}
    src/mods/spice.cpp src/mods/spice_ai.cpp src/levels/live_policy.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp res/stock.rc)
add_dependencies(launcher_selftest fake_dinput8_reshade fake_dinput8_microsoft fake_dinput8_other fake_asi_0_4_0 fake_asi_0_3_1 fake_asi_9_0_0)
target_include_directories(launcher_selftest PRIVATE src src/sdk)
target_compile_definitions(launcher_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(launcher_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(launcher_selftest PRIVATE melange_store bcrypt version shell32 ole32 wintrust crypt32)
add_dependencies(launcher_selftest melange_launcher)   # run beside planted DLLs

# The Store engine without the game: index, downloads, installs, the store.* methods. The plugin compiles the same
# sources through its glob, with store/game_host.cpp as the host; Melange.exe brings its own host.
add_library(melange_store STATIC src/store/engine.cpp src/store/store_rpc.cpp src/store/index.cpp src/store/install.cpp src/store/compat.cpp
    src/store/fetch.cpp src/store/zipcheck.cpp src/levels/hidden.cpp)
target_include_directories(melange_store PUBLIC src src/sdk)
target_compile_definitions(melange_store PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(melange_store PRIVATE /W4 /utf-8 /permissive- /Zi)
target_link_libraries(melange_store PUBLIC oasis_core miniz winhttp)

# The local content importer (Melange.exe only): recipes, the verified zip, generated map packs. Its users also link
# the Erg service sources it needs (names, luagen, xomutil, manifest).
add_library(melange_import STATIC src/import/recipe.cpp src/import/archive.cpp src/import/w4reader.cpp src/import/plan.cpp
    src/import/generate.cpp src/import/preview.cpp src/import/state.cpp src/import/place.cpp src/import/importer.cpp
    src/levels/roots.cpp)
target_include_directories(melange_import PUBLIC src src/sdk PRIVATE ${stb_SOURCE_DIR})
target_compile_definitions(melange_import PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(melange_import PRIVATE /W4 /utf-8 /permissive- /Zi)
target_link_libraries(melange_import PUBLIC melange_store melange_xom)

# The log export without the game (selection, redaction, the zip, system.json from disk): Melange.exe's
# launcher.exportLogs and its self-test. The plugin compiles the same sources through its glob. Its users also link
# json_read, hash, log, wormsign/format and miniz.
set(LOG_EXPORT_CORE_SOURCES
    src/tools/log_export_core.cpp src/tools/sysinfo_core.cpp src/core/pe_laa.cpp src/tools/redact.cpp src/wormsign/export_redacted.cpp)

# The local Oasis client (Melange.exe --mcp and --phone), and the phone helper's parts that the self-test drives.
set(OASISLINK_SOURCES src/launcher/oasislink/ws_client.cpp src/launcher/oasislink/link.cpp)
set(PHONE_SOURCES src/launcher/phone/log.cpp src/launcher/phone/crypto.cpp src/launcher/phone/channel.cpp src/launcher/phone/store.cpp
    src/launcher/phone/puzzles.cpp src/launcher/phone/brain.cpp src/launcher/phone/game.cpp src/launcher/phone/relay.cpp
    src/launcher/phone/helper.cpp src/launcher/phone/phone_link.cpp src/launcher/phone/video_share.cpp src/launcher/phone/social.cpp src/launcher/phone/social_chat.cpp src/launcher/phone/social_ai.cpp src/launcher/phone/social_mail.cpp src/launcher/phone/third_party/qrcodegen.cpp src/launcher/phone/power.cpp
    src/launcher/phone/social_local.cpp src/launcher/phone/pc_game.cpp src/launcher/play.cpp src/launcher/setup/running.cpp
    src/oasis/standalone/game_lock.cpp)

# Melange.exe: the desktop app. The standalone Oasis server plus setup, plugins and the Store, shown in WebView2.
include(cmake/webview2.cmake)
add_executable(melange_launcher WIN32
    src/launcher/main.cpp src/launcher/app.cpp src/launcher/window.cpp src/launcher/store_host.cpp src/launcher/autobuild.cpp
    src/launcher/rpc_setup.cpp src/launcher/rpc_launcher.cpp src/launcher/rpc_plugins.cpp src/launcher/rpc_import.cpp src/launcher/rpc_display.cpp src/launcher/rpc_laa.cpp src/launcher/rpc_ai.cpp src/ai/backend_claude.cpp src/launcher/update_host.cpp src/launcher/launch.cpp
    src/launcher/mcp/main_mcp.cpp src/launcher/mcp/jsonrpc.cpp src/launcher/mcp/bridge.cpp
    ${OASISLINK_SOURCES} ${PHONE_SOURCES} src/launcher/phone/control.cpp src/launcher/phone/main_phone.cpp src/launcher/rpc_phone.cpp
    ${LAUNCHER_CORE_SOURCES}
    src/oasis/standalone/register.cpp src/core/secrets.cpp src/oasis/standalone/ini_edit.cpp src/oasis/standalone/mods_provider.cpp
    src/oasis/standalone/json_write.cpp src/oasis/standalone/wormsign_provider.cpp src/oasis/standalone/level_provider.cpp
    src/oasis/standalone/lua_check.cpp src/oasis/standalone/water_sim.cpp src/oasis/rpc/erg_assets.cpp src/assets/crcsafe_math.cpp src/assets/crcsafe_file.cpp src/oasis/auth.cpp src/oasis/webpanels.cpp
    ${ERG_SERVICE_SOURCES} src/wormsign/format.cpp src/wormsign/records.cpp ${LOG_EXPORT_CORE_SOURCES}
    res/launcher.rc res/stock.rc ${CMAKE_BINARY_DIR}/generated/oasis_web.rc)
add_dependencies(melange_launcher oasis_web)
# PDB_NAME: melange.asi already writes Melange.pdb here (Windows paths ignore case).
set_target_properties(melange_launcher PROPERTIES OUTPUT_NAME "Melange" PDB_NAME "Melange.exe")
set_source_files_properties(res/launcher.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/res/melange.ico;${CMAKE_SOURCE_DIR}/res/Melange.manifest")
set_source_files_properties(res/stock.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/res/wum-1077-stock.tsv)
target_include_directories(melange_launcher PRIVATE src src/sdk res ${CMAKE_BINARY_DIR}/generated ${stb_SOURCE_DIR})
target_compile_definitions(melange_launcher PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(melange_launcher PRIVATE /W4 /utf-8 /permissive- /Zi)
# 0x800, LOAD_LIBRARY_SEARCH_SYSTEM32: the DLLs it is linked to are never taken from the game folder (main.cpp has the rest).
target_link_options(melange_launcher PRIVATE /DEBUG /MANIFEST:NO /DEPENDENTLOADFLAG:0x800)
# lua50_ref (below): the level-script syntax check of Melange.exe's level service (oasis/standalone/lua_check.cpp).
target_link_libraries(melange_launcher PRIVATE oasis_core melange_store melange_import melange_xom webview2_loader bcrypt version shlwapi ole32 shell32
    comctl32 dwmapi winhttp wintrust crypt32 lua50_ref advapi32)
# The stand-in game window of the phone's live video tests (web/phone/test).
add_executable(phone_test_window EXCLUDE_FROM_ALL tests/phone_test_window.cpp)
target_compile_definitions(phone_test_window PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(phone_test_window PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(phone_test_window PRIVATE user32 gdi32)

# The phone companion (Melange.exe --phone): the addresses built into it, and the puzzle pack embedded when it is there.
# web/phone/config.json is the one place the addresses are written; -DMELANGE_PHONE_APP_URL / _RELAY_URL override it.
set(MELANGE_PHONE_APP_URL "" CACHE STRING "The phone web app's address (empty: web/phone/config.json)")
set(MELANGE_PHONE_RELAY_URL "" CACHE STRING "The phone relay's address (empty: web/phone/config.json)")
set(PHONE_CONFIG ${CMAKE_SOURCE_DIR}/web/phone/config.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PHONE_CONFIG})
file(READ ${PHONE_CONFIG} PHONE_CONFIG_JSON)
foreach(pair "APP:appUrl" "RELAY:relayUrl")
    string(REPLACE ":" ";" pair ${pair})
    list(GET pair 0 name)
    list(GET pair 1 key)
    if(MELANGE_PHONE_${name}_URL)
        set(PHONE_${name}_URL ${MELANGE_PHONE_${name}_URL})
    else()
        string(JSON PHONE_${name}_URL GET "${PHONE_CONFIG_JSON}" ${key})
    endif()
endforeach()
target_compile_definitions(melange_launcher PRIVATE MELANGE_PHONE_APP_URL="${PHONE_APP_URL}" MELANGE_PHONE_RELAY_URL="${PHONE_RELAY_URL}")
# Never on in a shipped build: it lets the full-turn test point the helper at a relay, app and data folder of its own.
option(MELANGE_PHONE_TEST_HOOKS "Test builds only: Melange.exe --phone takes its addresses and data folder from the environment" OFF)
if(MELANGE_PHONE_TEST_HOOKS)
    target_compile_definitions(melange_launcher PRIVATE MELANGE_PHONE_TEST_HOOKS)
endif()
# The phone's direct connection and live video (docs/phone-protocol.md sections 8 and 9). On, and in releases: the helper
# opens no socket for it until the player has allowed Melange's firewall rule, so Windows never prompts by itself. OFF
# leaves out libdatachannel and its downloads.
option(MELANGE_PHONE_DIRECT "Melange.exe --phone also offers a direct WebRTC connection (libdatachannel)" ON)
if(MELANGE_PHONE_DIRECT)
    include(cmake/libdatachannel.cmake)
    target_sources(melange_launcher PRIVATE src/launcher/phone/direct_rtc.cpp src/launcher/phone/video_host.cpp
        src/launcher/phone/video_capture.cpp src/launcher/phone/firewall.cpp)
    # Delay loaded: a Windows without them (the N editions have no Media Foundation) still runs Melange, without video.
    # runtimeobject, not windowsapp: that umbrella moves every system import of this exe (the installer too) to API sets.
    target_link_libraries(melange_launcher PRIVATE d3d11 dxgi mfplat mfuuid wmcodecdspuuid strmiids runtimeobject oleaut32 delayimp)
    target_link_options(melange_launcher PRIVATE /DELAYLOAD:d3d11.dll /DELAYLOAD:mfplat.dll
        /DELAYLOAD:api-ms-win-core-winrt-l1-1-0.dll /DELAYLOAD:api-ms-win-core-winrt-error-l1-1-1.dll)
    target_compile_definitions(melange_launcher PRIVATE MELANGE_PHONE_DIRECT)
    target_link_libraries(melange_launcher PRIVATE LibDataChannel::LibDataChannelStatic)
endif()
file(GLOB PHONE_PUZZLE_PACK CONFIGURE_DEPENDS res/puzzles.jsonl)
if(PHONE_PUZZLE_PACK)
    file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/generated/phone_puzzles.rc CONTENT "PHONE_PUZZLES RCDATA \"${CMAKE_SOURCE_DIR}/res/puzzles.jsonl\"\n")
    set_source_files_properties(${CMAKE_BINARY_DIR}/generated/phone_puzzles.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/res/puzzles.jsonl)
    target_sources(melange_launcher PRIVATE ${CMAKE_BINARY_DIR}/generated/phone_puzzles.rc)
endif()

# Melange.exe --mcp: the JSON-RPC server with a fake game behind it, error mapping, discovery order, URL parsing, and a
# WinHTTP WebSocket round trip against a throwaway local server.
add_executable(launcher_mcp_selftest tests/launcher_mcp_selftest.cpp src/launcher/mcp/jsonrpc.cpp ${OASISLINK_SOURCES}
    src/launcher/mcp/bridge.cpp src/launcher/util.cpp src/tools/json_read.cpp src/tools/hash.cpp src/oasis/standalone/json_write.cpp)
target_include_directories(launcher_mcp_selftest PRIVATE src src/sdk)
target_compile_definitions(launcher_mcp_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(launcher_mcp_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(launcher_mcp_selftest PRIVATE winhttp bcrypt version shlwapi shell32 ole32 ws2_32)

# Melange.exe --phone without the game, the relay or a phone: the fixed vectors, the turn logic, and the whole helper
# against a throwaway Oasis server and a stand-in relay on this PC.
add_executable(launcher_phone_selftest tests/launcher_phone_selftest.cpp ${PHONE_SOURCES} ${OASISLINK_SOURCES}
    src/launcher/phone/control.cpp src/launcher/util.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp
    src/oasis/standalone/json_write.cpp src/oasis/standalone/ini_edit.cpp src/oasis/auth.cpp)
target_include_directories(launcher_phone_selftest PRIVATE src src/sdk)
target_compile_definitions(launcher_phone_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(launcher_phone_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(launcher_phone_selftest PRIVATE oasis_core civetweb winhttp bcrypt crypt32 advapi32 version shlwapi shell32 ole32 ws2_32 user32)
# The stand-in game it starts, closes and ends, as <a folder of its own>\WormsMayhem.exe.
add_dependencies(launcher_phone_selftest phone_test_window)
target_compile_definitions(launcher_phone_selftest PRIVATE MELANGE_TEST_GAME="$<TARGET_FILE:phone_test_window>")

# Joining a lobby by a link and checking what is dealt at a party's table: the friends' half of the helper alone, with a game
# that is made up. It starts nothing and reaches nobody.
add_executable(launcher_social_link_selftest tests/launcher_social_link_selftest.cpp src/launcher/phone/social.cpp
    src/launcher/phone/social_chat.cpp src/launcher/phone/social_ai.cpp src/launcher/phone/social_local.cpp src/launcher/phone/brain.cpp
    src/launcher/phone/puzzles.cpp src/launcher/phone/crypto.cpp src/launcher/phone/log.cpp src/launcher/phone/third_party/qrcodegen.cpp
    ${OASISLINK_SOURCES} src/launcher/util.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp src/oasis/standalone/json_write.cpp)
target_include_directories(launcher_social_link_selftest PRIVATE src src/sdk)
target_compile_definitions(launcher_social_link_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(launcher_social_link_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(launcher_social_link_selftest PRIVATE winhttp bcrypt crypt32 advapi32 version shlwapi shell32 ole32)

add_executable(json_read_selftest tests/json_read_selftest.cpp src/tools/json_read.cpp)
target_include_directories(json_read_selftest PRIVATE src)
target_compile_definitions(json_read_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(json_read_selftest PRIVATE /W4 /utf-8 /permissive-)

# The Rules field catalog (src/rules/fields.*): shape, and every known game style validates against it.
add_executable(rules_fields_selftest tests/rules_fields_selftest.cpp src/rules/fields.cpp src/tools/json_read.cpp)
target_include_directories(rules_fields_selftest PRIVATE src)
target_compile_definitions(rules_fields_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(rules_fields_selftest PRIVATE /W4 /utf-8 /permissive-)

# The rules document (src/rules/doc.*): validation, resolution, canonical hash and schema; the registry of modes; the
# draft file; spice.json "modes" / "matchSettings" (fixtures: tests/fixtures/rules).
add_executable(rules_doc_selftest tests/rules_doc_selftest.cpp src/rules/doc.cpp src/rules/fields.cpp src/rules/registry.cpp src/rules/teams_plan.cpp
    src/rules/draft.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(rules_doc_selftest PRIVATE src src/sdk)
target_compile_definitions(rules_doc_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(rules_doc_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(rules_doc_selftest PRIVATE melange_xom bcrypt)

# What applying a rules document writes (src/rules/apply_plan.*): the SchemeData layout, the plan, the EditContainer
# chunk, the expected read-back and the dereferencing scheme fnv.
add_executable(rules_apply_selftest tests/rules_apply_selftest.cpp src/rules/apply_plan.cpp src/rules/doc.cpp src/rules/fields.cpp
    src/rules/registry.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(rules_apply_selftest PRIVATE src src/sdk)
target_compile_definitions(rules_apply_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(rules_apply_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(rules_apply_selftest PRIVATE melange_xom bcrypt)

# The lobby agreement's wire values and decisions (src/rules/lobby_wire.*): header, chunks, acks, applied, status, the
# version gate, the start hold verdict and the change count.
add_executable(rules_lobby_selftest tests/rules_lobby_selftest.cpp src/rules/lobby_wire.cpp src/rules/local_match.cpp src/rules/doc.cpp src/rules/fields.cpp
    src/rules/teams_plan.cpp src/rules/registry.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(rules_lobby_selftest PRIVATE src src/sdk)
target_compile_definitions(rules_lobby_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(rules_lobby_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(rules_lobby_selftest PRIVATE melange_xom bcrypt)

# Reading and keeping rules (src/rules/report.*, presets.*): diff, explain, setting values and the presets folder.
add_executable(rules_api_selftest tests/rules_api_selftest.cpp src/rules/report.cpp src/rules/presets.cpp src/rules/doc.cpp src/rules/fields.cpp
    src/rules/registry.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(rules_api_selftest PRIVATE src src/sdk)
target_compile_definitions(rules_api_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(rules_api_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(rules_api_selftest PRIVATE melange_xom bcrypt)

# The weapon catalog rows and the panel icon atlas of wum.rules.weapons / wum.draw.weaponIcon (src/rules/weapon_rows.*).
add_executable(rules_weapons_selftest tests/rules_weapons_selftest.cpp src/rules/weapon_rows.cpp src/rules/fields.cpp
    src/rules/phone_icons.cpp src/tools/json_read.cpp src/tools/hash.cpp)
target_include_directories(rules_weapons_selftest PRIVATE src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(rules_weapons_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(rules_weapons_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(rules_weapons_selftest PRIVATE melange_xom miniz bcrypt)

# The streams' pure wire logic (filters, bus name patterns, channel payloads) -- no game, no bus::, no Steam.
add_executable(oasis_streams_selftest
    tests/oasis_streams_selftest.cpp
    src/oasis/streams/wire.cpp
    src/tools/json_read.cpp)
target_include_directories(oasis_streams_selftest PRIVATE src src/sdk)
target_compile_definitions(oasis_streams_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(oasis_streams_selftest PRIVATE /W4 /utf-8 /permissive-)

add_executable(handshake_selftest
    tests/handshake_selftest.cpp
    src/mods/handshake_internal.cpp
    src/tools/hash.cpp)
target_include_directories(handshake_selftest PRIVATE src src/sdk)
target_compile_definitions(handshake_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(handshake_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(handshake_selftest PRIVATE bcrypt)

# The spice.json "weapons" array without the game: shape, names, bases, cells, set types and the k order.
add_executable(weapons_manifest_selftest
    tests/weapons_manifest_selftest.cpp
    src/weapons/manifest.cpp
    src/weapons/schema.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(weapons_manifest_selftest PRIVATE src src/sdk)
target_compile_definitions(weapons_manifest_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(weapons_manifest_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(weapons_manifest_selftest PRIVATE melange_xom)

# The Erg scene model without the game: stem rules, erg-scene/1 and erg-patch/1 over synthetic scenes, transforms and
# the spice.json "levels" array. --write regenerates tests/fixtures/erg.
add_executable(erg_scene_selftest
    tests/erg_scene_selftest.cpp
    src/erg/scene.cpp src/erg/patch.cpp src/erg/names.cpp src/erg/jsonio.cpp src/erg/luagen.cpp
    src/levels/manifest.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(erg_scene_selftest PRIVATE src src/sdk)
target_compile_definitions(erg_scene_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(erg_scene_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_scene_selftest PRIVATE melange_xom)

# Asset previews (mesh -> glTF, texture/theme material -> PNG, the cache) against synthetic fixtures this test
# builds itself - no game file is read. Stands in for config:: and jlog:: so it does not need the ini/logging
# stack, each of which has its own selftest.
add_executable(erg_preview_selftest
    tests/erg_preview_selftest.cpp
    src/erg/preview.cpp src/erg/scene.cpp src/erg/jsonio.cpp src/erg/names.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(erg_preview_selftest PRIVATE src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(erg_preview_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(erg_preview_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_preview_selftest PRIVATE melange_xom shell32 ole32 bcrypt)
# Level registration without the game: level-root rules, pack checks, root order, the .csh guard, the online map gate,
# the one-shot override and the "erg" channel payloads.
add_executable(levels_selftest
    tests/levels_selftest.cpp
    src/levels/roots.cpp src/levels/csh.cpp src/levels/gate_policy.cpp src/levels/hidden.cpp src/levels/live_policy.cpp src/levels/test_arm.cpp src/levels/manifest.cpp
    src/erg/names.cpp src/erg/scene.cpp src/erg/patch.cpp src/erg/jsonio.cpp src/erg/luagen.cpp
    src/assets/crcsafe_math.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/hash.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(levels_selftest PRIVATE src src/sdk)
target_compile_definitions(levels_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(levels_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(levels_selftest PRIVATE melange_xom bcrypt)
# The generated level chunk (luagen) and the pack writer (pack) over synthetic scenes and a scratch temp dir;
# also checks that dist\Mods\erg-sample parses and applies as a real spice.json + erg-patch/1 would.
add_executable(erg_pack_selftest
    tests/erg_pack_selftest.cpp
    src/erg/pack.cpp src/erg/luagen.cpp src/erg/names.cpp src/erg/scene.cpp src/erg/patch.cpp src/erg/jsonio.cpp
    src/levels/manifest.cpp src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(erg_pack_selftest PRIVATE src src/sdk)
target_compile_definitions(erg_pack_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(erg_pack_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_pack_selftest PRIVATE melange_xom)
# Terrain sculpting without the game: voxel word rules, voxels ops applied and diffed over synthetic frames, the
# editor's sculpt fixture under the server's rules, and the shadow-cache deletion.
add_executable(erg_voxels_selftest
    tests/erg_voxels_selftest.cpp
    src/erg/voxels.cpp src/erg/scene.cpp src/erg/patch.cpp src/erg/names.cpp src/erg/jsonio.cpp)
target_include_directories(erg_voxels_selftest PRIVATE src src/sdk)
target_compile_definitions(erg_voxels_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(erg_voxels_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_voxels_selftest PRIVATE melange_xom)

# xomtool: the Sieve CLI (unpack/pack/inspect/diff/convert/bank/report). PNG I/O only here -
# src/xom itself stays platform-free.
add_executable(xomtool tools/xomtool/main.cpp tools/xomtool/level.cpp ${ERG_SERVICE_SOURCES})
target_include_directories(xomtool PRIVATE src/xom src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(xomtool PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(xomtool PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(xomtool PRIVATE melange_xom bcrypt shell32 ole32)

# The Erg level service without the game: synthetic .xan/.XOM documents through load, patch, build (renumbering,
# byte-identical empty builds), the registry bank, the project store and every level.* method over a temp install.
add_executable(erg_level_selftest tests/erg_level_selftest.cpp ${ERG_SERVICE_SOURCES})
target_include_directories(erg_level_selftest PRIVATE src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(erg_level_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(erg_level_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_level_selftest PRIVATE melange_xom bcrypt shell32 ole32)

# Image/mesh/glTF/bank conversions without the game: round trips against real shipped files
# and a reference bank, run with --game pointing at an installed copy (skipped otherwise).
add_executable(xom_convert_selftest tests/xom_convert_selftest.cpp)
target_include_directories(xom_convert_selftest PRIVATE src/xom ${stb_SOURCE_DIR})
target_compile_definitions(xom_convert_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(xom_convert_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(xom_convert_selftest PRIVATE melange_xom)

# The clone registry against a fake engine: creation per match, cells, text, icons, the slot swap and the vid mapping.
add_executable(weapons_registry_selftest
    tests/weapons_registry_selftest.cpp
    src/weapons/registry_core.cpp
    src/weapons/manifest.cpp
    src/weapons/schema.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(weapons_registry_selftest PRIVATE src src/sdk)
target_compile_definitions(weapons_registry_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(weapons_registry_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(weapons_registry_selftest PRIVATE melange_xom)

# Clone behaviour without the game: event observers, the extra-explosion window and limits, and the melange.weapons
# Wormsign contributor over fake containers.
add_executable(weapons_behaviour_selftest
    tests/weapons_behaviour_selftest.cpp
    src/weapons/behaviour_core.cpp
    src/weapons/contrib.cpp
    src/weapons/manifest.cpp
    src/weapons/schema.cpp
    src/lua/sim/tweak.cpp
    src/lua/engine50.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/mem.cpp
    src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp
    src/core/log.cpp
    src/core/config.cpp
    src/core/config_schema.cpp
    src/core/module.cpp)
target_include_directories(weapons_behaviour_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(weapons_behaviour_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(weapons_behaviour_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)
target_link_options(weapons_behaviour_selftest PRIVATE /SAFESEH:NO)
target_link_libraries(weapons_behaviour_selftest PRIVATE safetyhook::safetyhook melange_xom bcrypt psapi)

# Mod-asset safety without the game: CRC-collision matching, the loose-root naming rule, bank path safety/size cap,
# and the panel-icon pixel math. Each source here is the pure half of a pair split from its engine-touching sibling
# (crcsafe.cpp, roots.cpp, banks_load.cpp, icons.cpp), which only the game can exercise.
add_executable(assets_selftest
    tests/assets_selftest.cpp
    src/assets/crcsafe_math.cpp
    src/assets/crcsafe_file.cpp
    src/assets/roots_math.cpp
    src/assets/banks.cpp
    src/assets/icons_math.cpp)
target_include_directories(assets_selftest PRIVATE src src/sdk)
target_compile_definitions(assets_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(assets_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(assets_selftest PRIVATE melange_xom)

add_executable(lua54_selftest tests/lua54_selftest.cpp)
target_compile_options(lua54_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(lua54_selftest PRIVATE lua54)

add_executable(thumper_selftest
    tests/thumper_selftest.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(thumper_selftest PRIVATE src src/sdk)
target_compile_definitions(thumper_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(thumper_selftest PRIVATE /W4 /utf-8 /permissive-)
# The plugin store without the game or the network: index, zip rules, install engine, file:// fetches.
add_executable(store_selftest
    tests/store_selftest.cpp
    src/store/index.cpp src/store/zipcheck.cpp src/store/install.cpp src/store/fetch.cpp src/store/compat.cpp
    src/levels/live_policy.cpp src/levels/hidden.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(store_selftest PRIVATE src src/sdk)
target_compile_definitions(store_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(store_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(store_selftest PRIVATE miniz bcrypt winhttp)
# The Sandbox without the game: Thumper, the overlay, draw, config and jlog are faked in the test.
add_executable(sandbox_selftest
    tests/sandbox_selftest.cpp
    src/lua/sandbox.cpp src/lua/sandbox_limits.cpp
    src/lua/wum_core.cpp src/lua/wum_ui.cpp src/lua/wum_render.cpp src/lua/wum_unsafe.cpp src/lua/wum_input.cpp src/lua/wum_audio.cpp
    src/lua/wum_media.cpp src/lua/wum_peer.cpp src/lua/wum_json.cpp src/lua/lua_fastarray.cpp src/mcp/registry.cpp src/input/gesture.cpp
    src/audio/wav.cpp src/audio/clips.cpp
    src/tools/json_read.cpp)
target_include_directories(sandbox_selftest PRIVATE src src/sdk)
target_compile_definitions(sandbox_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(sandbox_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc /wd4100)
target_link_libraries(sandbox_selftest PRIVATE lua54 imgui)
# Melange 0.12: each namespace's task adds the real (game-free) sources its cases need here; fakes go in
# tests/sandbox_fakes_<ns>.inc. One file per owner so parallel work never edits the same file.
foreach(part media peer input draw audio game spotify net mcp ai)
    include(${CMAKE_SOURCE_DIR}/cmake/holo/sandbox_${part}.cmake)
endforeach()
include(${CMAKE_SOURCE_DIR}/cmake/rules/sandbox_rules.cmake)
# Stock Lua 5.0.1 with float numbers, a stand-in for the engine's match VM in sim_selftest, and Melange.exe's level-script
# syntax check (never linked into the plugin). CMake tries the URLs in order; the second is lua.org's own mirror at PUC-Rio,
# for when lua.org is down. The hash pins the same file either way.

FetchContent_Declare(lua50
    URL https://www.lua.org/ftp/lua-5.0.1.tar.gz
        https://www.tecgraf.puc-rio.br/lua/ftp/lua-5.0.1.tar.gz
    URL_HASH SHA256=7a09d0e70dcaff7feae97cf9c154da05b1e5b92eaea2df7150b54bcaf8f3b9c6
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(lua50)
file(GLOB LUA50_SOURCES ${lua50_SOURCE_DIR}/src/*.c ${lua50_SOURCE_DIR}/src/lib/*.c)
list(FILTER LUA50_SOURCES EXCLUDE REGEX "/(ltests|liolib|loadlib)\\.c$")
add_library(lua50_ref STATIC EXCLUDE_FROM_ALL ${LUA50_SOURCES})
target_include_directories(lua50_ref PUBLIC ${lua50_SOURCE_DIR}/include PRIVATE ${lua50_SOURCE_DIR}/src)
target_compile_definitions(lua50_ref PUBLIC LUA_NUMBER=float PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(lua50_ref PRIVATE /W0 /FI${CMAKE_SOURCE_DIR}/tests/lua50_noopt.h)

# spawns.mode areas (erg/luagen.h DealAreas): the spec, the seeded deal, and the generated chunk run in lua50_ref over
# fake worm containers, with and without Melange's ergSpawnDeal.
add_executable(erg_spawn_deal_selftest EXCLUDE_FROM_ALL
    tests/erg_spawn_deal_selftest.cpp
    src/erg/luagen.cpp src/erg/scene.cpp src/erg/names.cpp src/erg/jsonio.cpp
    src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(erg_spawn_deal_selftest PRIVATE src src/sdk)
target_compile_definitions(erg_spawn_deal_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(erg_spawn_deal_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(erg_spawn_deal_selftest PRIVATE melange_xom lua50_ref)

add_executable(sim_selftest EXCLUDE_FROM_ALL
    tests/sim_selftest.cpp
    src/lua/sim/sim_env.cpp src/lua/sim/sim_api.cpp src/lua/sim/sim_events.cpp src/lua/sim/sim_rng.cpp
    src/lua/sim/sim_hash.cpp src/lua/sim/sim_weapons.cpp src/lua/sim/sim_level.cpp src/lua/sim/sim_worms.cpp
    src/lua/sim/sim_land.cpp src/lua/sim/sim_melee.cpp ${W32_TEST_SOURCES}
    src/weapons/behaviour_core.cpp
    src/lua/sim/turnhold_core.cpp src/lua/sim/endturn_core.cpp src/wormsign/contrib.cpp
    src/lua/sim/sim_notes.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp
    src/core/jlog.cpp src/core/jlog_ring.cpp src/core/jlog_bus_filter.cpp
    src/core/events.cpp src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp src/core/mem.cpp src/core/log.cpp)
target_include_directories(sim_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(sim_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(sim_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(sim_selftest PRIVATE lua50_ref bcrypt psapi shell32 ole32)

# Worms per team (src/teams/core.*): the GameInitData counts on a fake buffer (write, restore, cap, missed restores),
# the names of worms 7-8, the teams fnv, and the melangeInitialise wrap chunk in lua50_ref over a fake lib_help.
add_executable(teams_selftest EXCLUDE_FROM_ALL
    tests/teams_selftest.cpp src/teams/core.cpp src/teams/roster.cpp src/teams/cpu/state.cpp src/rules/teams_plan.cpp)
target_include_directories(teams_selftest PRIVATE src src/sdk)
target_compile_definitions(teams_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(teams_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(teams_selftest PRIVATE lua50_ref)

# The 32-worm layer without the game (src/teams/w32): the state contract (w32_state.cpp, what other self-tests link for
# Slots()), the generated engine table's consistency and the Patcher over a fake image of #1077's bytes.
add_executable(w32_selftest EXCLUDE_FROM_ALL tests/w32_selftest.cpp src/teams/w32/w32_state.cpp src/teams/w32/patcher.cpp src/teams/w32/actors.cpp
    src/teams/w32/budgets.cpp)
target_include_directories(w32_selftest PRIVATE src src/sdk)
target_compile_definitions(w32_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(w32_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# The 8-team storage layer without the game (src/teams/t8): the state contract and the capability flag (t8_state.cpp), the
# generated storage table (tools/teams8/gen_storage.py) next to the four w32 sets, and the Patcher over a fake image of
# #1077's bytes: apply, put back, the checked-bytes fnv (a 4-team match runs on #1077's bytes).
add_executable(t8_selftest EXCLUDE_FROM_ALL tests/t8_selftest.cpp src/teams/t8/t8_state.cpp src/teams/t8/wormmgr_layout.cpp src/teams/w32/patcher.cpp)
target_include_directories(t8_selftest PRIVATE src src/sdk)
target_compile_definitions(t8_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(t8_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# level.test's teams / spawns / spawnsDebug parameters (src/oasis/rpc/level_test_teams.*): 1-8 worms, the errors.
add_executable(level_test_teams_selftest EXCLUDE_FROM_ALL
    tests/level_test_teams_selftest.cpp src/oasis/rpc/level_test_teams.cpp src/tools/json_read.cpp)
target_include_directories(level_test_teams_selftest PRIVATE src src/sdk)
target_compile_definitions(level_test_teams_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(level_test_teams_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# Safe spawns (src/spawns/solver.*): the solver against a fake land (heightfield, solid boxes, water, AI cells, knots).
add_executable(spawns_selftest EXCLUDE_FROM_ALL tests/spawns_selftest.cpp src/spawns/solver.cpp)
target_include_directories(spawns_selftest PRIVATE src src/sdk)
target_compile_definitions(spawns_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(spawns_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# The nav graph (src/game/nav/nav_build.*): nodes, walks, drops and jumps over a fake land.
add_executable(nav_selftest EXCLUDE_FROM_ALL tests/nav_selftest.cpp src/game/nav/nav_build.cpp)
target_include_directories(nav_selftest PRIVATE src src/sdk)
target_compile_definitions(nav_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(nav_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# dist/Mods/mega-bazooka (component F): the spice.json weapons array parses, sim/main.lua compiles under the
# real Lua 5.0 dialect, and the shipped icon/HUD art matches the manifest's own size and format rules.
add_executable(mega_bazooka_selftest EXCLUDE_FROM_ALL
    tests/mega_bazooka_selftest.cpp
    src/weapons/manifest.cpp
    src/weapons/schema.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp
    src/tools/json_read.cpp
    src/core/log.cpp)
target_include_directories(mega_bazooka_selftest PRIVATE src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(mega_bazooka_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(mega_bazooka_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(mega_bazooka_selftest PRIVATE melange_xom lua50_ref)

# Offline self-tests (no game needed).
add_executable(bus_selftest EXCLUDE_FROM_ALL
    tests/bus_selftest.cpp
    src/core/bus.cpp src/core/bus_registry.cpp src/core/bus_decoders.cpp
    src/core/events.cpp src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp src/core/mem.cpp src/core/log.cpp src/core/config.cpp src/core/config_schema.cpp
    src/core/testcmd.cpp src/core/module.cpp)
target_include_directories(bus_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(bus_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(bus_selftest PRIVATE /W4 /utf-8 /permissive- /Zi /wd4100)
target_link_options(bus_selftest PRIVATE /DEBUG /SAFESEH:NO)
target_link_libraries(bus_selftest PRIVATE safetyhook::safetyhook bcrypt)

add_executable(trace_selftest EXCLUDE_FROM_ALL
    tests/trace_selftest.cpp
    src/render/mirage/trace_decode.cpp src/render/mirage/trace_mcap.cpp src/render/mirage/compat_report.cpp
    src/core/events.cpp src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp src/core/mem.cpp src/core/log.cpp)
target_include_directories(trace_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated ${stb_SOURCE_DIR})
target_compile_definitions(trace_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(trace_selftest PRIVATE /W4 /utf-8 /permissive- /Zi /wd4100)
target_link_options(trace_selftest PRIVATE /DEBUG /SAFESEH:NO)
target_link_libraries(trace_selftest PRIVATE safetyhook::safetyhook bcrypt miniz)

add_executable(gldebug_selftest EXCLUDE_FROM_ALL tests/gldebug_selftest.cpp)
target_include_directories(gldebug_selftest PRIVATE src)
target_compile_options(gldebug_selftest PRIVATE /W4 /utf-8 /permissive-)

add_executable(textures_selftest tests/textures_selftest.cpp)
target_include_directories(textures_selftest PRIVATE src)
target_compile_options(textures_selftest PRIVATE /W4 /utf-8 /permissive-)

# Texture tags' pure logic: the digest (against tools/tag_digest.py's vectors), the table format and merge, the tracker.
add_executable(textags_selftest tests/textags_selftest.cpp src/tools/json_read.cpp src/tools/hash.cpp)
target_include_directories(textags_selftest PRIVATE src)
target_compile_definitions(textags_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(textags_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(textags_selftest PRIVATE bcrypt)

# Borderless fullscreen's pure logic: local.cfg, window rects, the hotkey, the scene-target size fallback.
add_executable(display_selftest EXCLUDE_FROM_ALL tests/display_selftest.cpp)
target_include_directories(display_selftest PRIVATE src)
target_compile_definitions(display_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(display_selftest PRIVATE /W4 /utf-8 /permissive-)

# The Controls module's pure logic: invert-mode table, sensitivity carry, key labels, bare function-key hotkeys.
add_executable(controls_selftest EXCLUDE_FROM_ALL tests/controls_selftest.cpp)
target_include_directories(controls_selftest PRIVATE src)
target_compile_definitions(controls_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(controls_selftest PRIVATE /W4 /utf-8 /permissive-)

# wum.pilot without the game (src/pilot/logic.h): the gate, the signal gate, the input lock and the tick runner.
# Seat takeover without the game (src/teams/takeover/logic.h): the orders and the agreement on a dead player's turn.
add_executable(takeover_selftest EXCLUDE_FROM_ALL tests/takeover_selftest.cpp)
target_include_directories(takeover_selftest PRIVATE src)
target_compile_definitions(takeover_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(takeover_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
add_executable(pilot_selftest EXCLUDE_FROM_ALL tests/pilot_selftest.cpp)
target_include_directories(pilot_selftest PRIVATE src)
target_compile_definitions(pilot_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(pilot_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

add_executable(postfx_selftest EXCLUDE_FROM_ALL
    tests/postfx_selftest.cpp
    src/render/mirage/postfx_effect.cpp
    src/render/mirage/postfx_gl.cpp)
target_include_directories(postfx_selftest PRIVATE src src/sdk ${stb_SOURCE_DIR})
target_compile_definitions(postfx_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(postfx_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)
target_link_libraries(postfx_selftest PRIVATE opengl32 gdi32 user32)

# The schemes and factoryWeapons banks without the game: spice.json parsing, DATA.LockedSchemes / DATA.LockedWeapons built
# from a synthetic LOCAL.XOM plus scheme and preset files, and every error case.
add_executable(schemes_selftest EXCLUDE_FROM_ALL
    tests/schemes_selftest.cpp
    src/schemes/builder.cpp src/erg/xomutil.cpp src/erg/scene.cpp src/erg/jsonio.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(schemes_selftest PRIVATE src src/sdk)
target_compile_definitions(schemes_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(schemes_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(schemes_selftest PRIVATE melange_xom)

# The music module's data side without the game: spice.json "music" parsing, the MP3 frame scanner, the FSB4 bank
# writer, the shuffle rule and the CreateFileA path matcher.
add_executable(music_selftest EXCLUDE_FROM_ALL
    tests/music_selftest.cpp src/music/bank.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/core/log.cpp)
target_include_directories(music_selftest PRIVATE src src/sdk)
target_compile_definitions(music_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(music_selftest PRIVATE /W4 /utf-8 /permissive-)

# The render-only camera override without the game: look-at matrices, fov projection, validation and lifetime.
add_executable(camoverride_selftest EXCLUDE_FROM_ALL tests/camoverride_selftest.cpp)
target_include_directories(camoverride_selftest PRIVATE src src/sdk)
target_compile_options(camoverride_selftest PRIVATE /W4 /utf-8 /permissive-)

# MiragePose's palette maths (render/mirage/pose_logic.h): prone, mount, hand targets, the stump and the head copy.
add_executable(pose_selftest EXCLUDE_FROM_ALL tests/pose_selftest.cpp)
target_include_directories(pose_selftest PRIVATE src src/sdk)
target_compile_options(pose_selftest PRIVATE /W4 /utf-8 /permissive-)

add_executable(draw_queue_selftest EXCLUDE_FROM_ALL tests/draw_queue_selftest.cpp)
target_include_directories(draw_queue_selftest PRIVATE src src/sdk)
target_compile_options(draw_queue_selftest PRIVATE /W4 /utf-8 /permissive-)

add_executable(console_selftest EXCLUDE_FROM_ALL
    tests/console_selftest.cpp
    src/lua/console_repl.cpp
    src/lua/console_history.cpp)
target_include_directories(console_selftest PRIVATE src)
target_compile_options(console_selftest PRIVATE /W4 /utf-8 /permissive-)

# The MCP tool registry (src/mcp) without Lua, Oasis or the game.
add_executable(mcp_selftest tests/mcp_selftest.cpp src/mcp/registry.cpp src/tools/json_read.cpp)
target_include_directories(mcp_selftest PRIVATE src src/sdk)
target_compile_definitions(mcp_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(mcp_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# wum.ai's pure logic (Melange 0.18, src/ai/logic.h): settings, the Claude Code search and version gate, the claude
# command line, the ask refusals, and the stream-json parser against transcripts recorded from a real claude -p.
add_executable(ai_selftest tests/ai_selftest.cpp src/tools/json_read.cpp)
target_include_directories(ai_selftest PRIVATE src)
target_compile_definitions(ai_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(ai_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(ai_selftest PRIVATE shell32)

# wum.ai's Messages API backend, pure part (src/ai/api_logic.h): the tool loop as a state machine, driven by a scripted
# transport (two tool rounds, parallel tool_use, refusal, max_tokens, 401, 429, 5xx, budget and turn stops, the request
# JSON and the byte-identical history, strict tools, DevApiBase).
add_executable(ai_api_selftest tests/ai_api_selftest.cpp src/tools/json_read.cpp)
target_include_directories(ai_api_selftest PRIVATE src)
target_compile_definitions(ai_api_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(ai_api_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

add_executable(jlog_selftest
    tests/jlog_selftest.cpp
    src/core/jlog.cpp
    src/core/jlog_ring.cpp
    src/core/jlog_bus_filter.cpp
    src/core/events.cpp
    src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp
    src/core/mem.cpp
    src/core/log.cpp)
target_include_directories(jlog_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(jlog_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(jlog_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)
target_link_libraries(jlog_selftest PRIVATE bcrypt psapi shell32 ole32)

add_executable(shaders_selftest
    tests/shaders_selftest.cpp
    src/render/mirage/shaders_source.cpp
    src/render/mirage/shaders_fixes.cpp)
target_include_directories(shaders_selftest PRIVATE src)
target_compile_definitions(shaders_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(shaders_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)

# Mod textures on GLSL replacements without the game: sampler units, texture-array strips and mips, the binding table.
add_executable(shadertex_selftest tests/shadertex_selftest.cpp src/render/mirage/shaders_source.cpp src/render/mirage/shaders_fixes.cpp)
target_include_directories(shadertex_selftest PRIVATE src src/sdk)
target_compile_definitions(shadertex_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(shadertex_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)

# Weapon tweaks without the game: schema lookup, snapshot/restore and the unknown-build guard.
add_executable(tweak_selftest
    tests/tweak_selftest.cpp
    src/lua/sim/tweak.cpp
    src/lua/engine50.cpp
    src/core/mem.cpp
    src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp
    src/core/log.cpp
    src/core/config.cpp
    src/core/config_schema.cpp
    src/core/module.cpp)
target_include_directories(tweak_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(tweak_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(tweak_selftest PRIVATE /W4 /utf-8 /permissive- /Zi /wd4100)
target_link_options(tweak_selftest PRIVATE /DEBUG /SAFESEH:NO)
target_link_libraries(tweak_selftest PRIVATE safetyhook::safetyhook bcrypt psapi)

# Mod sound playback without the game or XAudio2: the WAV reader, the clip cache, distance falloff and voice bookkeeping.
add_executable(audio_selftest
    tests/audio_selftest.cpp
    src/audio/wav.cpp
    src/audio/clips.cpp
    src/audio/fsb_voice.cpp)
target_include_directories(audio_selftest PRIVATE src ${minimp3_SOURCE_DIR})
target_compile_definitions(audio_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(audio_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_options(audio_selftest PRIVATE /SAFESEH:NO)

# Mod mesh banks without the game: the bundle-shape check, the "<modId>." naming rule and the section relocation.
add_executable(meshbank_selftest tests/meshbank_selftest.cpp src/assets/meshbank_inspect.cpp)
target_include_directories(meshbank_selftest PRIVATE src src/sdk)
target_compile_definitions(meshbank_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(meshbank_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(meshbank_selftest PRIVATE melange_xom)

# The Fixes module's crash guards without the game: each hook runs on a copy of the game's faulting code.
add_executable(crashfix_selftest
    tests/crashfix_selftest.cpp
    src/gameplay/crashfix.cpp)
target_include_directories(crashfix_selftest PRIVATE src)
target_compile_definitions(crashfix_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(crashfix_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_options(crashfix_selftest PRIVATE /SAFESEH:NO)
target_link_libraries(crashfix_selftest PRIVATE safetyhook::safetyhook)

# The .wsr recording container without the game: round trips, truncation, bad CRCs and a timed reader mutation run.
add_executable(wormsign_format_selftest
    tests/wormsign_format_selftest.cpp
    src/wormsign/format.cpp
    src/tools/json_read.cpp)
target_include_directories(wormsign_format_selftest PRIVATE src src/sdk)
target_compile_definitions(wormsign_format_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(wormsign_format_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(wormsign_format_selftest PRIVATE miniz)

# Hash contributors, detail records and the FPU watch without the game: registry order, demotion, faults, the detail
# codec (with a timed mutation run) and the FPU change log.
add_executable(wormsign_contrib_selftest
    tests/wormsign_contrib_selftest.cpp
    src/wormsign/contrib.cpp src/wormsign/detail.cpp src/wormsign/fpu.cpp src/wormsign/hash_worms.cpp
    src/game/state/gamestate_logic.cpp ${W32_TEST_SOURCES}
    src/tools/json_read.cpp
    src/core/jlog.cpp src/core/jlog_ring.cpp src/core/jlog_bus_filter.cpp
    src/core/events.cpp src/core/game.cpp src/core/pe_laa.cpp src/tools/hash.cpp src/core/mem.cpp src/core/log.cpp)
target_include_directories(wormsign_contrib_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(wormsign_contrib_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(wormsign_contrib_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)
target_link_libraries(wormsign_contrib_selftest PRIVATE bcrypt psapi shell32 ole32)

# The rolling recorder's writer and library without the game: the writer thread, retention, pin/flag exemption and
# the export redaction policy, all against synthetic recordings.
add_executable(wormsign_recorder_selftest
    tests/wormsign_recorder_selftest.cpp
    src/wormsign/format.cpp
    src/wormsign/writer.cpp
    src/wormsign/library.cpp
    src/wormsign/export_redacted.cpp
    src/wormsign/records.cpp
    src/tools/json_read.cpp
    src/tools/redact.cpp
    src/tools/hash.cpp
    src/core/game.cpp src/core/pe_laa.cpp
    src/core/log.cpp)
target_include_directories(wormsign_recorder_selftest PRIVATE src src/sdk)
target_compile_definitions(wormsign_recorder_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(wormsign_recorder_selftest PRIVATE /W4 /utf-8 /permissive- /wd4100)
target_link_libraries(wormsign_recorder_selftest PRIVATE miniz bcrypt psapi shell32 ole32)

# The log export's core without the game: which session, replays, dumps and engine logs one game's export picks
# from a fixture tree of several sessions and pids, the redaction (logs and recordings alike) and manifest.json.
add_executable(log_export_selftest
    tests/log_export_selftest.cpp
    ${LOG_EXPORT_CORE_SOURCES}
    src/wormsign/format.cpp
    src/tools/json_read.cpp
    src/tools/hash.cpp
    src/core/log.cpp)
target_include_directories(log_export_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(log_export_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(log_export_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(log_export_selftest PRIVATE miniz bcrypt version shell32 ole32)

# The desync detector without the game: the exchange packets, the two-peer protocol over a simulated link, the
# field diff and the bundle, plus a timed mutation run on the packet decoder.
add_executable(wormsign_detector_selftest
    tests/wormsign_detector_selftest.cpp
    src/wormsign/exchange_wire.cpp
    src/wormsign/detector_core.cpp
    src/wormsign/bundle.cpp
    src/tools/json_read.cpp
    src/tools/redact.cpp
    src/tools/hash.cpp)
target_include_directories(wormsign_detector_selftest PRIVATE src src/sdk)
target_compile_definitions(wormsign_detector_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(wormsign_detector_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(wormsign_detector_selftest PRIVATE miniz bcrypt)

# The replay player without the game: record payloads, loading, arm checks, forcing, the input schedule, compare,
# the virtual clock, the setup fingerprint and a record/replay round trip on a toy simulation.
add_executable(wormsign_player_selftest
    tests/wormsign_player_selftest.cpp
    src/wormsign/format.cpp
    src/wormsign/records.cpp
    src/wormsign/recording.cpp
    src/wormsign/replay_core.cpp
    src/wormsign/setup.cpp
    src/tools/json_read.cpp)
target_include_directories(wormsign_player_selftest PRIVATE src src/sdk)
target_compile_definitions(wormsign_player_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(wormsign_player_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(wormsign_player_selftest PRIVATE miniz)

# The local content importer without the game or the network: a synthetic zip built by the test (fixed timestamps),
# recipe rules, member checks, the hash refusal, deterministic packs, placement rollback, hiding and uninstall.
# ---- Melange 0.12 (Holo) self-tests. The shared protocol headers are header-only; every other source a test needs is
# added by its owner in cmake/holo/<part>.cmake (target_sources / target_link_libraries), so no two tasks edit this file.
# The media headers shared with the x64 helper, the pack installer (C4a) and the media host (C4b), all without the game.
add_executable(media_selftest tests/media_selftest.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(media_selftest PRIVATE src src/sdk ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(media_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(media_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(media_selftest PRIVATE miniz bcrypt winhttp)
include(${CMAKE_SOURCE_DIR}/cmake/holo/media_pack.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/holo/media_host.cmake)

# wum.spotify's pure logic (Melange 0.13; 0.14: the Client ID resolution, the callback pages, not-allowlisted, transfer):
# PKCE, the loopback callback parser, the Web API calls, errors, the rate gate and the result shapes. Portable (it also
# builds with g++ on Linux).
add_executable(spotify_selftest tests/spotify_selftest.cpp src/tools/json_read.cpp)
# netfeed (wum.net, Melange 0.18.0) without the game or the network: the registry (and that sources_table.h is current),
# the pattern matcher, path and query checks, the cache key, token buckets, Retry-After and cooldowns, the consent grant
# hash, spice.json "network" parsing, the decoders on tests/fixtures/netfeed and the engine against a fake transport.
add_executable(netfeed_selftest tests/netfeed_selftest.cpp src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp
    src/core/log.cpp src/core/secrets.cpp src/netfeed/decode.cpp src/netfeed/engine.cpp)
target_include_directories(netfeed_selftest PRIVATE src src/sdk)
target_compile_definitions(netfeed_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    MELANGE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(netfeed_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
target_link_libraries(netfeed_selftest PRIVATE bcrypt crypt32)
target_include_directories(spotify_selftest PRIVATE src)
target_compile_definitions(spotify_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(spotify_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)

# The peer bus's wire codec, fragmentation, rate limits, clock and gates (C3).
add_executable(peerbus_selftest tests/peerbus_selftest.cpp)
target_include_directories(peerbus_selftest PRIVATE src src/sdk)
target_compile_definitions(peerbus_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(peerbus_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
include(${CMAKE_SOURCE_DIR}/cmake/holo/peerbus.cmake)

# Mod input routing: regions, priority, synthetic releases, pointer mode and focus rules (C2).
add_executable(input_regions_selftest tests/input_regions_selftest.cpp)
target_include_directories(input_regions_selftest PRIVATE src src/sdk)
target_compile_definitions(input_regions_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(input_regions_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
include(${CMAKE_SOURCE_DIR}/cmake/holo/input_regions.cmake)

# Mod fonts: holo-font-1 metrics, UTF-8 layout, kerning, measure and ellipsis (C5).
add_executable(font_selftest tests/font_selftest.cpp src/tools/json_read.cpp)
target_include_directories(font_selftest PRIVATE src src/sdk)
target_compile_definitions(font_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(font_selftest PRIVATE /W4 /utf-8 /permissive- /EHsc)
include(${CMAKE_SOURCE_DIR}/cmake/holo/font.cmake)

# A stand-alone Lua 5.4 interpreter (the Sandbox's own Lua build) for plugin-side Lua tests (Holo's run_tests.py).
# Never shipped. Build it with: cmake --build --preset x86-release --target lua54_cli
add_executable(lua54_cli EXCLUDE_FROM_ALL ${lua_SOURCE_DIR}/lua.c)
set_source_files_properties(${lua_SOURCE_DIR}/lua.c PROPERTIES LANGUAGE CXX)
target_compile_options(lua54_cli PRIVATE /TP /EHsc /W1 /wd4244 /wd4267)
target_link_libraries(lua54_cli PRIVATE lua54)

add_executable(import_selftest tests/import_selftest.cpp
    src/erg/names.cpp src/erg/luagen.cpp src/erg/scene.cpp src/erg/xomutil.cpp src/erg/jsonio.cpp src/erg/patch.cpp
    src/levels/manifest.cpp src/assets/crcsafe_math.cpp src/assets/crcsafe_file.cpp
    src/mods/spice.cpp src/mods/spice_ai.cpp src/tools/json_read.cpp src/tools/hash.cpp src/core/log.cpp)
target_include_directories(import_selftest PRIVATE src src/sdk)
target_compile_definitions(import_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(import_selftest PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(import_selftest PRIVATE melange_import bcrypt winhttp)

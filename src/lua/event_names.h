#pragma once
// Client event names added in Melange 0.12.0 (wum.events.on). Every emitter uses these constants so a name is spelled
// once; docs/lua-api.md lists each one with its payload. Owner-only events go through sandbox::QueueEventFor or
// melange::lua::PostEventTo; the others reach every listener.
namespace melange::sandbox::ev {
// wum.media (owner only). Payload {type=...}: "loaded" {title, duration} | "ended" {reason} | "error" {code, message}
// | "buffering" {on} | "tracks" {} | "helper" {state} | "pack" {state, progress} (at most 4 Hz) | "torrent" {infohash, files?}
inline constexpr const char kMedia[] = "melange.media";

// wum.spotify (owner only, Melange 0.13; the mods that used wum.spotify). Payload {type = "status", state, user, premium,
// linked, error, app}, the same table as wum.spotify.status(): state "disconnected" | "connecting" | "connected" | "error";
// app (0.14) "user" | "ini" | "builtin" when a Client ID is in use.
inline constexpr const char kSpotify[] = "melange.spotify";

// wum.ai (owner only, Melange 0.18; the mod that asked). Payload {type=...}: "started" {job, backend, model} | "step" {job,
// kind, tool?, summary} | "done" {job, text, usage = {inputTokens, outputTokens, cacheRead, costUSD}, turns} | "error" {job,
// reason, message} | "register" {ok, message}
inline constexpr const char kAi[] = "melange.ai";

// wum.lobby (every listener)
inline constexpr const char kLobbyEnter[] = "melange.lobby.enter";      // {isHost}
inline constexpr const char kLobbyLeave[] = "melange.lobby.leave";      // {}
inline constexpr const char kLobbyMembers[] = "melange.lobby.members";  // {}
inline constexpr const char kLobbyOwner[] = "melange.lobby.owner";      // {owner, isHost}
inline constexpr const char kLobbyPhase[] = "melange.lobby.phase";      // {phase}

// wum.input (owner only)
inline constexpr const char kInputMouse[] = "melange.input.mouse";  // {region, button, down, x, y, double}
inline constexpr const char kInputWheel[] = "melange.input.wheel";  // {region, delta, x, y}
inline constexpr const char kInputKey[] = "melange.input.key";      // {key, down, repeat, ctrl, shift, alt} (focus only)
inline constexpr const char kInputChar[] = "melange.input.char";    // {text} (focus only)
inline constexpr const char kInputPaste[] = "melange.input.paste";  // {text} (focus only, Ctrl+V)

// wum.game (every listener)
inline constexpr const char kTurn[] = "melange.turn";  // {index, team, worm, mine, ai, online[, pilot, fallback]}
inline constexpr const char kUi[] = "melange.ui";      // {weaponPanel, pause, readyIntro}

// wum.level.water's sea material (every listener, Melange 0.15): {on = true, r, g, b, opacity, reflection, foam} when
// a level sets one (the colour 0-255, the rest 0-1), {on = false} when the match ends
inline constexpr const char kLevelSea[] = "melange.level.sea";
inline constexpr const char kLevelHaze[] = "melange.level.haze";

// wum.sim.note (every listener, Melange 0.21): {mod, key, seq, value} for every note a sim mod changed, in call order; seq
// counts the match's changes from 1 (the same on every peer); value is absent when the key was cleared.
inline constexpr const char kNote[] = "melange.note";

// wum.pilot (every listener, Melange 0.21): {type = "call", id, call, ok, why?, ticks} when a call ended, {type = "signal",
// name, text, ok} when a queued signal was sent.
inline constexpr const char kPilot[] = "melange.pilot";

// wum.seats (every listener, Melange 0.21): {type, team?, player?}; type "gone", "holding", "taken", "moved", "returned".
inline constexpr const char kSeats[] = "melange.seats";
}  // namespace melange::sandbox::ev

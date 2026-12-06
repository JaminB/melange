#pragma once
#include <cstdint>
#include <string>

#include "melange/wormsign.h"

// The replay library -- indexing, retention and pin state behind melange::wormsign::Library()/Pin() (defined in
// library.cpp, since those two are declared directly in melange/wormsign.h, not under this namespace). This
// header is the internal surface the recorder and the overlay/Oasis providers use.
namespace melange::wormsign::library {
// <Documents>\Melange\replays -- created on first use. Empty string if Documents could not be resolved.
std::wstring ReplaysDir();

// Test-only: redirects ReplaysDir() to `dir` (created if missing) instead of the real Documents folder, so the
// offline self-test can exercise Rescan()/retention/export against a throwaway directory. Empty restores the
// real path.
void SetReplaysDirForTests(const std::wstring& dir);

// Called once a recording's file is closed (normally or by a crash-safe Abandon). Indexes it and enforces
// retention (KeepMatches / MaxMB from ini; pinned and flagged files are exempt from both).
void OnRecordingClosed(const std::wstring& path, bool complete);

// Called once a desync bundle zip has been written. Bundles share the same KeepMatches/MaxMB budget as
// recordings, but are never pinned or exempted, since nothing else ever prunes them.
void OnBundleWritten(const std::wstring& path);

// Rescans ReplaysDir() from disk (headers + trailers, tail-recovery for incomplete files). Safe to call anytime;
// Install() calls it once at startup so Library() has data before the first match closes.
void Rescan();

// `prune` false (Record=0): the limits are kept for the library view, but no replay or bundle is ever deleted by
// retention this session: a test launch that records nothing must not push a player's own recordings out (it pruned
// 118 once, then 36, then 3 more in the Caldera v2 round-3 runs, every launch with Record=0).
void Configure(int keepMatches, uint32_t maxMB, bool prune = true);

// Copies `path` to `outPath` for sharing: SteamID-shaped numbers and IPv4 addresses in the file's JSON
// (HEAD/SETP/NOTE/DVRG/ENGV) chunks are salted-hashed, and the current Windows user name is replaced with %USERNAME%,
// exactly as tools/redact.h does for "Save logs as...". Binary chunks (INPT, RMTI, DISP, TICK, DETL) carry
// no identity data and pass through unchanged. The local, non-exported file on disk is never touched by this.
// A recording cut off by a crash is copied as far as it reads and stays incomplete (no INDX); `*incomplete` says so.
// An empty file, or one cut off inside its HEAD chunk, fails with `*error` saying that ("empty: the game crashed
// before the recording was written"), so a caller can list it instead of shipping it.
bool ExportRedacted(const std::wstring& path, const std::wstring& outPath, std::string* error,
                    const std::string& salt = "", bool* incomplete = nullptr);
}  // namespace melange::wormsign::library

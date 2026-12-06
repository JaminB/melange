#pragma once
// The claude-code backend's process layer (Melange 0.18, wum.ai): Claude Code runs in a Job Object with
// JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, created suspended and without a window, so killing the job, the game exiting or
// the game crashing ends claude and every process it started (its Melange.exe --mcp child). Only the child's own
// stdin, stdout and stderr handles are inherited. Worker threads only (everything here blocks), except Proc::Kill.
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "ai/logic.h"

namespace melange::ai::claude {
std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& w);

class Proc {
public:
    Proc() = default;
    Proc(const Proc&) = delete;
    Proc& operator=(const Proc&) = delete;
    ~Proc();  // kills what is left of the job, closes every handle

    // Starts `exe` (a claude.exe, or a claude.cmd through cmd.exe) with `args` in `cwd`. `stdinData` is written to its
    // stdin, which is then closed. stdout comes through Pump; stderr goes to `stderrPath` ("" = discarded).
    bool Start(const std::string& exe, bool viaCmd, const std::vector<std::string>& args, const std::wstring& cwd,
               const std::string& stdinData, const std::wstring& stderrPath, std::string* err);
    // Reads stdout until it closes (claude and its children are gone, or Kill); `onBytes` gets each piece.
    void Pump(const std::function<void(std::string_view)>& onBytes);
    // Waits up to `ms` for claude itself to exit: its exit code, or STILL_ACTIVE.
    DWORD Wait(DWORD ms);
    // Any thread: ends claude and every process in its job. Idempotent.
    void Kill();
    bool Killed() const { return killed_.load(); }
    DWORD Pid() const { return pid_; }

private:
    HANDLE job_ = nullptr, proc_ = nullptr, out_ = nullptr;
    DWORD pid_ = 0;
    std::atomic<bool> killed_{false};
};

// Runs a short command (claude --version, claude mcp get/add) in its own job and collects stdout (at most 64 KB).
// false when it could not start or did not end within `timeoutMs` (then it is killed).
bool RunCaptured(const std::string& exe, bool viaCmd, const std::vector<std::string>& args, const std::wstring& cwd,
                 DWORD timeoutMs, std::string* out, DWORD* exitCode, std::string* err);

// The last `max` bytes of a file (claude's stderr), as one line.
std::string Tail(const std::wstring& path, size_t max);

// ---- finding Claude Code (blocking: a worker thread)
struct Detected {
    bool found = false;
    std::string path;        // claude.exe or claude.cmd
    bool viaCmd = false;
    logic::Version version;  // !ok when --version gave nothing readable
    std::string versionText;
};
Detected Detect(const logic::SearchIn& in);
logic::SearchIn SearchFromEnv(const std::string& claudePath);  // %USERPROFILE%, %PATH% and [AI] ClaudePath

// ---- one job
struct JobSpec {
    uint32_t id = 0;
    Detected claude;
    std::string model, effort;
    int maxTurns = 24;
    double maxBudgetUSD = 1.0;
    std::vector<std::string> tools;  // MCP names the job may call
    std::string prompt, system;
    std::wstring baseDir;            // %LOCALAPPDATA%\Melange\ai
    std::wstring urlFile;            // <game>\Melange\oasis_url.txt (read by Melange.exe, never by this code)
    std::string melangeExe;          // <game>\Melange.exe
};
// What the worker shares with the main thread.
struct JobState {
    std::mutex mx;
    std::vector<logic::Out> outs;  // "started", "step", then one "done" or "error"
    std::shared_ptr<Proc> proc;
    std::function<void()> stop;  // the Messages API backend: ends its request in flight (store::fetch::Abort)
    std::atomic<bool> cancel{false}, timedOut{false}, exited{false};
    void Push(logic::Out o) {
        std::lock_guard lk(mx);
        outs.push_back(std::move(o));
    }
    void Kill() {
        std::shared_ptr<Proc> p;
        std::function<void()> f;
        {
            std::lock_guard lk(mx);
            p = proc;
            f = stop;
        }
        if (p) p->Kill();
        if (f) f();
    }
};
// The worker's body: detection already done (spec.claude), waits for the Oasis URL file, writes the job's MCP config and
// system prompt, runs claude and parses its stream. Always ends with a "done" or "error" out and `exited` set.
void RunJob(JobSpec spec, std::shared_ptr<JobState> st);
}  // namespace melange::ai::claude

// wum.ai's claude-code backend (Melange 0.18): finds Claude Code, runs one `claude -p` job per machine in a Job Object
// and turns its stream-json output into melange.ai events (ai/logic.h parses). The job's only MCP server is
// Melange.exe --mcp --url-file <this game's oasis_url.txt>, so the Oasis token stays out of every command line and of
// every file this code writes: Melange.exe reads the URL file itself. The prompt goes to claude's stdin (it is the
// player's text and could be long); the system prompt and the MCP config are small files in the job's own folder,
// beside (never inside) the empty working folder, so no CLAUDE.md or project setting is ever read.
//
// Threads: everything here runs on a job's worker thread, except Proc::Kill (any thread: the main thread's cancel and
// timeout, and DllMain at exit).
#include "ai/backend_claude.h"

#include <shlobj.h>

#include <cstdio>
#include <thread>

namespace melange::ai::claude {
namespace {
constexpr DWORD kPipeBytes = 65536;
constexpr DWORD kUrlWaitMs = 8000;  // Oasis writes its URL file at the first frame after it starts

bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring EnvW(const wchar_t* name) {
    wchar_t buf[32767];
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n && n < std::size(buf) ? std::wstring(buf, n) : std::wstring();
}

bool WriteUtf8(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const BOOL ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &w, nullptr) && w == text.size();
    CloseHandle(h);
    return ok != FALSE;
}

// A game killed mid-job leaves its job-<pid> folder behind: removes those whose game is gone (only the files this code
// writes there).
void SweepStaleJobDirs(const std::wstring& base) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((base + L"\\job-*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const DWORD pid = wcstoul(fd.cFileName + 4, nullptr, 10);
        if (!pid || pid == GetCurrentProcessId()) continue;
        if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
            const bool alive = WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
            CloseHandle(p);
            if (alive) continue;
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            continue;  // exists, not ours to judge
        }
        const std::wstring dir = base + L"\\" + fd.cFileName;
        for (const wchar_t* leaf : {L"\\mcp.json", L"\\system.txt", L"\\stderr.txt"}) DeleteFileW((dir + leaf).c_str());
        RemoveDirectoryW(dir.c_str());
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

std::string WinError(const char* what, DWORD e) { return std::string(what) + " failed (error " + std::to_string(e) + ")"; }

logic::Out Error(const char* reason, std::string message) {
    logic::Out o;
    o.type = "error";
    o.reason = reason;
    o.message = std::move(message);
    return o;
}
}  // namespace

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------- Proc
Proc::~Proc() {
    if (job_) {
        TerminateJobObject(job_, 1);
        CloseHandle(job_);
    }
    if (proc_) CloseHandle(proc_);
    if (out_) CloseHandle(out_);
}

bool Proc::Start(const std::string& exe, bool viaCmd, const std::vector<std::string>& args, const std::wstring& cwd,
                 const std::string& stdinData, const std::wstring& stderrPath, std::string* err) {
    std::string cmd;
    if (!logic::CommandLine(exe, args, viaCmd, &cmd)) {
        *err = viaCmd ? "the command line is not safe for claude.cmd, or too long" : "the command line is too long";
        return false;
    }
    std::wstring app;
    if (viaCmd) {
        wchar_t sys[MAX_PATH] = {};
        const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (!n || n >= MAX_PATH) {
            *err = "no system folder";
            return false;
        }
        app = std::wstring(sys) + L"\\cmd.exe";
    } else {
        app = Widen(exe);
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
    if (!CreatePipe(&inR, &inW, &sa, kPipeBytes)) {
        *err = WinError("CreatePipe", GetLastError());
        return false;
    }
    if (!CreatePipe(&outR, &outW, &sa, kPipeBytes)) {
        *err = WinError("CreatePipe", GetLastError());
        CloseHandle(inR);
        CloseHandle(inW);
        return false;
    }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);  // the parent's ends stay out of the child
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    HANDLE errH = stderrPath.empty()
                      ? CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr)
                      : CreateFileW(stderrPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    auto closeChildEnds = [&] {
        CloseHandle(inR);
        CloseHandle(outW);
        if (errH != INVALID_HANDLE_VALUE) CloseHandle(errH);
    };
    if (errH == INVALID_HANDLE_VALUE) {
        *err = WinError("CreateFile(stderr)", GetLastError());
        closeChildEnds();
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }

    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof(li))) {
        *err = WinError("CreateJobObject", GetLastError());
        closeChildEnds();
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }

    // Only these three handles reach claude (the game holds many others: sockets, files, its own pipes).
    SIZE_T attrBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrBytes);
    std::vector<char> attrBuf(attrBytes);
    auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    HANDLE inherit[3] = {inR, outW, errH};
    bool attrsOk = InitializeProcThreadAttributeList(attrs, 1, 0, &attrBytes) != FALSE;
    attrsOk = attrsOk && UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit),
                                                   nullptr, nullptr) != FALSE;
    if (!attrsOk) {
        *err = WinError("UpdateProcThreadAttribute", GetLastError());
        closeChildEnds();
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_HIDE;
    si.StartupInfo.hStdInput = inR;
    si.StartupInfo.hStdOutput = outW;
    si.StartupInfo.hStdError = errH;
    si.lpAttributeList = attrs;
    std::wstring wcmd = Widen(cmd);
    std::vector<wchar_t> line(wcmd.begin(), wcmd.end());
    line.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(app.c_str(), line.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
                                            CREATE_UNICODE_ENVIRONMENT,
                                        nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);
    const DWORD createErr = GetLastError();
    DeleteProcThreadAttributeList(attrs);
    closeChildEnds();
    if (!created) {
        *err = WinError("CreateProcess", createErr);
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }
    if (!AssignProcessToJobObject(job_, pi.hProcess)) {
        *err = WinError("AssignProcessToJobObject", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    out_ = outR;
    // The prompt fits the pipe's buffer (kMaxPrompt < kPipeBytes), so this never waits on claude.
    if (!stdinData.empty()) {
        DWORD w = 0;
        WriteFile(inW, stdinData.data(), static_cast<DWORD>(stdinData.size()), &w, nullptr);
    }
    CloseHandle(inW);
    return true;
}

void Proc::Pump(const std::function<void(std::string_view)>& onBytes) {
    if (!out_) return;
    char buf[16384];
    DWORD n = 0;
    while (ReadFile(out_, buf, sizeof(buf), &n, nullptr) && n) onBytes(std::string_view(buf, n));
}

DWORD Proc::Wait(DWORD ms) {
    if (!proc_) return 1;
    if (WaitForSingleObject(proc_, ms) != WAIT_OBJECT_0) return STILL_ACTIVE;
    DWORD code = 1;
    GetExitCodeProcess(proc_, &code);
    return code;
}

void Proc::Kill() {
    killed_ = true;
    if (job_) TerminateJobObject(job_, 1);
}

bool RunCaptured(const std::string& exe, bool viaCmd, const std::vector<std::string>& args, const std::wstring& cwd,
                 DWORD timeoutMs, std::string* out, DWORD* exitCode, std::string* err) {
    Proc p;
    if (!p.Start(exe, viaCmd, args, cwd, {}, {}, err)) return false;
    std::string got;
    std::thread reader([&] {
        p.Pump([&](std::string_view b) {
            if (got.size() < 65536) got.append(b.substr(0, 65536 - got.size()));
        });
    });
    DWORD code = p.Wait(timeoutMs);
    const bool timedOut = code == STILL_ACTIVE;
    p.Kill();  // also whatever it started; stdout closes, so the reader ends
    reader.join();
    *out = std::move(got);
    *exitCode = code;
    if (timedOut) *err = "timed out";
    return !timedOut;
}

std::string Tail(const std::wstring& path, size_t max) {
    std::string s;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0) {
        const LONGLONG from = size.QuadPart > static_cast<LONGLONG>(max) ? size.QuadPart - static_cast<LONGLONG>(max) : 0;
        LARGE_INTEGER at{};
        at.QuadPart = from;
        SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
        s.resize(static_cast<size_t>(size.QuadPart - from));
        DWORD n = 0;
        if (!ReadFile(h, s.data(), static_cast<DWORD>(s.size()), &n, nullptr)) n = 0;
        s.resize(n);
    }
    CloseHandle(h);
    return logic::OneLine(s);
}

// ---------------------------------------------------------------- finding Claude Code
logic::SearchIn SearchFromEnv(const std::string& claudePath) {
    logic::SearchIn in;
    in.userProfile = Narrow(EnvW(L"USERPROFILE"));
    in.path = Narrow(EnvW(L"PATH"));
    in.claudePath = claudePath;
    return in;
}

Detected Detect(const logic::SearchIn& in) {
    Detected d;
    d.path = logic::FindClaude(in, [](const std::string& p) { return FileExists(Widen(p)); });
    if (d.path.empty()) return d;
    d.found = true;
    d.viaCmd = logic::IsCmdShim(d.path);
    std::string out, err;
    DWORD code = 1;
    wchar_t tmp[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH, tmp);
    if (RunCaptured(d.path, d.viaCmd, {"--version"}, tmp, 20000, &out, &code, &err) && code == 0) {
        d.versionText = logic::Clip(logic::OneLine(out), 80);
        d.version = logic::ParseVersion(out);
    }
    return d;
}

// ---------------------------------------------------------------- one job
void RunJob(JobSpec s, std::shared_ptr<JobState> st) {
    struct Exit {
        JobState* st;
        ~Exit() { st->exited = true; }
    } exitGuard{st.get()};
    logic::Stream stream;
    const std::wstring work = s.baseDir + L"\\work";
    const std::wstring jobDir = s.baseDir + L"\\job-" + std::to_wstring(GetCurrentProcessId());
    SweepStaleJobDirs(s.baseDir);
    CreateDirectoryW(work.c_str(), nullptr);
    CreateDirectoryW(jobDir.c_str(), nullptr);
    auto finish = [&](const char* why) {
        std::vector<logic::Out> fin;
        stream.Finish(why, 1, {}, &fin);
        for (auto& o : fin) st->Push(std::move(o));
    };

    // Melange.exe --mcp finds the game through this file; Oasis writes it at the first frame after it starts.
    for (DWORD waited = 0; waited < kUrlWaitMs && !FileExists(s.urlFile) && !st->cancel && !st->timedOut; waited += 100)
        Sleep(100);
    if (st->cancel) return finish("cancelled");
    if (st->timedOut) return finish("timeout");
    if (!FileExists(s.urlFile)) return st->Push(Error("mcp-unreachable", "Oasis is not running, so Claude Code cannot reach the game"));
    if (!FileExists(Widen(s.melangeExe)))
        return st->Push(Error("mcp-unreachable", "Melange.exe is not next to melange.asi, so Claude Code cannot reach the game"));

    const std::wstring mcpPath = jobDir + L"\\mcp.json", sysPath = jobDir + L"\\system.txt", errPath = jobDir + L"\\stderr.txt";
    if (!WriteUtf8(mcpPath, logic::McpConfigJson(s.melangeExe, Narrow(s.urlFile), s.id)) || !WriteUtf8(sysPath, s.system))
        return st->Push(Error("claude-exit", "could not write the job's files in " + Narrow(jobDir)));

    logic::JobArgs a;
    a.model = s.model;
    a.effort = s.effort;
    a.maxTurns = s.maxTurns;
    a.maxBudgetUSD = s.maxBudgetUSD;
    a.mcpConfigPath = Narrow(mcpPath);
    a.systemPath = Narrow(sysPath);
    a.systemText = s.system;
    a.allowed = s.tools;
    // An unreadable version is treated as current: the fallback is for builds known to be older than the verified one.
    a.verified = !s.claude.version.ok || logic::AtLeast(s.claude.version, logic::kVerified);
    a.viaCmd = s.claude.viaCmd;

    auto p = std::make_shared<Proc>();
    std::string err;
    if (!p->Start(s.claude.path, s.claude.viaCmd, logic::ClaudeArgs(a), work, s.prompt, errPath, &err))
        return st->Push(Error("claude-exit", "could not start Claude Code: " + err));
    {
        std::lock_guard lk(st->mx);
        st->proc = p;
    }
    if (st->cancel || st->timedOut) p->Kill();
    logic::Out started;
    started.type = "started";
    started.text = s.model;
    started.turns = static_cast<int>(p->Pid());
    st->Push(std::move(started));

    logic::LineSplitter split;
    auto onLine = [&](std::string_view line) {
        std::vector<logic::Out> outs;
        stream.Feed(line, &outs);
        for (logic::Out& o : outs) {
            if (o.abort) p->Kill();
            st->Push(std::move(o));
        }
    };
    p->Pump([&](std::string_view b) { split.Push(b, onLine); });
    split.Flush(onLine);
    DWORD code = p->Wait(5000);
    if (code == STILL_ACTIVE) {
        p->Kill();
        code = p->Wait(3000);
    }
    const char* why = st->cancel ? "cancelled" : st->timedOut ? "timeout" : "";
    std::vector<logic::Out> fin;
    stream.Finish(why, code, Tail(errPath, 600), &fin);
    for (auto& o : fin) st->Push(std::move(o));
    p->Kill();  // anything claude left behind
    DeleteFileW(sysPath.c_str());
    DeleteFileW(mcpPath.c_str());
}
}  // namespace melange::ai::claude

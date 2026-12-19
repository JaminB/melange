// The helper's end of the capture process: starts it with only its two pipes inherited, reads records until told to stop,
// and makes sure it is gone afterwards (a job object also takes it down with the helper).
#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#include "launcher/phone/video.h"

namespace melange::launcher::phone {
namespace {
constexpr DWORD kQuietMs = 8000;   // a capture that says nothing this long has hung (a driver): it is killed
constexpr DWORD kStartMs = 7000;   // or before its first picture, this long (it gives up on a window itself after 4 s)
constexpr int kEncoders = 6;       // at most this many are tried

class Child : public VideoSource {
public:
    // `first`: the encoder that worked last time, kept by the factory.
    Child(std::wstring exe, std::wstring gameDir, std::shared_ptr<std::atomic<int>> first)
        : exe_(std::move(exe)), game_(std::move(gameDir)), first_(std::move(first)), encoder_(*first_) {}

    ~Child() override {
        Say("stop\n");
        {
            std::lock_guard lk(mx_);
            stop_ = true;   // under the lock: the reader starts no other child after this
            Close(&in_);
        }
        if (process_ && WaitForSingleObject(process_, 1000) != WAIT_OBJECT_0) TerminateProcess(process_, 1);
        if (reader_.joinable()) reader_.join();
        Close(&out_);
        Close(&process_);
        Close(&job_);
    }

    bool Start(int kbps, Sink sink) override {
        sink_ = std::move(sink);
        kbps_ = kbps;
        if (!Spawn()) return false;
        reader_ = std::thread([this] { Read(); });
        return true;
    }

    void Keyframe() override { Say("key\n"); }
    void Bitrate(int kbps) override { Say("rate " + std::to_string(kbps) + "\n"); }

private:
    bool Spawn() {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE childIn = nullptr, childOut = nullptr;
        if (!CreatePipe(&childIn, &in_, &sa, 4096) || !CreatePipe(&out_, &childOut, &sa, 1u << 20)) {
            Close(&childIn);
            return false;
        }
        SetHandleInformation(in_, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_, HANDLE_FLAG_INHERIT, 0);
        std::wstring dir = game_;
        if (!dir.empty() && dir.back() == L'\\') dir += L'\\';   // it would escape the closing quote
        std::wstring cmd = L"\"" + exe_ + L"\" --phone-capture --game \"" + dir + L"\" --kbps " + std::to_wstring(kbps_) + L" --encoder " + std::to_wstring(encoder_);

        // Only these two handles go to the child, whatever else is inheritable.
        HANDLE inherit[] = {childIn, childOut};
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::string attrs(size, '\0');
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childIn;
        si.StartupInfo.hStdOutput = childOut;
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
        PROCESS_INFORMATION pi{};
        bool ok = false;
        if (InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size)) {
            ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr, nullptr) &&
                 CreateProcessW(exe_.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                nullptr, nullptr, &si.StartupInfo, &pi);
            DeleteProcThreadAttributeList(si.lpAttributeList);
        }
        CloseHandle(childIn);
        CloseHandle(childOut);
        if (!ok) return false;
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job_ && SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limit, sizeof limit)) AssignProcessToJobObject(job_, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        return true;
    }

    static void Close(HANDLE* h) {
        if (*h) CloseHandle(*h);
        *h = nullptr;
    }
    void Say(const std::string& line) {
        std::lock_guard lk(mx_);
        DWORD n = 0;
        if (in_) WriteFile(in_, line.data(), static_cast<DWORD>(line.size()), &n, nullptr);
    }

    // Reads the child to its end. Until the first picture, an encoder that fails, crashes or hangs is passed over: a new
    // child tries the next one (the last is the software encoder, after which the child says "failed").
    void Read() {
        for (;;) {
            std::string why = ReadChild();
            if (stop_) return;
            if (why != "next" || sent_ || encoder_ + 1 >= kEncoders) {
                if (why == "next") why = "failed";
                if (why == "failed") *first_ = 0;
                return sink_({Event::Kind::Stopped, why, 0});
            }
            ++encoder_;
            sink_({Event::Kind::Note, "trying the next encoder", 0});
            std::lock_guard lk(mx_);
            // Stopping: the destructor ends this child and uses its handles, and the sink is no longer called.
            if (stop_) return;
            TerminateProcess(process_, 1);
            Close(&in_);
            Close(&out_);
            Close(&process_);
            Close(&job_);
            if (!Spawn()) return sink_({Event::Kind::Stopped, why, 0});
        }
    }

    std::string ReadChild() {
        std::string buf;
        ULONGLONG heard = GetTickCount64();
        std::string why = "next";   // what a child that just dies means
        while (!stop_) {
            DWORD ready = 0;
            if (!PeekNamedPipe(out_, nullptr, 0, nullptr, &ready, nullptr)) break;
            if (!ready) {
                if (GetTickCount64() - heard > (sent_ ? kQuietMs : kStartMs)) {
                    TerminateProcess(process_, 1);
                    break;
                }
                Sleep(2);
                continue;
            }
            const size_t at = buf.size();
            buf.resize(at + ready);
            DWORD got = 0;
            if (!ReadFile(out_, buf.data() + at, ready, &got, nullptr)) break;
            buf.resize(at + got);
            heard = GetTickCount64();
            while (buf.size() >= kVideoHeader) {
                uint32_t size;
                uint64_t pts;
                std::memcpy(&size, buf.data(), 4);
                std::memcpy(&pts, buf.data() + 5, 8);
                const char type = buf[4];
                if (size > kVideoMaxUnit) {
                    TerminateProcess(process_, 1);
                    buf.clear();
                    break;
                }
                if (buf.size() < kVideoHeader + size) break;
                std::string payload = buf.substr(kVideoHeader, size);
                buf.erase(0, kVideoHeader + size);
                if (type == 'F' && !sent_) {
                    sent_ = true;
                    *first_ = encoder_;
                }
                if (type == 'F') sink_({Event::Kind::Unit, std::move(payload), pts});
                else if (type == 'S') sink_({Event::Kind::Note, std::move(payload), 0});
                else if (type == 'M') sink_({Event::Kind::Minimised, std::move(payload), 0});
                else if (type == 'X') why = payload;
            }
        }
        // A stream that stops after pictures without saying why is a failure, not a reason to switch.
        return sent_ && why == "next" ? "failed" : why;
    }

    std::wstring exe_, game_;
    HANDLE in_ = nullptr, out_ = nullptr, process_ = nullptr, job_ = nullptr;
    std::thread reader_;
    std::atomic<bool> stop_{false};
    std::mutex mx_;   // the child's handles while it is replaced
    Sink sink_;
    int kbps_ = 0;
    bool sent_ = false;
    std::shared_ptr<std::atomic<int>> first_;
    int encoder_ = 0;
};
}  // namespace

VideoFactory CaptureVideo(std::wstring exe, std::wstring gameDir) {
    return [exe = std::move(exe), game = std::move(gameDir), first = std::make_shared<std::atomic<int>>(0)]() -> std::unique_ptr<VideoSource> {
        return std::make_unique<Child>(exe, game, first);
    };
}
}  // namespace melange::launcher::phone

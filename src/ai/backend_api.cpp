// wum.ai's Messages API backend (backend_api.h): the I/O around ai/api_logic.h's Machine. Worker thread only, except
// the CallAsync completions, which run on the main thread (registry::PumpMain) and only fill a shared answer slot.
#include "ai/backend_api.h"

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

#include "melange/mcp.h"
#include "store/fetch.h"

namespace melange::ai::apibackend {
namespace {
namespace fetch = melange::store::fetch;

// The answers of one Tools action: filled by CallAsync completions on the main thread, read by the worker.
struct Answers {
    std::mutex mx;
    std::condition_variable cv;
    std::vector<api::ToolAnswer> got;
};

class WinIo final : public api::Io {
public:
    WinIo(const JobSpec& s, claude::JobState& st, std::shared_ptr<fetch::Abort> abort)
        : spec_(s), st_(st), abort_(std::move(abort)) {}

    void Post(const api::HttpReq& req, api::HttpResp* out) override {
        fetch::HttpRequest rq;
        rq.method = "POST";
        rq.headers = req.headers;
        rq.body = req.body;
        fetch::Options o;
        o.cap = api::kResponseCap;
        o.totalMs = spec_.totalMs;
        o.stallMs = api::kStallMs;
        o.registerActive = false;  // the Store's CancelActive must not end it
        o.abort = abort_.get();
        o.allowLoopbackHttp = spec_.allowLoopbackHttp;
        o.userAgent = "Melange";
        fetch::HttpResponse resp;
        std::string err;
        out->transportOk = fetch::Send(req.url, rq, &resp, o, &err);
        // The copy of the key made for this request is wiped.
        for (auto& [k, v] : rq.headers)
            if (k == "x-api-key") SecureZeroMemory(v.data(), v.size());
        out->error = std::move(err);
        out->status = resp.status;
        out->body = std::move(resp.body);
        out->retryAfter = std::move(resp.retryAfter);
    }

    std::vector<api::ToolAnswer> RunTools(const std::vector<api::ToolCall>& calls) override {
        auto ans = std::make_shared<Answers>();
        melange::mcp::CallOptions opt;
        opt.caller = "lobby-prompt";
        opt.job = std::to_string(spec_.id);
        for (const api::ToolCall& c : calls) {
            const std::string id = c.id;
            melange::mcp::CallAsync(
                c.name, c.inputJson,
                [ans, id](melange::mcp::ToolResult r) {
                    api::ToolAnswer a;
                    a.id = id;
                    a.isError = r.isError;
                    a.text = !r.text.empty() ? std::move(r.text) : std::move(r.structuredJson);
                    for (melange::mcp::Image& i : r.images) a.images.emplace_back(std::move(i.mimeType), std::move(i.data));
                    {
                        std::lock_guard lk(ans->mx);
                        ans->got.push_back(std::move(a));
                    }
                    ans->cv.notify_all();
                },
                opt);
        }
        std::unique_lock lk(ans->mx);
        while (ans->got.size() < calls.size() && !Stopped()) ans->cv.wait_for(lk, std::chrono::milliseconds(100));
        return ans->got;
    }

    bool Sleep(uint32_t ms) override {
        const ULONGLONG until = GetTickCount64() + ms;
        while (GetTickCount64() < until) {
            if (Stopped()) return false;
            ::Sleep(50);
        }
        return !Stopped();
    }

    const char* Stopped() override {
        if (st_.cancel) return "cancelled";
        if (st_.timedOut) return "timeout";
        return nullptr;
    }

    void Emit(logic::Out o) override { st_.Push(std::move(o)); }

private:
    const JobSpec& spec_;
    claude::JobState& st_;
    std::shared_ptr<fetch::Abort> abort_;
};
}  // namespace

bool PrivateBuild() {
#ifdef MELANGE_PRIVATE_BUILD
    return true;
#else
    return false;
#endif
}

std::string DevApiBase(const std::string& configured) {
    if (!PrivateBuild()) return {};
    return api::ValidDevBase(configured) ? configured : std::string();
}

void RunJob(JobSpec s, std::shared_ptr<claude::JobState> st) {
    struct Exit {
        claude::JobState* st;
        ~Exit() { st->exited = true; }
    } exitGuard{st.get()};
    auto abort = std::make_shared<fetch::Abort>();
    {
        std::lock_guard lk(st->mx);
        st->stop = [abort] { abort->Fire(); };
    }
    if (st->cancel || st->timedOut) abort->Fire();
    WinIo io(s, *st, abort);
    api::Machine m(std::move(s.spec));
    api::Drive(m, io);
    {
        std::lock_guard lk(st->mx);
        st->stop = nullptr;
    }
}
}  // namespace melange::ai::apibackend

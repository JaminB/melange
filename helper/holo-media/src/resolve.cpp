#include "resolve.h"

#include <thread>
#include <vector>

#include "log.h"
#include "mpv_opts.h"
#include "resolve_logic.h"
#include "sandbox.h"
#include "util.h"

namespace holo {
namespace pipe = melange::media::pipe;
namespace proto = melange::media::proto;
namespace url = melange::media::url;

namespace {
constexpr int kMaxRunning = 8;
// Answer before the core's own 30 s timeout, so the mod sees "timeout" and not a dropped request.
constexpr uint32_t kTimeoutMs = proto::kResolveTimeoutMs - 2000;
constexpr size_t kMaxStdout = 48u << 20, kMaxStderr = 64u << 10;
}  // namespace

void Resolver::Start(const pipe::ResolveCmd& cmd) {
    pipe::ResolvedEvt r;
    r.rid = cmd.rid;
    // The decoder did all of this; again, before a process starts.
    std::vector<std::wstring> argv;
    url::Kind kind = url::Kind::YouTube;
    std::string what;
    if (cmd.url.empty()) {
        const std::string q = url::CleanTitle(cmd.q, proto::kMaxSearchBytes);
        if (q.empty() || cmd.n < 1 || cmd.n > proto::kMaxSearchResults) {
            r.error = proto::err::kYtdlp;
            r.message = "not a search";
            send_(pipe::Message{r});
            return;
        }
        argv = opts::SearchArgv(ytdlp_, deno_, Wide(q), cmd.n);
        what = "search";
    } else {
        url::Classified c;
        if (!url::Classify(cmd.url, &c, url::Options{true}) || !*opts::Extractors(c.kind)) {
            r.error = proto::err::kYtdlp;
            r.message = "not a link yt-dlp resolves";
            send_(pipe::Message{r});
            return;
        }
        kind = c.kind;
        argv = opts::ResolveArgv(ytdlp_, deno_, Wide(c.url), kind);
        what = url::KindName(kind);
    }
    if (running_.load() >= kMaxRunning) {
        r.error = proto::err::kYtdlp;
        r.message = "too many resolves at once";
        send_(pipe::Message{r});
        return;
    }
    ++running_;
    std::thread([this, r, kind, what, argv = std::move(argv)]() mutable {
        const double t0 = QpcMs();
        const auto res = sandbox::Run(argv, cwd_, kTimeoutMs, kMaxStdout, kMaxStderr);
        if (!res.started) {
            r.error = proto::err::kYtdlp;
            r.message = url::CleanName(res.why, proto::kMaxMessageBytes);
        } else if (res.timedOut) {
            r.error = proto::err::kTimeout;
        } else if (res.exitCode == 0 && resolve::ParseOutput(res.out, &r, kind)) {
            resolve::FitLine(&r);
        } else {
            r.items.clear();
            r.title.clear();
            r.error = res.exitCode == 0 ? std::string(proto::err::kYtdlp) : resolve::ErrorCode(res.err);
            r.message = resolve::ErrorMessage(res.err);
        }
        HLOG("resolve %u (%s): %s, %zu item(s), %.0f ms, exit %d%s%s", r.rid, what.c_str(), r.error.empty() ? "ok" : r.error.c_str(),
             r.items.size(), QpcMs() - t0, res.exitCode, r.message.empty() ? "" : ": ", r.message.c_str());
        send_(pipe::Message{r});
        --running_;
    }).detach();
}
}  // namespace holo

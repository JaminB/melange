// spawns.report: the safe-spawn solver's report (spawns/spawns.h, docs/rules.md "Safe spawns") of the match playing,
// else of the last match that ran it in this session. Read only; main thread.
#include <string>

#include "melange/oasis.h"
#include "oasis/providers.h"
#include "spawns/spawns.h"

namespace melange::oasis::providers {
namespace {
void ReportRpc(const Call&, Result& r, void*) {
    const std::string rep = spawns::ReportJson();
    r.json = rep.empty() ? std::string("{\"report\":null}") : "{\"report\":" + rep + "}";
}
}  // namespace

void InstallSpawns() { AddMethod("spawns.report", &ReportRpc, nullptr, kRpcGameOnly); }
}  // namespace melange::oasis::providers

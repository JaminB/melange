// netfeed consent (Melange 0.18.0), in the style of the Deep Desert modal (mods/consent.cpp).
//
// A client-only mod with spice.json network.sources may fetch nothing until the player answers the consent modal for
// it: Allow, or Keep offline. The answer is kept in thumper-state.json ("network") with a grant hash over the
// per-install salt, the mod id, its authors and its sorted sources (netfeed/logic.h GrantHash), so a new author or a
// changed source list asks again. High-risk sources are separate checkboxes in the modal, unchecked by default; they
// are global ([NetFeeds] Allow.<id>), because the risk is the endpoint's, not the mod's.
//
// The modal opens when a network mod becomes active (enabled at the menu, by the Store, from Oasis or Melange.exe
// before the launch) without a matching answer, or when an active mod's grant changes; in a match it waits until the
// match is over. It is drawn by the Thumper/Network panel, which the pump opens together with the overlay, and the pump
// hides both again once every queued question is answered if it was the one that showed them.
#include "netfeed/consent.h"

#include <imgui.h>

#include <algorithm>
#include <ctime>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "melange/jlog.h"
#include "melange/lua.h"
#include "melange/mods.h"
#include "melange/overlay.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "mods/thumper_internal.h"
#include "netfeed/logic.h"
#include "netfeed/registry.h"

namespace melange::netfeed::consent {
namespace {
constexpr const char kPanelId[] = "thumper.network";
constexpr const char kModalTitle[] = "Network access##netfeed";

// What the panel and the modal need of one network mod, rebuilt from Thumper's entries on every mods::OnChange.
struct ModNet {
    std::string id, name, version, authors;
    std::vector<std::string> sources, dropped;
    std::string grantHash;
    bool active = false;  // loading this session
};
std::map<std::string, ModNet> g_mods;
bool g_built = false;

std::deque<std::string> g_queue;  // mods waiting for the modal
std::map<std::string, std::string> g_askedHash;  // the grant hash each mod was last asked about
std::map<std::string, bool> g_wasActive;          // each mod's sessionActive at the previous rebuild
std::set<std::string> g_review;   // queued by Review in the panel: asked even when already answered
std::map<std::string, Answer> g_last;  // the answer each mod was last told (melange.net)
std::string g_current;                 // the mod the open modal asks about
bool g_currentReview = false;          // the open modal was asked for by Review (it stays open when already answered)
bool g_openPopup = false, g_modalOpen = false;
bool g_shownOverlay = false, g_shownPanel = false;  // the pump showed them, so it hides them
std::map<std::string, bool> g_highRiskChecks;       // the modal's checkboxes, per source id

std::string NowIso() {
    time_t t = time(nullptr);
    tm utc{};
    gmtime_s(&utc, &t);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buf;
}

std::string AllowKey(const char* id) { return std::string("Allow.") + id; }

Answer Compute(const ModNet& m) {
    auto& recs = thumper::Live().network;
    auto it = recs.find(m.id);
    if (it == recs.end() || it->second.grantHash != m.grantHash) return Answer::Pending;
    return it->second.state == "allowed" ? Answer::Allowed : it->second.state == "offline" ? Answer::Offline : Answer::Pending;
}

void Tell(const std::string& id, Answer a) {
    auto it = g_last.find(id);
    if (it != g_last.end() && it->second == a) return;
    g_last[id] = a;
    const std::string payload = std::string("{\"type\":\"consent\",\"state\":\"") + Name(a) + "\"}";
    lua::PostEventTo(id.c_str(), "melange.net", payload.c_str());
}

void Ask(const std::string& id) {
    for (const std::string& q : g_queue)
        if (q == id) return;
    if (g_current == id && g_modalOpen) return;
    g_queue.push_back(id);
}

void Rebuild() {
    g_built = true;
    std::map<std::string, ModNet> next;
    for (const thumper::Entry& e : thumper::Snapshot()) {
        const spice::Manifest& m = e.manifest;
        if (!m.netDeclared || m.netSources.empty()) continue;
        ModNet n;
        n.id = m.id;
        n.name = m.name.empty() ? m.id : m.name;
        n.version = m.version;
        n.authors = e.authorsJoined;
        n.sources = m.netSources;
        n.dropped = m.netDropped;
        n.grantHash = GrantHash(thumper::GrantSalt(), m.id, m.authors, m.netSources);
        n.active = e.sessionActive;
        next[n.id] = std::move(n);
    }
    g_mods.swap(next);
    // Asked when a mod becomes active (enabled, or found enabled at the launch) without a matching answer, and when an
    // active mod's grant changes (authors, sources). Not after a Revoke: the panel's Review asks again.
    std::map<std::string, bool> active;
    for (const auto& [id, n] : g_mods) {
        const Answer a = Compute(n);
        active[id] = n.active;
        if (n.active) Tell(id, a);
        const bool becameActive = n.active && !g_wasActive[id];
        const bool newGrant = g_askedHash[id] != n.grantHash;
        if (n.active && a == Answer::Pending && (becameActive || newGrant)) {
            g_askedHash[id] = n.grantHash;
            LOG_INFO("[netfeed] %s declares %zu network source(s) without a matching answer: asking", id.c_str(), n.sources.size());
            Ask(id);
        }
    }
    g_wasActive.swap(active);
}

void OnModsChanged(void*) { Rebuild(); }

void Decide(const std::string& id, Answer a) {
    auto it = g_mods.find(id);
    if (it == g_mods.end()) return;
    if (a == Answer::Pending) {
        thumper::Live().network.erase(id);
    } else {
        thumper::NetConsentRecord r;
        r.state = a == Answer::Allowed ? "allowed" : "offline";
        r.grantHash = it->second.grantHash;
        r.at = NowIso();
        thumper::Live().network[id] = r;
    }
    thumper::Save();
    jlog::Rec("netfeed", jlog::Level::Info, a == Answer::Allowed ? "consent_allow" : a == Answer::Offline ? "consent_offline" : "consent_revoke")
        .Str("id", id)
        .Uint("sources", static_cast<uint32_t>(it->second.sources.size()));
    LOG_INFO("[netfeed] %s: network %s", id.c_str(), Name(a));
    Tell(id, a);
}

void SetHighRisk(const char* sourceId, bool on) {
    const std::string key = AllowKey(sourceId);
    config::SetString("NetFeeds", key.c_str(), on ? "1" : "0");
    jlog::Rec("netfeed", jlog::Level::Info, on ? "high_risk_on" : "high_risk_off").Str("source", sourceId);
}

void CloseShown() {
    if (!g_queue.empty()) return;
    if (g_shownPanel) overlay::OpenPanel(kPanelId, false);
    if (g_shownOverlay) overlay::SetVisible(false);
    g_shownPanel = g_shownOverlay = false;
}

// The next queued question, once no modal is open and no match runs.
void Pump() {
    if (!g_built) Rebuild();
    if (g_modalOpen || g_openPopup || g_queue.empty() || sim::InMatch()) return;
    while (!g_queue.empty()) {
        const std::string id = g_queue.front();
        auto it = g_mods.find(id);
        if (it != g_mods.end() && it->second.active && (g_review.count(id) || Compute(it->second) == Answer::Pending)) break;
        g_review.erase(id);
        g_queue.pop_front();  // answered meanwhile (another window, the test verb) or gone
    }
    if (g_queue.empty()) {
        CloseShown();
        return;
    }
    g_current = g_queue.front();
    g_queue.pop_front();
    g_currentReview = g_review.erase(g_current) != 0;
    g_highRiskChecks.clear();
    for (const std::string& s : g_mods[g_current].sources)
        if (const Source* src = FindSource(s); src && HighRisk(*src))
            g_highRiskChecks[s] = config::GetBool("NetFeeds", AllowKey(src->id).c_str(), false);
    g_openPopup = true;
    // The pump shows the overlay and the panel only when the player is not looking at the overlay already, and then
    // hides both again; a panel the player opened stays open.
    if (!overlay::Visible()) {
        overlay::SetVisible(true);
        g_shownOverlay = true;
        if (overlay::OpenPanel(kPanelId, true)) g_shownPanel = true;
    } else {
        overlay::OpenPanel(kPanelId, true);
    }
}

void DrawModal() {
    if (g_openPopup) {
        ImGui::OpenPopup(kModalTitle);
        g_openPopup = false;
        g_modalOpen = true;
    }
    if (!g_modalOpen) return;
    ImGui::SetNextWindowSize(ImVec2(540, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kModalTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        // ImGui dropped the popup without an answer: put the question back at the front, the pump reopens it.
        g_modalOpen = false;
        if (!g_current.empty()) g_queue.push_front(g_current);
        g_current.clear();
        return;
    }
    auto it = g_mods.find(g_current);
    if (it == g_mods.end()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        g_modalOpen = false;
        CloseShown();
        return;
    }
    const ModNet& m = it->second;
    if (!g_currentReview && Compute(m) != Answer::Pending) {
        // Answered elsewhere while the modal was open (the netfeed.consent test verb, another window): close it, or it
        // keeps the overlay capturing the keyboard.
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        g_modalOpen = false;
        g_current.clear();
        CloseShown();
        return;
    }
    ImGui::PushTextWrapPos(520.f);
    ImGui::TextWrapped("%s wants to fetch public data from the internet. Melange does the fetching, only from these "
                       "reviewed sources:",
                       m.name.c_str());
    ImGui::TextDisabled("%s  v%s  by %s", m.id.c_str(), m.version.c_str(), m.authors.empty() ? "unknown" : m.authors.c_str());
    ImGui::Spacing();
    bool anyHigh = false;
    for (const std::string& s : m.sources) {
        const Source* src = FindSource(s);
        if (!src) continue;
        if (HighRisk(*src)) {
            anyHigh = true;
            continue;
        }
        ImGui::BulletText("%s  (%s)%s", src->name, src->host, src->risk == Risk::Medium ? "  - terms allow personal use only" : "");
    }
    if (anyHigh) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.f, 0.75f, 0.3f, 1.f), "High-risk sources: off unless you turn them on (for every mod)");
        for (const std::string& s : m.sources) {
            const Source* src = FindSource(s);
            if (!src || !HighRisk(*src)) continue;
            bool on = g_highRiskChecks[s];
            const std::string label = std::string(src->name) + "  (" + src->host + ")##hr_" + s;
            if (ImGui::Checkbox(label.c_str(), &on)) g_highRiskChecks[s] = on;
            ImGui::Indent();
            ImGui::TextDisabled("An unofficial endpoint: its terms allow personal use only, and it may stop working.");
            ImGui::Unindent();
        }
    }
    ImGui::Spacing();
    ImGui::TextWrapped("These hosts see your IP address and the queries %s makes (for example ticker symbols). Melange sends "
                       "them no game data, Steam ID or user name, and the mod never talks to the network itself.",
                       m.name.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    bool done = false;
    if (ImGui::Button("Allow", ImVec2(120, 0))) {
        for (const auto& [s, on] : g_highRiskChecks) SetHighRisk(s.c_str(), on);
        Decide(m.id, Answer::Allowed);
        done = true;
    }
    const ImVec2 allowMin = ImGui::GetItemRectMin(), allowMax = ImGui::GetItemRectMax();
    ImGui::SameLine();
    if (ImGui::Button("Keep offline", ImVec2(160, 0))) {
        Decide(m.id, Answer::Offline);
        done = true;
    }
    const ImVec2 offMin = ImGui::GetItemRectMin(), offMax = ImGui::GetItemRectMax();
    // Once per question, where the buttons are (client pixels): the modal is shown, and a harness can click it. Logged at
    // the modal's third frame, once the auto-resized window has its size and its centred position.
    static std::string s_logged;
    static int s_frames = 0;
    const std::string key = m.id + "|" + m.grantHash;
    if (s_logged != key && ++s_frames >= 3) {
        s_logged = key;
        s_frames = 0;
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        LOG_INFO("[netfeed] consent modal shown for %s (%zu sources): window %.0f,%.0f %.0fx%.0f; Allow at %.0f,%.0f; "
                 "Keep offline at %.0f,%.0f",
                 m.id.c_str(), m.sources.size(), wp.x, wp.y, ws.x, ws.y, (allowMin.x + allowMax.x) / 2, (allowMin.y + allowMax.y) / 2,
                 (offMin.x + offMax.x) / 2, (offMin.y + offMax.y) / 2);
        jlog::Rec("netfeed", jlog::Level::Info, "consent_shown").Str("id", m.id);
    }
    if (done) {
        s_logged.clear();
        s_frames = 0;
    }
    ImGui::TextDisabled("You can change this later in Thumper/Network.");
    if (done) {
        ImGui::CloseCurrentPopup();
        g_modalOpen = false;
        g_current.clear();
    }
    ImGui::EndPopup();
    if (done) CloseShown();
}

void DrawPanel(void*) {
    if (g_mods.empty()) ImGui::TextDisabled("No mod declares network sources.");
    for (const auto& [id, m] : g_mods) {
        ImGui::PushID(id.c_str());
        const Answer a = Compute(m);
        ImGui::Text("%s", m.name.c_str());
        ImGui::SameLine();
        const ImVec4 col = a == Answer::Allowed ? ImVec4(0.55f, 0.9f, 0.55f, 1.f)
                         : a == Answer::Offline ? ImVec4(0.6f, 0.6f, 0.6f, 1.f)
                                                : ImVec4(1.f, 0.75f, 0.3f, 1.f);
        ImGui::TextColored(col, "%s", a == Answer::Allowed ? "allowed" : a == Answer::Offline ? "offline" : "not answered");
        ImGui::SameLine();
        if (ImGui::SmallButton("Review")) {
            g_review.insert(id);
            Ask(id);
        }
        if (a == Answer::Allowed || a == Answer::Offline) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Revoke")) Decide(id, Answer::Pending);
        }
        ImGui::Indent();
        std::string list;
        for (const std::string& s : m.sources) {
            const Source* src = FindSource(s);
            list += (list.empty() ? "" : ", ") + s + (src ? std::string(" (") + src->host + ")" : std::string());
        }
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextDisabled("%s", list.c_str());
        if (!m.dropped.empty()) {
            std::string d;
            for (const std::string& s : m.dropped) d += (d.empty() ? "" : ", ") + s;
            ImGui::TextDisabled("not in this Melange's registry (ignored): %s", d.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::Unindent();
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::TextUnformatted("High-risk sources (every mod):");
    for (int i = 0; i < SourceCount(); ++i) {
        const Source& s = SourceAt(i);
        if (!HighRisk(s) || s.internal) continue;
        bool on = config::GetBool("NetFeeds", AllowKey(s.id).c_str(), false);
        const std::string label = std::string(s.name) + "  (" + s.host + ")##panel_" + s.id;
        if (ImGui::Checkbox(label.c_str(), &on)) SetHighRisk(s.id, on);
    }
    // Pump() moves the next question into the modal; a Review click must be able to open it here, the overlay is up.
    if (!g_modalOpen && !g_openPopup && !g_queue.empty()) Pump();
    DrawModal();
}

// netfeed.consent <mod> allow|offline|reset: answers (or forgets) for the harness without the modal.
bool VerbConsent(std::string_view args, void*) {
    const size_t sp = args.find(' ');
    if (sp == std::string_view::npos) return false;
    const std::string id(args.substr(0, sp));
    std::string_view what = args.substr(sp + 1);
    while (!what.empty() && what.back() == ' ') what.remove_suffix(1);
    if (!g_built) Rebuild();
    if (!g_mods.count(id)) {
        LOG_WARN("[netfeed] netfeed.consent: %s declares no network sources", id.c_str());
        return false;
    }
    if (what == "allow") Decide(id, Answer::Allowed);
    else if (what == "offline") Decide(id, Answer::Offline);
    else if (what == "reset") Decide(id, Answer::Pending);
    else return false;
    return true;
}
}  // namespace

const char* Name(Answer a) {
    switch (a) {
        case Answer::Pending: return "pending";
        case Answer::Allowed: return "allowed";
        case Answer::Offline: return "offline";
        default: return "none";
    }
}

Answer For(const std::string& mod) {
    if (!g_built) Rebuild();
    auto it = g_mods.find(mod);
    if (it == g_mods.end()) return Answer::None;
    return Compute(it->second);
}

std::vector<std::string> Sources(const std::string& mod) {
    if (!g_built) Rebuild();
    auto it = g_mods.find(mod);
    return it == g_mods.end() ? std::vector<std::string>() : it->second.sources;
}

std::vector<std::string> ModsUsing(const std::string& source) {
    if (!g_built) Rebuild();
    std::vector<std::string> out;
    for (const auto& [id, n] : g_mods)
        if (n.active && std::find(n.sources.begin(), n.sources.end(), source) != n.sources.end()) out.push_back(id);
    return out;
}

void Install() {
    overlay::AddPanel(kPanelId, "Thumper/Network", &DrawPanel, nullptr);
    mods::OnChange(&OnModsChanged, nullptr);
    events::Subscribe(events::Event::Frame, [] { Pump(); });
    testcmd::Register("netfeed.consent", &VerbConsent);
}
}  // namespace melange::netfeed::consent

// The secure-entry overlay modal (melange::secrets::RequestEntry) and the game-side ini helpers for secret keys.
// The typed text lives in one zeroed buffer here: it goes to DPAPI and Melange.ini (or to a C++ accept hook) and
// nowhere else. Lua, the bus, the logs, jlog and RPC replies never see it; only the result (saved, cleared, cancelled)
// is reported. A debug verb, secrets.debug, exercises it in the real game.
#include <windows.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <regex>
#include <string>

#include "core/config.h"
#include "core/log.h"
#include "core/module.h"
#include "core/secrets.h"
#include "render/internal.h"
#include "melange/overlay.h"
#include "melange/testcmd.h"

namespace melange::secrets {
namespace {
constexpr size_t kBuf = 420;  // 400 characters plus room for the terminator and a paste that is too long

std::mutex g_claimMx;
bool g_claimed = false;  // a request is open or opening (guarded by g_claimMx)
std::atomic<bool> g_active{false};  // published to the main thread once the request below is complete

// Everything below is written by RequestEntry before g_active is set and then belongs to the main thread.
EntryRequest g_req;
std::regex g_re;
bool g_hasRe = false;
bool g_prevVisible = false, g_prevCapture = false;
bool g_opened = false, g_focus = false;
char g_buf[kBuf];
ImGuiID g_inputId = 0;
std::string g_error;
int g_debugAuto = 0;  // secrets.debug: 1 fill and Save, 2 Clear, 3 Cancel, each pressed by itself at frame 5
int g_frames = 0;

constexpr const char* kDebugDummy = "F02-DUMMY-VALUE-9f3a";  // not an sk-ant-/dpapi: pattern, so a grep for it means something

bool Valid(const char* text) {
    const size_t n = strlen(text);
    if (n == 0 || n > 400) return false;
    return !g_hasRe || std::regex_match(text, text + n, g_re);
}

void WipeImGuiCopies() {
    // ImGui keeps its own copy of an edited text: the active state and the "just deactivated" snapshot.
    ImGui::ClearActiveID();
    if (ImGuiContext* g = ImGui::GetCurrentContext()) {
        g->InputTextState.ClearFreeMemory();
        g->InputTextDeactivatedState.ClearFreeMemory();
    }
}

void Finish(EntryResult r) {
    SecureZeroMemory(g_buf, sizeof(g_buf));
    WipeImGuiCopies();
    const EntryRequest req = g_req;  // the callback may open the next request
    if (!g_prevVisible) overlay::SetVisible(false);
    else if (!g_prevCapture) overlay::SetCapture(false);
    g_error.clear();
    g_debugAuto = 0;
    g_req = EntryRequest{};
    g_hasRe = false;
    g_active.store(false, std::memory_order_release);
    {
        std::lock_guard lk(g_claimMx);
        g_claimed = false;
    }
    LOG_INFO("[secrets] entry '%s' closed: %s", req.title.c_str(),
             r == EntryResult::Saved ? "saved" : r == EntryResult::Cleared ? "cleared" : "cancelled");
    if (req.done) req.done(r, req.user);
}

// Save: the validated text goes to the accept hook or to DPAPI and the ini. False keeps the modal open.
bool Commit() {
    const std::string text(g_buf);
    bool ok = true;
    if (g_req.accept) {
        ok = g_req.accept(text, g_req.user);
        if (!ok) g_error = g_req.rejectMessage.empty() ? g_req.validationMessage : g_req.rejectMessage;
    }
    if (ok && !g_req.section.empty() && !g_req.key.empty()) {
        ok = SetConfigSecret(g_req.section.c_str(), g_req.key.c_str(), text);
        if (!ok) g_error = "Windows could not protect the value; nothing was saved.";
    }
    return ok;
}
}  // namespace

std::string GetConfigSecret(const char* section, const char* key) {
    std::string plain;
    if (!Unprotect(config::GetString(section, key, ""), &plain)) return {};
    return plain;
}

bool SetConfigSecret(const char* section, const char* key, std::string_view plain) {
    std::string stored;
    if (!Protect(plain, &stored)) return false;
    config::SetString(section, key, stored.c_str());
    return true;
}

bool EntryActive() { return g_active.load(std::memory_order_acquire); }

bool RequestEntry(const EntryRequest& req) {
    if (!overlay::Installed()) return false;
    std::regex re;
    bool hasRe = false;
    if (!req.validationRegex.empty()) {
        try {
            re = std::regex(req.validationRegex, std::regex::ECMAScript);
            hasRe = true;
        } catch (const std::regex_error&) {
            LOG_WARN("[secrets] entry '%s': the validation pattern is not a valid regex", req.title.c_str());
            return false;
        }
    }
    {
        std::lock_guard lk(g_claimMx);
        if (g_claimed) return false;
        g_claimed = true;
    }
    const bool wasVisible = overlay::Visible(), wasCapture = overlay::Capturing();
    overlay::SetVisible(true);
    if (!overlay::Visible()) {  // the overlay is disabled for this session
        std::lock_guard lk(g_claimMx);
        g_claimed = false;
        return false;
    }
    g_req = req;
    g_re = std::move(re);
    g_hasRe = hasRe;
    g_prevVisible = wasVisible;
    g_prevCapture = wasCapture;
    g_opened = false;
    g_focus = true;
    g_frames = 0;
    g_error.clear();
    SecureZeroMemory(g_buf, sizeof(g_buf));
    g_active.store(true, std::memory_order_release);
    LOG_INFO("[secrets] entry '%s' opened", req.title.c_str());
    return true;
}
}  // namespace melange::secrets

namespace melange::render {
// Main thread, inside the ImGui frame, after the panels.
void DrawSecureEntry() {
    using namespace melange::secrets;
    if (!g_active.load(std::memory_order_acquire)) return;
    const std::string wid = (g_req.title.empty() ? std::string("Enter a secret") : g_req.title) + "###melange_secure_entry";
    if (!g_opened) {
        ImGui::OpenPopup(wid.c_str());
        g_opened = true;
    }
    ++g_frames;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.4f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(wid.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        if (g_frames > 2) Finish(EntryResult::Cancelled);  // something else closed the popup
        return;
    }
    if (!g_req.label.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.f);
        ImGui::TextUnformatted(g_req.label.c_str());
        ImGui::PopTextWrapPos();
    }
    // Debug automation: the box is not focused (a focused ImGui box keeps its own copy of the text), so the dummy put into
    // the buffer here is what the box shows and what Save takes.
    if (g_debugAuto == 1 && g_frames == 3) strncpy_s(g_buf, kDebugDummy, _TRUNCATE);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 30.f);
    if (g_focus && !g_debugAuto) {
        ImGui::SetKeyboardFocusHere();
        g_focus = false;
    }
    const bool enter = ImGui::InputText("##secret", g_buf, sizeof(g_buf),
                                        ImGuiInputTextFlags_Password | ImGuiInputTextFlags_AutoSelectAll |
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo);
    g_inputId = ImGui::GetItemID();
    const bool valid = Valid(g_buf);
    if (g_buf[0] && !valid && !g_req.validationMessage.empty())
        ImGui::TextColored(ImVec4(1.f, 0.5f, 0.4f, 1.f), "%s", g_req.validationMessage.c_str());
    else if (!g_error.empty())
        ImGui::TextColored(ImVec4(1.f, 0.5f, 0.4f, 1.f), "%s", g_error.c_str());
    else if (!g_req.hint.empty())
        ImGui::TextDisabled("%s", g_req.hint.c_str());

    bool save = false, clear = false, cancel = false;
    ImGui::BeginDisabled(!valid);
    if (g_debugAuto && g_frames == 5)
        LOG_INFO("[secrets] debug entry: %zu characters in the box, valid=%d (the text is never logged)", strlen(g_buf), valid ? 1 : 0);
    save = ImGui::Button("Save", ImVec2(90, 0)) || (enter && valid) || (g_debugAuto == 1 && g_frames == 5 && valid);
    ImGui::EndDisabled();
    if (g_req.allowClear) {
        ImGui::SameLine();
        clear = ImGui::Button("Clear", ImVec2(90, 0)) || (g_debugAuto == 2 && g_frames == 5);
    }
    ImGui::SameLine();
    cancel = ImGui::Button("Cancel", ImVec2(90, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (g_debugAuto == 3 && g_frames == 5);

    EntryResult result = EntryResult::Cancelled;
    bool done = false;
    if (save) {
        g_error.clear();
        if (Commit()) {
            result = EntryResult::Saved;
            done = true;
        }
    } else if (clear) {
        if (!g_req.section.empty() && !g_req.key.empty()) SetConfigSecret(g_req.section.c_str(), g_req.key.c_str(), "");
        result = EntryResult::Cleared;
        done = true;
    } else if (cancel) {
        done = true;
    }
    if (done) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (done) Finish(result);
}
}  // namespace melange::render

namespace {
using namespace melange::secrets;

void DebugDone(EntryResult r, void*) { LOG_INFO("[secrets] debug entry result: %d", static_cast<int>(r)); }

// secrets.debug             open the modal for [Debug] SecretProbe (type a value, Save)
// secrets.debug fill        the same, but the modal fills in a fixed dummy value and presses Save by itself
// secrets.debug autoclear   opens the modal and presses Clear by itself; autocancel: Cancel
// secrets.debug check       log whether the key is set, protected, and equals the dummy (never the value)
// secrets.debug clear       empty the key
bool VerbDebug(std::string_view args, void*) {
    if (args == "check") {
        const std::string raw = melange::config::GetString("Debug", "SecretProbe", "");
        std::string plain;
        const bool ok = Unprotect(raw, &plain);
        LOG_INFO("[secrets] debug check: set=%d dpapi=%d decrypts=%d isDummy=%d length=%zu", raw.empty() ? 0 : 1,
                 IsProtectedValue(raw) ? 1 : 0, ok ? 1 : 0, plain == kDebugDummy ? 1 : 0, plain.size());
        SecureZeroMemory(plain.data(), plain.size());
        return true;
    }
    if (args == "clear") return SetConfigSecret("Debug", "SecretProbe", "");
    if (!args.empty() && args != "fill" && args != "autoclear" && args != "autocancel") return false;
    EntryRequest r;
    r.title = "Debug secret";
    r.label = "Test of the secure-entry modal. Type any value of 4 to 40 letters, digits or dashes.";
    r.hint = "Stored in Melange.ini as a DPAPI value ([Debug] SecretProbe).";
    r.section = "Debug";
    r.key = "SecretProbe";
    r.validationRegex = "[A-Za-z0-9_-]{4,40}";
    r.validationMessage = "4 to 40 letters, digits, '_' or '-'.";
    r.done = &DebugDone;
    if (!RequestEntry(r)) return false;
    g_debugAuto = args == "fill" ? 1 : args == "autoclear" ? 2 : args == "autocancel" ? 3 : 0;
    return true;
}

class Secrets final : public melange::Module {
public:
    const char* Name() const override { return "Secrets"; }
    const char* Description() const override { return "secret ini values (DPAPI), log redaction, the secure-entry modal"; }
    int Order() const override { return 34; }  // before the overlay (35) so its panels and menu can use it
    bool Install() override {
        RegisterSecretKey("Debug", "SecretProbe");
        melange::testcmd::Register("secrets.debug", &VerbDebug);
        return true;
    }
};
}  // namespace

MELANGE_MODULE(Secrets);

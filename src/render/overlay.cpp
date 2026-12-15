// Dear ImGui overlay, drawn from the SwapBuffers hook on the main thread with the game's GL context current.
// ToggleKey: hidden <-> interactive (captures input). PassthroughKey: drawn but the game keeps all input.
// A context or window change re-initialises the backends; any fault disables the overlay, the game goes on.
#include <windows.h>
#include <GL/gl.h>

#include <imgui.h>
#include <imgui_impl_opengl2.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/module.h"
#include "media/media.h"
#include "render/backend.h"
#include "render/gl_guard.h"
#include "render/input_logic.h"
#include "render/input_regions.h"
#include "render/internal.h"
#include "render/mirage/stages_screen.h"
#include "render/selftest.h"
#include "render/theme.h"
#include "melange/overlay.h"
#include "melange/testcmd.h"

namespace melange::render {
// SEH wrapper shared by the overlay's translation units (no C++ objects in this frame).
bool SehCall(void (*fn)(void*), void* arg, unsigned long* code) {
    __try {
        fn(arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}
}  // namespace melange::render

namespace {
using melange::render::SehCall;

// ---------------------------------------------------------------- registry (any thread)
struct Panel {
    int handle;
    std::string id, title, label;  // label = "title###id" (the ImGui window id follows `id`, not the title)
    melange::overlay::DrawFn fn;
    void* user;
    bool open;
    bool settingsApplied = false;
    bool disabled = false;
    bool hasRect = false;
    float x = 0, y = 0, w = 0, h = 0;
};
struct MenuEntry {
    int handle;
    std::vector<std::string> segs;
    std::string shortcut;
    melange::overlay::ActionFn fn;
    void* user;
    melange::overlay::CheckedFn checked = nullptr;  // AddToggleMenuItem; cleared if it ever faults
};
std::mutex g_regMx;
std::vector<Panel> g_panels;
std::vector<MenuEntry> g_menu;
int g_nextHandle = 1;
std::recursive_mutex g_drawMx;  // held around each panel's DrawFn so RemovePanel can wait for a running draw

// ---------------------------------------------------------------- state
std::atomic<bool> g_visible{false}, g_capture{false}, g_installed{false};
bool g_initTried = false;  // main thread
std::atomic<bool> g_disabled{false};  // set on a fault or failed init; the overlay stays hidden and captures nothing
HGLRC g_ctx = nullptr;
HWND g_hwnd = nullptr;
bool g_appliedCapture = false, g_appliedVisible = false;
bool g_demo = false, g_verify = false;
uint8_t g_toggleDik = 0x29, g_toggleMods = 0, g_passDik = 0x29, g_passMods = melange::render::kModShift;

std::mutex g_glMx;
melange::overlay::GlInfo g_gl;

std::mutex g_statMx;
melange::overlay::Stats g_stats{};
double g_samples[240] = {};
int g_sampleCount = 0, g_sampleIdx = 0;
uint32_t g_verifyChecks = 0, g_glErrors = 0, g_mismatchLogs = 0;
uint64_t g_lastVerifyLog = 0;

std::atomic<double> g_fps{0};
uint64_t g_fpsTick = 0, g_fpsFrame = 0;

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------- panel open state in imgui.ini
// [MelangePanel][<id>]  Open=0|1   (main thread: ImGui calls these from NewFrame/EndFrame)
std::map<std::string, bool> g_savedOpen;

void* SettingsReadOpen(ImGuiContext*, ImGuiSettingsHandler*, const char* name) { return &g_savedOpen[name]; }
void SettingsReadLine(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
    int v = 0;
    if (sscanf(line, "Open=%d", &v) == 1) *static_cast<bool*>(entry) = v != 0;
}
void SettingsWriteAll(ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
    std::lock_guard lk(g_regMx);
    for (const Panel& p : g_panels) g_savedOpen[p.id] = p.open;
    for (const auto& [id, open] : g_savedOpen) buf->appendf("[%s][%s]\nOpen=%d\n\n", h->TypeName, id.c_str(), open ? 1 : 0);
}
void OnImGuiCreated() {
    ImGuiSettingsHandler h;
    h.TypeName = "MelangePanel";
    h.TypeHash = ImHashStr("MelangePanel");
    h.ReadOpenFn = SettingsReadOpen;
    h.ReadLineFn = SettingsReadLine;
    h.WriteAllFn = SettingsWriteAll;
    ImGui::AddSettingsHandler(&h);
}

// ---------------------------------------------------------------- menu bar
struct Clicked {
    melange::overlay::ActionFn fn = nullptr;
    void* user = nullptr;
    std::string what;
};

struct CheckedCall {
    melange::overlay::CheckedFn fn;
    void* user;
    bool result;
};
void RunChecked(void* p) {
    auto* c = static_cast<CheckedCall*>(p);
    c->result = c->fn(c->user);
}

// A toggle item's state. A getter that faults is dropped (logged once): the item reads unchecked from then on.
bool ItemChecked(const MenuEntry& e, const std::string& what) {
    if (!e.checked) return false;
    CheckedCall cc{e.checked, e.user, false};
    unsigned long code = 0;
    if (SehCall(&RunChecked, &cc, &code)) return cc.result;
    LOG_ERROR("[overlay] menu item '%s' state raised exception 0x%08lx; shown unchecked from now on", what.c_str(), code);
    std::lock_guard lk(g_regMx);
    for (MenuEntry& m : g_menu)
        if (m.handle == e.handle) m.checked = nullptr;
    return false;
}

// A node's own items first, then its submenus; a node without children is just its items at this level.
template <class Leaf>
void DrawMenuNode(const melange::render::MenuNode& n, const Leaf& leaf) {
    if (n.children.empty()) {
        for (int i : n.items) leaf(n.name, i);
        return;
    }
    if (!ImGui::BeginMenu(n.name.c_str())) return;
    for (int i : n.items) leaf(n.name, i);
    for (const melange::render::MenuNode& c : n.children) DrawMenuNode(c, leaf);
    ImGui::EndMenu();
}

std::string JoinPath(const std::vector<std::string>& segs) {
    std::string s;
    for (const std::string& t : segs) s += (s.empty() ? "" : "/") + t;
    return s;
}

void DrawMenuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    Clicked clicked;
    std::vector<MenuEntry> entries;
    {
        std::lock_guard lk(g_regMx);
        entries = g_menu;
    }
    std::vector<melange::render::MenuNode> tree;
    for (size_t i = 0; i < entries.size(); ++i) melange::render::AddMenuNode(tree, entries[i].segs, static_cast<int>(i));
    auto item = [&](const std::string& name, int i) {
        const MenuEntry& e = entries[static_cast<size_t>(i)];
        const std::string what = JoinPath(e.segs);
        ImGui::PushID(i);
        if (ImGui::MenuItem(name.c_str(), e.shortcut.empty() ? nullptr : e.shortcut.c_str(), ItemChecked(e, what))) {
            clicked.fn = e.fn;
            clicked.user = e.user;
            clicked.what = what;
        }
        ImGui::PopID();
    };
    const melange::render::MenuNode* view = nullptr;  // items registered under View/... join the built-in View menu
    for (const melange::render::MenuNode& n : tree) {
        if (n.name == "View")
            view = &n;
        else
            DrawMenuNode(n, item);
    }
    // "View": panel toggles (a title's '/' levels become submenus), registered View/... items, overlay mode
    if (ImGui::BeginMenu("View")) {
        {
            std::lock_guard lk(g_regMx);
            std::vector<melange::render::MenuNode> panels;
            for (size_t i = 0; i < g_panels.size(); ++i)
                melange::render::AddMenuNode(panels, melange::render::SplitPanelTitle(g_panels[i].title), static_cast<int>(i));
            auto panelItem = [&](const std::string& name, int i) {
                Panel& p = g_panels[static_cast<size_t>(i)];
                ImGui::PushID(p.id.c_str());
                if (ImGui::MenuItem(name.c_str(), nullptr, &p.open)) ImGui::MarkIniSettingsDirty();
                ImGui::PopID();
            };
            for (const melange::render::MenuNode& n : panels) DrawMenuNode(n, panelItem);
        }
        if (view) {
            ImGui::Separator();
            for (int i : view->items) item(view->name, i);
            for (const melange::render::MenuNode& c : view->children) DrawMenuNode(c, item);
        }
        ImGui::Separator();
        std::string pass = melange::render::HotkeyText(1), toggle = melange::render::HotkeyText(0);
        // An action, not a setting: the overlay stays drawn and the game gets the input, so no check mark.
        if (ImGui::MenuItem("Pass-through (give the game input)", pass.c_str())) melange::overlay::SetCapture(false);
        if (ImGui::MenuItem("Hide overlay", toggle.c_str())) melange::overlay::SetVisible(false);
        ImGui::EndMenu();
    }
    char right[96];
    snprintf(right, sizeof(right), "Melange  |  %s: close", melange::render::HotkeyText(0).c_str());
    float w = ImGui::CalcTextSize(right).x + ImGui::GetStyle().ItemSpacing.x * 2;
    if (ImGui::GetContentRegionAvail().x > w) {
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - w);
        ImGui::TextDisabled("%s", right);
    }
    ImGui::EndMainMenuBar();
    if (clicked.fn) {
        LOG_INFO("[overlay] menu: %s", clicked.what.c_str());
        unsigned long code = 0;
        if (!SehCall(clicked.fn, clicked.user, &code))
            LOG_ERROR("[overlay] menu item '%s' raised exception 0x%08lx", clicked.what.c_str(), code);
    }
}

// ---------------------------------------------------------------- panels
struct DrawCall {
    melange::overlay::DrawFn fn;
    void* user;
};
void RunDraw(void* p) {
    auto* d = static_cast<DrawCall*>(p);
    d->fn(d->user);
}

void DrawPanels() {
    struct Item {
        int handle;
        std::string label;
        melange::overlay::DrawFn fn;
        void* user;
        int index;
        bool hasRect;
        float x, y, w, h;
    };
    std::vector<Item> items;
    {
        std::lock_guard lk(g_regMx);
        int index = 0;
        for (Panel& p : g_panels) {
            if (!p.settingsApplied) {
                p.settingsApplied = true;
                auto it = g_savedOpen.find(p.id);
                if (it != g_savedOpen.end()) p.open = it->second;
            }
            if (p.open && !p.disabled) items.push_back({p.handle, p.label, p.fn, p.user, index, p.hasRect, p.x, p.y, p.w, p.h});
            ++index;
        }
    }
    for (const Item& it : items) {
        std::lock_guard draw(g_drawMx);
        {
            std::lock_guard lk(g_regMx);  // removed by an earlier panel this frame?
            bool alive = std::any_of(g_panels.begin(), g_panels.end(), [&](const Panel& p) { return p.handle == it.handle; });
            if (!alive) continue;
        }
        if (it.hasRect) {
            ImGui::SetNextWindowPos(ImVec2(it.x, it.y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(it.w, it.h), ImGuiCond_FirstUseEver);
        } else {
            float off = 60.f + 28.f * static_cast<float>(it.index % 10);
            ImGui::SetNextWindowPos(ImVec2(off + 120.f, off), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(440, 320), ImGuiCond_FirstUseEver);
        }
        bool open = true;
        const bool heading = melange::render::theme::PushDisplay();  // the title bar, drawn by Begin
        bool expanded = ImGui::Begin(it.label.c_str(), &open);
        const bool body = melange::render::theme::PushBody();
        bool ok = true;
        unsigned long code = 0;
        if (expanded) {
            ImGuiErrorRecoveryState st;
            ImGui::ErrorRecoveryStoreState(&st);
            DrawCall dc{it.fn, it.user};
            ok = SehCall(&RunDraw, &dc, &code);
            if (!ok) ImGui::ErrorRecoveryTryToRecoverWindowState(&st);
        }
        melange::render::theme::PopBody(body);
        ImGui::End();
        melange::render::theme::PopDisplay(heading);
        if (!open || !ok) {
            std::lock_guard lk(g_regMx);
            for (Panel& p : g_panels) {
                if (p.handle != it.handle) continue;
                if (!open) {
                    p.open = false;
                    ImGui::MarkIniSettingsDirty();
                }
                if (!ok) {
                    p.disabled = true;
                    LOG_ERROR("[overlay] panel '%s' raised exception 0x%08lx while drawing; panel disabled", p.id.c_str(), code);
                }
            }
        }
    }
}

// ---------------------------------------------------------------- frame
void ApplyInputMode() {
    ImGuiIO& io = ImGui::GetIO();
    bool cap = melange::overlay::Capturing();
    bool justShown = !g_appliedVisible;
    g_appliedVisible = true;
    if (!justShown && cap == g_appliedCapture) return;
    g_appliedCapture = cap;
    io.MouseDrawCursor = cap;
    const ImGuiConfigFlags passive = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;
    if (cap)
        io.ConfigFlags &= ~passive;
    else
        io.ConfigFlags |= passive;
    io.AddFocusEvent(false);  // drop buttons/keys held from before (a stale click must not fire)
    if (cap) {
        io.AddFocusEvent(true);
    } else if (!justShown) {
        // Leaving capture (e.g. a hotkey, or the game taking a key back such as the one that ends the attract
        // demo): drop whatever box was active so it stops consuming the real WM_CHAR the player now expects to
        // reach the game, instead of silently keeping it focused.
        ImGui::ClearActiveID();
    }
}

void BuildFrame(void*) {
    ImGui_ImplOpenGL2_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    const bool heading = melange::render::theme::PushDisplay(1.f);
    DrawMenuBar();
    melange::render::theme::PopDisplay(heading);
    DrawPanels();
    melange::render::DrawBuiltinExtras();
    melange::render::DrawSecureEntry();
    ImGui::Render();
}

void RenderDrawData(void*) { ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData()); }

void Disable(const char* why, unsigned long code) {
    g_disabled = true;
    melange::render::SetImGuiInputReady(false);
    g_visible = false;
    g_capture = false;
    LOG_ERROR("[overlay] %s (exception 0x%08lx): overlay disabled for this session, the game continues", why, code);
}

void CaptureGlInfo(HWND hwnd) {
    melange::overlay::GlInfo gi;
    auto str = [](GLenum e) {
        const char* s = reinterpret_cast<const char*>(glGetString(e));
        return std::string(s ? s : "");
    };
    gi.vendor = str(GL_VENDOR);
    gi.renderer = str(GL_RENDERER);
    gi.version = str(GL_VERSION);
    int major = 0;
    sscanf(gi.version.c_str(), "%d", &major);
    if (major >= 2) gi.glsl = str(0x8B8C);  // GL_SHADING_LANGUAGE_VERSION
    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    gi.viewportW = vp[2];
    gi.viewportH = vp[3];
    gi.valid = !gi.version.empty();
    melange::render::gl::DrainErrors();
    {
        std::lock_guard lk(g_glMx);
        g_gl = gi;
    }
    LOG_INFO("[overlay] GL: %s | %s | %s | GLSL %s | viewport %dx%d | window %p", gi.vendor.c_str(), gi.renderer.c_str(),
            gi.version.c_str(), gi.glsl.empty() ? "-" : gi.glsl.c_str(), gi.viewportW, gi.viewportH,
            static_cast<void*>(hwnd));
}

bool InitBackends(HWND hwnd) {
    std::string ini = Utf8(melange::game::DataDir() + L"\\imgui.ini");
    if (!melange::render::backend::Init(hwnd, ini.c_str(), &OnImGuiCreated)) {
        LOG_ERROR("[overlay] ImGui backend init failed (window %p): overlay disabled", static_cast<void*>(hwnd));
        g_disabled = true;
        return false;
    }
    melange::render::SetImGuiInputReady(true);
    g_appliedVisible = false;  // re-apply the input mode on the next visible frame
    return true;
}

void FirstPresent(HDC dc) {
    HGLRC ctx = wglGetCurrentContext();
    if (!ctx) return;  // try again next frame
    g_initTried = true;
    HWND hwnd = WindowFromDC(dc);
    if (!hwnd) hwnd = static_cast<HWND>(melange::events::GameWindow());
    CaptureGlInfo(hwnd);
    melange::render::SubclassGameWindow(hwnd);
    g_ctx = ctx;
    g_hwnd = hwnd;
    if (InitBackends(hwnd)) LOG_INFO("[overlay] ImGui %s ready (opengl2 + win32 backends), ini %s", IMGUI_VERSION, ImGui::GetIO().IniFilename ? ImGui::GetIO().IniFilename : "-");
}

void HandleContextChange(HGLRC ctx, HWND hwnd) {
    const bool lost = ctx != g_ctx;
    LOG_WARN("[overlay] %s changed (context %p -> %p, window %p -> %p): re-initialising the ImGui backends",
            lost ? "GL context" : "game window", static_cast<void*>(g_ctx), static_cast<void*>(ctx),
            static_cast<void*>(g_hwnd), static_cast<void*>(hwnd));
    melange::render::SetImGuiInputReady(false);
    melange::render::backend::Shutdown(lost);
    melange::render::gl::Reset();
    melange::render::SubclassGameWindow(hwnd);
    g_ctx = ctx;
    g_hwnd = hwnd;
    {
        std::lock_guard lk(g_statMx);
        ++g_stats.contextResets;
    }
    // A wrapper that presents from a different context/window every frame would make this thrash: give up instead.
    static uint64_t windowStart = 0;
    static int inWindow = 0;
    uint64_t now = GetTickCount64();
    if (now - windowStart > 10000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 3) {
        Disable("GL context or window changed more than 3 times in 10 s", 0);
        return;
    }
    if (InitBackends(hwnd)) {
        GLint vp[4] = {};
        glGetIntegerv(GL_VIEWPORT, vp);
        std::lock_guard lk(g_glMx);
        g_gl.viewportW = vp[2];
        g_gl.viewportH = vp[3];
    }
}

void RecordTiming(double us) {
    std::lock_guard lk(g_statMx);
    g_stats.lastUs = us;
    ++g_stats.frames;
    g_samples[g_sampleIdx] = us;
    g_sampleIdx = (g_sampleIdx + 1) % 240;
    if (g_sampleCount < 240) ++g_sampleCount;
    if (g_stats.frames % 30 == 0 || g_sampleCount < 30) {
        double tmp[240];
        std::copy(g_samples, g_samples + g_sampleCount, tmp);
        size_t k = static_cast<size_t>(0.95 * (g_sampleCount - 1));
        std::nth_element(tmp, tmp + k, tmp + g_sampleCount);
        g_stats.p95Us = tmp[k];
    }
}

void UpdateFps() {
    uint64_t now = GetTickCount64(), frame = melange::events::FrameCount();
    if (!g_fpsTick) {
        g_fpsTick = now;
        g_fpsFrame = frame;
        return;
    }
    if (now - g_fpsTick < 1000) return;
    g_fps = static_cast<double>(frame - g_fpsFrame) * 1000.0 / static_cast<double>(now - g_fpsTick);
    g_fpsTick = now;
    g_fpsFrame = frame;
}

void RenderOverlay(HDC dc) {
    HGLRC ctx = wglGetCurrentContext();
    if (!ctx) return;
    HWND hwnd = WindowFromDC(dc);
    if (!hwnd) hwnd = g_hwnd;
    if (ctx != g_ctx || hwnd != g_hwnd) HandleContextChange(ctx, hwnd);
    if (g_disabled || !melange::render::backend::Ready() || IsIconic(hwnd)) return;

    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    ApplyInputMode();

    static uint32_t verifyCounter = 0;
    const bool verify = g_verify && (++verifyCounter % 60 == 0);
    melange::render::gl::Snapshot before;
    if (verify) before = melange::render::gl::Read();

    unsigned long code = 0;
    if (!SehCall(&BuildFrame, nullptr, &code)) {
        Disable("fault while building the ImGui frame", code);
        return;
    }
    int setupErr = 0, restoreErr = 0;
    bool drawn = false;
    {
        melange::render::gl::Guard guard;
        if (guard.Ok()) {
            drawn = SehCall(&RenderDrawData, nullptr, &code);
            setupErr = guard.SetupErrors();
        } else if (guard.Fbo()) {
            static bool logged = false;
            if (!logged) {
                logged = true;
                LOG_WARN("[overlay] framebuffer object %d bound at Present: overlay frame skipped (never rebinds; logged once)",
                        guard.Fbo());
            }
        }
        guard.Restore();  // pops everything even after a fault in the draw
        restoreErr = guard.RestoreErrors();
        if (guard.Ok() && !drawn) Disable("fault while drawing", code);
    }
    if (setupErr || restoreErr) {
        static int logged = 0;
        if (logged++ < 10)
            LOG_WARN("[overlay] glGetError during the overlay frame: %d while neutralising, %d while drawing/restoring",
                    setupErr, restoreErr);
    }
    if (verify) {
        melange::render::gl::Snapshot after = melange::render::gl::Read();
        std::string diff;
        int d = melange::render::gl::Diff(before, after, &diff);
        uint32_t checks, mismatches;
        {
            std::lock_guard lk(g_statMx);
            ++g_verifyChecks;
            if (d) ++g_stats.stateMismatches;
            if (setupErr || restoreErr) ++g_glErrors;
            checks = g_verifyChecks;
            mismatches = g_stats.stateMismatches;
        }
        if (d && g_mismatchLogs++ < 20) LOG_WARN("[overlay] VerifyState: %d value(s) changed across the overlay draw: %s", d, diff.c_str());
        uint64_t now = GetTickCount64();
        if (now - g_lastVerifyLog >= 10000 || checks == 1) {
            g_lastVerifyLog = now;
            LOG_INFO("[overlay] VerifyState: checks=%u stateMismatches=%u frames with glGetError=%u (values/check=%d)",
                    checks, mismatches, g_glErrors, before.n);
        }
    }
    if (verify) return;  // read-back frames are test-only and would skew the timing
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    RecordTiming(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1e6 / static_cast<double>(freq.QuadPart));
}

// Melange 0.12: video uploads, the "screen" draw stage and the mod pointer run every presented frame, shown overlay or
// not, before ImGui. Each is SEH-guarded on its own: a fault turns that step off for the session and the game goes on.
struct ScreenStep {
    const char* name;
    void (*fn)();
    bool off;
};
ScreenStep g_screenSteps[] = {{"media upload", &melange::media::OnPresent, false},
                              {"screen stage", &melange::mirage::RunScreenStage, false},
                              {"mod pointer", &melange::render::DrawModPointer, false}};

void RunScreenStep(void* step) { static_cast<ScreenStep*>(step)->fn(); }

void RunScreenSteps() {
    for (ScreenStep& st : g_screenSteps) {
        if (st.off) continue;
        unsigned long code = 0;
        if (!melange::render::SehCall(&RunScreenStep, &st, &code)) {
            st.off = true;
            LOG_ERROR("[overlay] %s faulted (0x%08lx); it stays off for this session", st.name, code);
        }
    }
}

void OnPresent(void* hdc) {
    if (melange::render::HotkeysPending()) melange::render::RunPendingHotkeys();
    if (!g_initTried) FirstPresent(static_cast<HDC>(hdc));
    RunScreenSteps();
    if (!g_visible.load(std::memory_order_relaxed)) {
        g_appliedVisible = false;
        return;
    }
    if (g_disabled) return;
    UpdateFps();
    RenderOverlay(static_cast<HDC>(hdc));
}

// ---------------------------------------------------------------- hotkey actions
void ToggleAction(void*) {
    if (!melange::overlay::Visible())
        melange::overlay::SetVisible(true);
    else if (!melange::overlay::Capturing())
        melange::overlay::SetCapture(true);
    else
        melange::overlay::SetVisible(false);
}

void PassthroughAction(void*) {
    if (melange::overlay::Visible() && !melange::overlay::Capturing()) {
        melange::overlay::SetVisible(false);
    } else {
        melange::overlay::SetVisible(true);
        melange::overlay::SetCapture(false);
    }
}

// ---------------------------------------------------------------- test verbs
bool VerbShow(std::string_view args, void*) {
    melange::overlay::SetVisible(true);
    if (args == "passthrough") melange::overlay::SetCapture(false);
    return true;
}
bool VerbHide(std::string_view, void*) {
    melange::overlay::SetVisible(false);
    return true;
}
bool VerbToggle(std::string_view, void*) {
    ToggleAction(nullptr);
    return true;
}
bool VerbCapture(std::string_view args, void*) {
    if (args != "0" && args != "1") return false;
    melange::overlay::SetCapture(args == "1");
    return true;
}
bool VerbStats(std::string_view, void*) {
    melange::overlay::Stats s = melange::overlay::GetStats();
    melange::overlay::GlInfo g = melange::overlay::Gl();
    melange::render::InputStats in = melange::render::GetInputStats();
    LOG_INFO("[overlay] stats: installed=%d visible=%d capturing=%d frames=%llu lastUs=%.1f p95Us=%.1f stateMismatches=%u "
            "contextResets=%u fps=%.1f | GL valid=%d %s | %s | %s | viewport %dx%d",
            melange::overlay::Installed(), melange::overlay::Visible(), melange::overlay::Capturing(),
            static_cast<unsigned long long>(s.frames), s.lastUs, s.p95Us, s.stateMismatches, s.contextResets,
            melange::render::Fps(), g.valid, g.vendor.c_str(), g.renderer.c_str(), g.version.c_str(), g.viewportW, g.viewportH);
    LOG_INFO("[overlay] input: diHooked=%d cursorHooked=%d subclassed=%d polls=%llu keysDropped=%llu synthetic=%llu "
            "keyMsgsDropped=%llu mouseMsgsDropped=%llu cursorBlocked=%llu hotkeys=%llu",
            in.diHooked, in.cursorHooked, in.subclassed, static_cast<unsigned long long>(in.diPolls),
            static_cast<unsigned long long>(in.keysDropped), static_cast<unsigned long long>(in.syntheticReleases),
            static_cast<unsigned long long>(in.keyMsgsDropped), static_cast<unsigned long long>(in.mouseMsgsDropped),
            static_cast<unsigned long long>(in.cursorPosBlocked), static_cast<unsigned long long>(in.hotkeysFired));
    return true;
}
bool VerbSelftest(std::string_view, void*) {
    std::string report;
    int failed = melange::render::RunLogicSelfTests(&report);
    size_t p = 0;
    while (p < report.size()) {
        size_t nl = report.find('\n', p);
        std::string line = report.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
        if (failed)
            LOG_ERROR("[overlay] %s", line.c_str());
        else
            LOG_INFO("[overlay] %s", line.c_str());
        if (nl == std::string::npos) break;
        p = nl + 1;
    }
    LOG_INFO("[overlay] SELFTEST %s", failed ? "FAIL" : "PASS");
    return failed == 0;
}

// ---------------------------------------------------------------- module
class Overlay final : public melange::Module {
public:
    const char* Name() const override { return "Overlay"; }
    const char* Description() const override { return "ImGui overlay (hidden until the toggle key), panels, input capture"; }
    int Order() const override { return 35; }  // after input-injection modules (30), so our DirectInput hooks wrap theirs

    bool Install() override {
        g_demo = Bool("Demo", false);
        g_verify = Bool("VerifyState", false);
        ParseKey("ToggleKey", "GRAVE", &g_toggleDik, &g_toggleMods);
        ParseKey("PassthroughKey", "Shift+GRAVE", &g_passDik, &g_passMods);
        if (g_toggleDik == g_passDik && g_toggleMods == g_passMods)
            LOG_WARN("[overlay] ToggleKey and PassthroughKey are the same key; pass-through is unreachable");
        if (melange::config::GetBool("Probe", "Enabled", false))
            LOG_WARN("[overlay] [Probe] Enabled=1: Probe and Overlay both hook input and Present; do not run them together");

        melange::render::InstallInput();
        melange::overlay::AddHotkey(g_toggleDik, g_toggleMods, &ToggleAction, nullptr);
        melange::overlay::AddHotkey(g_passDik, g_passMods, &PassthroughAction, nullptr);
        melange::render::RegisterBuiltinPanels(g_demo);

        melange::testcmd::Register("overlay.show", &VerbShow);
        melange::testcmd::Register("overlay.hide", &VerbHide);
        melange::testcmd::Register("overlay.toggle", &VerbToggle);
        melange::testcmd::Register("overlay.capture", &VerbCapture);
        melange::testcmd::Register("overlay.stats", &VerbStats);
        melange::testcmd::Register("overlay.selftest", &VerbSelftest);

        melange::events::SetPresentHook(&OnPresent);
        g_installed = true;
        LOG_INFO("[overlay] installed, hidden (ToggleKey=%s PassthroughKey=%s Demo=%d VerifyState=%d)",
                melange::render::HotkeyText(0).c_str(), melange::render::HotkeyText(1).c_str(), g_demo, g_verify);
        return true;
    }

    void Uninstall() override {
        melange::events::SetPresentHook(nullptr);
        g_installed = false;
    }

private:
    void ParseKey(const char* key, const char* def, uint8_t* dik, uint8_t* mods) const {
        melange::config::EnsureKey(Name(), key, def);
        std::string v = melange::config::GetString(Name(), key, def);
        if (!melange::render::ParseHotkeyText(v.c_str(), dik, mods)) {
            LOG_WARN("[overlay] %s=%s is not a valid hotkey, using %s", key, v.c_str(), def);
            melange::render::ParseHotkeyText(def, dik, mods);
        }
    }
};
}  // namespace

MELANGE_MODULE(Overlay);

// ---------------------------------------------------------------- internal
namespace melange::render {
std::string HotkeyText(int which) {
    return which == 0 ? HotkeyLabel(g_toggleDik, g_toggleMods) : HotkeyLabel(g_passDik, g_passMods);
}
double Fps() { return g_fps.load(); }
bool VerifyStateOn() { return g_verify; }
void SetPanelDefaultRect(int handle, float x, float y, float w, float h) {
    std::lock_guard lk(g_regMx);
    for (Panel& p : g_panels) {
        if (p.handle != handle) continue;
        p.hasRect = true;
        p.x = x;
        p.y = y;
        p.w = w;
        p.h = h;
    }
}
}  // namespace melange::render

// ---------------------------------------------------------------- public API (melange/overlay.h)
namespace melange::overlay {
int AddPanel(const char* id, const char* title, DrawFn fn, void* user, uint32_t flags) {
    if (!id || !*id || !fn) return 0;
    std::lock_guard lk(g_regMx);
    for (const Panel& p : g_panels) {
        if (p.id == id) {
            LOG_WARN("[overlay] AddPanel: id '%s' already registered", id);
            return 0;
        }
    }
    Panel p;
    p.handle = g_nextHandle++;
    p.id = id;
    p.title = title && *title ? title : id;
    p.label = p.title + "###" + p.id;
    p.fn = fn;
    p.user = user;
    p.open = (flags & kPanelOpenByDefault) != 0;
    g_panels.push_back(std::move(p));
    return g_panels.back().handle;
}

bool OpenPanel(const char* id, bool open) {
    if (!id) return false;
    std::lock_guard lk(g_regMx);
    for (Panel& p : g_panels) {
        if (p.id != id) continue;
        p.open = open;
        return true;
    }
    return false;
}

void RemovePanel(int handle) {
    {
        std::lock_guard lk(g_regMx);
        auto it = std::find_if(g_panels.begin(), g_panels.end(), [&](const Panel& p) { return p.handle == handle; });
        if (it == g_panels.end()) return;
        g_panels.erase(it);  // its open state stays in imgui.ini for a later registration with the same id
    }
    // Wait for a draw of this panel in progress on the main thread (recursive: a panel may remove itself).
    std::lock_guard draw(g_drawMx);
}

int AddMenuItem(const char* path, ActionFn fn, void* user, const char* shortcut) {
    return AddToggleMenuItem(path, fn, user, nullptr, shortcut);
}

int AddToggleMenuItem(const char* path, ActionFn fn, void* user, CheckedFn checked, const char* shortcut) {
    if (!fn) return 0;
    MenuEntry e;
    if (!melange::render::SplitMenuPath(path, e.segs)) return 0;
    e.fn = fn;
    e.user = user;
    e.checked = checked;
    e.shortcut = shortcut ? shortcut : "";
    std::lock_guard lk(g_regMx);
    e.handle = g_nextHandle++;
    g_menu.push_back(std::move(e));
    return g_menu.back().handle;
}

bool Visible() { return g_visible.load(); }

void SetVisible(bool v) {
    if (v && g_disabled) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true)) LOG_WARN("[overlay] disabled for this session (see the error above); not showing it");
        return;
    }
    bool was = g_visible.exchange(v);
    g_capture = v;
    if (was != v) LOG_INFO("[overlay] %s", v ? "shown (capturing input)" : "hidden");
}

bool Capturing() {
    return g_visible.load(std::memory_order_relaxed) && g_capture.load(std::memory_order_relaxed) &&
           !g_disabled.load(std::memory_order_relaxed);
}

void SetCapture(bool on) {
    bool was = g_capture.exchange(on);
    if (was != on && g_visible) LOG_INFO("[overlay] capture %s", on ? "on" : "off (pass-through)");
}

GlInfo Gl() {
    std::lock_guard lk(g_glMx);
    return g_gl;
}

Stats GetStats() {
    std::lock_guard lk(g_statMx);
    return g_stats;
}

bool Installed() { return g_installed.load(); }
}  // namespace melange::overlay

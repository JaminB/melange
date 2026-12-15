#include "render/theme.h"

#include <windows.h>

#include <imgui.h>

namespace melange::render::theme {
namespace {
ImFont* g_body = nullptr;
ImFont* g_display = nullptr;
float g_bodySize = 0.f;  // the size in force before the last PushDisplay

ImVec4 Rgb(unsigned hex, float a = 1.f) {
    return ImVec4(((hex >> 16) & 0xff) / 255.f, ((hex >> 8) & 0xff) / 255.f, (hex & 0xff) / 255.f, a);
}

// The font lives in this module's resources (res/theme.rc), so the overlay needs no file beside the plugin.
bool FontResource(void** data, int* size) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&FontResource), &self))
        return false;
    HRSRC res = FindResourceW(self, L"MELANGE_UI_FONT", MAKEINTRESOURCEW(10));  // RT_RCDATA
    if (!res) return false;
    HGLOBAL mem = LoadResource(self, res);
    if (!mem) return false;
    *data = LockResource(mem);
    *size = static_cast<int>(SizeofResource(self, res));
    return *data && *size > 0;
}

void Colours(ImGuiStyle& s) {
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = Rgb(0xfff6dc);
    c[ImGuiCol_TextDisabled] = Rgb(0xcfc1e3);
    c[ImGuiCol_WindowBg] = Rgb(0x2a1a3a, 0.95f);
    c[ImGuiCol_ChildBg] = Rgb(0x2a1a3a, 0.f);
    c[ImGuiCol_PopupBg] = Rgb(0x2a1a3a, 0.98f);
    c[ImGuiCol_Border] = Rgb(0x0e0716);
    c[ImGuiCol_BorderShadow] = Rgb(0x000000, 0.f);
    c[ImGuiCol_FrameBg] = Rgb(0x453060);
    c[ImGuiCol_FrameBgHovered] = Rgb(0x533a73);
    c[ImGuiCol_FrameBgActive] = Rgb(0x624587);
    c[ImGuiCol_TitleBg] = Rgb(0x5a3317);
    c[ImGuiCol_TitleBgActive] = Rgb(0x7a461f);
    c[ImGuiCol_TitleBgCollapsed] = Rgb(0x5a3317, 0.85f);
    c[ImGuiCol_MenuBarBg] = Rgb(0x6f3f1c);
    c[ImGuiCol_ScrollbarBg] = Rgb(0x1d1129, 0.8f);
    c[ImGuiCol_ScrollbarGrab] = Rgb(0xa9672f);
    c[ImGuiCol_ScrollbarGrabHovered] = Rgb(0xbd7a3d);
    c[ImGuiCol_ScrollbarGrabActive] = Rgb(0xd08c48);
    c[ImGuiCol_CheckMark] = Rgb(0xffd92e);
    c[ImGuiCol_SliderGrab] = Rgb(0xff7a1a);
    c[ImGuiCol_SliderGrabActive] = Rgb(0xff9240);
    c[ImGuiCol_Button] = Rgb(0x9c470b);
    c[ImGuiCol_ButtonHovered] = Rgb(0xb0520f);
    c[ImGuiCol_ButtonActive] = Rgb(0x7f3a08);
    c[ImGuiCol_Header] = Rgb(0x27609f);
    c[ImGuiCol_HeaderHovered] = Rgb(0x2c6cb2);
    c[ImGuiCol_HeaderActive] = Rgb(0x1f4f86);
    c[ImGuiCol_Separator] = Rgb(0x5a447c);
    c[ImGuiCol_SeparatorHovered] = Rgb(0xff7a1a, 0.8f);
    c[ImGuiCol_SeparatorActive] = Rgb(0xff7a1a);
    c[ImGuiCol_ResizeGrip] = Rgb(0xff7a1a, 0.35f);
    c[ImGuiCol_ResizeGripHovered] = Rgb(0xff7a1a, 0.7f);
    c[ImGuiCol_ResizeGripActive] = Rgb(0xff7a1a);
    c[ImGuiCol_InputTextCursor] = Rgb(0xffd92e);
    c[ImGuiCol_Tab] = Rgb(0x453060);
    c[ImGuiCol_TabHovered] = Rgb(0xb0520f);
    c[ImGuiCol_TabSelected] = Rgb(0x9c470b);
    c[ImGuiCol_TabSelectedOverline] = Rgb(0xffd92e);
    c[ImGuiCol_TabDimmed] = Rgb(0x35234a);
    c[ImGuiCol_TabDimmedSelected] = Rgb(0x6b3a22);
    c[ImGuiCol_TabDimmedSelectedOverline] = Rgb(0xa9672f);
    c[ImGuiCol_PlotLines] = Rgb(0x5fd038);
    c[ImGuiCol_PlotLinesHovered] = Rgb(0xffd92e);
    c[ImGuiCol_PlotHistogram] = Rgb(0xb0520f);  // dark enough for the cream percentage over it
    c[ImGuiCol_PlotHistogramHovered] = Rgb(0xffd92e);
    c[ImGuiCol_TableHeaderBg] = Rgb(0x453060);
    c[ImGuiCol_TableBorderStrong] = Rgb(0x5a447c);
    c[ImGuiCol_TableBorderLight] = Rgb(0x43305c);
    c[ImGuiCol_TableRowBg] = Rgb(0x000000, 0.f);
    c[ImGuiCol_TableRowBgAlt] = Rgb(0xffffff, 0.04f);
    c[ImGuiCol_TextLink] = Rgb(0x8ccaff);
    c[ImGuiCol_TextSelectedBg] = Rgb(0xff7a1a, 0.45f);
    c[ImGuiCol_DragDropTarget] = Rgb(0xffd92e);
    c[ImGuiCol_NavCursor] = Rgb(0xffd92e);
}
}  // namespace

void Apply() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    Colours(s);
    // Round and outlined; paddings and spacing stay ImGui's, so panels fit as much as before.
    s.WindowRounding = 10.f;
    s.ChildRounding = 8.f;
    s.PopupRounding = 8.f;
    s.FrameRounding = 7.f;
    s.GrabRounding = 7.f;
    s.TabRounding = 8.f;
    s.ScrollbarRounding = 8.f;
    s.WindowBorderSize = 2.f;
    s.PopupBorderSize = 2.f;
    s.FrameBorderSize = 1.f;

    ImGuiIO& io = ImGui::GetIO();
    g_body = io.Fonts->AddFontDefault();  // first, so it stays the default
    void* data = nullptr;
    int size = 0;
    if (FontResource(&data, &size)) {
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;  // the resource is read-only and lives as long as the module
        g_display = io.Fonts->AddFontFromMemoryTTF(data, size, 15.f, &cfg);
    }
}

ImFont* Display() { return g_display; }

bool PushDisplay(float extraPx) {
    if (!g_display) return false;
    g_bodySize = ImGui::GetStyle().FontSizeBase;
    ImGui::PushFont(g_display, g_bodySize + extraPx);
    return true;
}
void PopDisplay(bool pushed) {
    if (pushed) ImGui::PopFont();
}
bool PushBody() {
    if (!g_display || !g_body) return false;
    ImGui::PushFont(g_body, g_bodySize);
    return true;
}
void PopBody(bool pushed) {
    if (pushed) ImGui::PopFont();
}
}  // namespace melange::render::theme

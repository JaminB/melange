// A stand-in game window for the phone's tests of live video and of starting and restarting the game (web/phone/test/full-turn.mjs and video-bench.mjs copy it to
// <scratch game folder>\WormsMayhem.exe). The top quarter is the wall clock in milliseconds as 32 black or white blocks
// (most significant first), so a viewer on this PC can read each decoded frame's age; below it, moving bars. With --cover
// a red topmost window of the same size sits over the middle: it must not show up in the capture.
// Usage: phone_test_window [--seconds n] [--width w] [--height h] [--cover]
// Started as a stand-in game it gets no arguments: a file fake-game.txt beside it says how it behaves, in words:
// ignore-close (WM_CLOSE does nothing), hang (stops answering after a second), crash (ends like an access violation after
// two). Each start adds a line to fake-game.log there.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
int g_width = 1280, g_height = 720;
bool g_ignoreClose = false, g_hang = false, g_crash = false;

std::wstring Beside(const wchar_t* name) {
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, n);
    return s.substr(0, s.find_last_of(L'\\') + 1) + name;
}

void Behave() {
    FILE* f = nullptr;
    if (!_wfopen_s(&f, Beside(L"fake-game.txt").c_str(), L"rb") && f) {
        char text[256] = {};
        const size_t n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        const std::string words(text, n);
        g_ignoreClose = words.find("ignore-close") != std::string::npos;
        g_hang = words.find("hang") != std::string::npos;
        g_crash = words.find("crash") != std::string::npos;
    }
    if (!_wfopen_s(&f, Beside(L"fake-game.log").c_str(), L"ab") && f) {
        fputs("start\n", f);
        fclose(f);
    }
}

uint32_t UnixMs() {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    const uint64_t t = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return static_cast<uint32_t>(t / 10000 - 11644473600000ull);
}

void Draw(HWND w) {
    HDC screen = GetDC(w);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, g_width, g_height);
    HGDIOBJ old = SelectObject(dc, bmp);
    const uint32_t now = UnixMs();
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        const RECT rc{l, t, r, b};
        SetDCBrushColor(dc, c);
        FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    fill(0, 0, g_width, g_height, RGB(30, 60, 90));
    for (int i = 0; i < 32; ++i)
        fill(i * g_width / 32, 0, (i + 1) * g_width / 32, g_height / 4, (now >> (31 - i)) & 1 ? RGB(255, 255, 255) : RGB(0, 0, 0));
    for (int i = 0; i < 12; ++i) {
        const int x = static_cast<int>((now / 4 + i * 137) % g_width), y = g_height / 4 + i * (g_height * 3 / 4) / 12;
        fill(x, y, x + g_width / 10, y + g_height / 20, RGB(40 + i * 17, 200 - i * 11, 90 + i * 9));
    }
    BitBlt(screen, 0, 0, g_width, g_height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(w, screen);
}

LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m == WM_CLOSE && g_ignoreClose) return 0;
    return DefWindowProcW(w, m, wp, lp);
}
}  // namespace

int main(int argc, char** argv) {
    int seconds = 120;
    bool cover = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--cover")) cover = true;
        else if (i + 1 < argc && !std::strcmp(argv[i], "--seconds")) seconds = std::atoi(argv[++i]);
        else if (i + 1 < argc && !std::strcmp(argv[i], "--width")) g_width = std::atoi(argv[++i]);
        else if (i + 1 < argc && !std::strcmp(argv[i], "--height")) g_height = std::atoi(argv[++i]);
    }
    Behave();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MelangePhoneTestWindow";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&wc);
    RECT r{0, 0, g_width, g_height};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowW(wc.lpszClassName, L"Melange test window", WS_OVERLAPPEDWINDOW, 40, 40, r.right - r.left, r.bottom - r.top, nullptr,
                           nullptr, wc.hInstance, nullptr);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    if (cover) {
        WNDCLASSW red = wc;
        red.lpfnWndProc = DefWindowProcW;
        red.lpszClassName = L"MelangePhoneTestCover";
        red.hbrBackground = CreateSolidBrush(RGB(255, 0, 0));
        RegisterClassW(&red);
        HWND c = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, red.lpszClassName, L"cover", WS_POPUP, 40 + g_width / 4,
                                 40 + g_height / 3, g_width / 2, g_height / 3, nullptr, nullptr, wc.hInstance, nullptr);
        ShowWindow(c, SW_SHOWNOACTIVATE);
    }
    const ULONGLONG until = GetTickCount64() + static_cast<ULONGLONG>(seconds) * 1000;
    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    MSG m{};
    const ULONGLONG started = GetTickCount64();
    while (GetTickCount64() < until) {
        if (g_crash && GetTickCount64() - started >= 2000) ExitProcess(0xC0000005);   // no Windows error box
        if (g_hang && GetTickCount64() - started >= 1000) Sleep(INFINITE);
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) return 0;
            DispatchMessageW(&m);
        }
        if (!IsIconic(w)) Draw(w);
        LARGE_INTEGER due;
        due.QuadPart = -166'000;   // 60 a second
        SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        WaitForSingleObject(timer, 50);
    }
    return 0;
}

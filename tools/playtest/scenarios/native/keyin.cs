// keyin: keyboard input for a mod's text box in one game window (test helper of the choam-terminal scenario).
//   keyin <hwnd> post text <chars>     WM_KEYDOWN, WM_KEYUP per character, posted to the window (the game's pump
//                                      translates them into WM_CHAR): the messages
//                                      pass Melange's window procedure (modinput) and reach the mod that holds focus as
//                                      melange.input.char / melange.input.key. DirectInput never sees them.
//   keyin <hwnd> post key <NAME>       one key (RETURN ESCAPE BACK TAB UP DOWN LEFT RIGHT F1..F12), posted
//   keyin <hwnd> real text <chars>     real keyboard events (keybd_event) with the window in front: what a player's
//                                      keyboard does, so DirectInput sees them too (the input-leak check)
//   keyin <hwnd> real key <NAME>[,<NAME>...]
//   keyin <hwnd> front                 bring the window to the front (Alt tap, AttachThreadInput)
// Prints one JSON line. Automation `key` commands feed DirectInput only and never reach a focused mod (MASTER 14).
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;

class KeyIn {
  [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] static extern uint MapVirtualKeyW(uint code, uint type);
  [DllImport("user32.dll")] static extern short VkKeyScanW(char c);
  [DllImport("user32.dll")] static extern bool IsWindow(IntPtr h);
  [DllImport("user32.dll")] static extern void keybd_event(byte v, byte s, uint f, UIntPtr e);
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool f);
  [DllImport("user32.dll")] static extern bool BringWindowToTop(IntPtr h);
  [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();

  const uint WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102;
  static IntPtr hw;
  static readonly Dictionary<string, int[]> Named = new Dictionary<string, int[]> {
    {"RETURN", new[]{0x0D, 0}}, {"ESCAPE", new[]{0x1B, 0}}, {"BACK", new[]{0x08, 0}}, {"TAB", new[]{0x09, 0}},
    {"SPACE", new[]{0x20, 0}}, {"UP", new[]{0x26, 1}}, {"DOWN", new[]{0x28, 1}}, {"LEFT", new[]{0x25, 1}},
    {"RIGHT", new[]{0x27, 1}}, {"HOME", new[]{0x24, 1}}, {"END", new[]{0x23, 1}}, {"DELETE", new[]{0x2E, 1}},
    {"SHIFT", new[]{0x10, 0}}, {"CTRL", new[]{0x11, 0}},
  };
  static int[] Key(string n) {
    n = n.ToUpperInvariant();
    if (Named.ContainsKey(n)) return Named[n];
    if (n.Length >= 2 && n[0] == 'F') { int i; if (int.TryParse(n.Substring(1), out i) && i >= 1 && i <= 12) return new[]{0x6F + i, 0}; }
    if (n.Length == 1) return new[]{VkKeyScanW(n[0]) & 0xFF, 0};
    throw new Exception("unknown key " + n);
  }
  static IntPtr LParam(int vk, int ext, bool up) {
    long scan = MapVirtualKeyW((uint)vk, 0);
    long lp = 1 | (scan << 16);
    if (ext != 0) lp |= 1L << 24;
    if (up) lp |= 0xC0000000L;
    return new IntPtr(lp);
  }
  static bool Front() {
    if (GetForegroundWindow() == hw) return true;
    keybd_event(0x12, 0, 0, UIntPtr.Zero); keybd_event(0x12, 0, 2, UIntPtr.Zero);
    IntPtr fg = GetForegroundWindow();
    uint t1 = GetWindowThreadProcessId(fg, IntPtr.Zero), me = GetCurrentThreadId();
    AttachThreadInput(me, t1, true); BringWindowToTop(hw); SetForegroundWindow(hw); AttachThreadInput(me, t1, false);
    for (int i = 0; i < 10 && GetForegroundWindow() != hw; i++) Thread.Sleep(50);
    return GetForegroundWindow() == hw;
  }
  static void Real(int vk, int ext, bool up) {
    keybd_event((byte)vk, (byte)MapVirtualKeyW((uint)vk, 0), (uint)(ext != 0 ? 1 : 0) | (up ? 2u : 0u), UIntPtr.Zero);
  }
  static int Main(string[] a) {
    try {
      hw = new IntPtr(long.Parse(a[0]));
      if (!IsWindow(hw)) { Console.WriteLine("{\"ok\":false,\"error\":\"no window\"}"); return 2; }
      string mode = a[1];
      if (mode == "front") { bool f = Front(); Console.WriteLine("{\"ok\":" + (f ? "true" : "false") + ",\"front\":" + (f ? "true" : "false") + "}"); return f ? 0 : 2; }
      string what = a[2], arg = a.Length > 3 ? string.Join(" ", a, 3, a.Length - 3) : "";
      bool front = Front();
      if (mode == "real" && !front) { Console.WriteLine("{\"ok\":false,\"error\":\"not foreground\"}"); return 2; }
      int sent = 0;
      if (what == "key") {
        foreach (string k in arg.Split(',')) {
          int[] v = Key(k.Trim());
          if (mode == "post") { PostMessageW(hw, WM_KEYDOWN, new IntPtr(v[0]), LParam(v[0], v[1], false)); Thread.Sleep(40); PostMessageW(hw, WM_KEYUP, new IntPtr(v[0]), LParam(v[0], v[1], true)); }
          else { Real(v[0], v[1], false); Thread.Sleep(60); Real(v[0], v[1], true); }
          Thread.Sleep(80); sent++;
        }
      } else if (what == "text") {
        foreach (char c in arg) {
          short scan = VkKeyScanW(c);
          int vk = scan & 0xFF; bool shift = (scan & 0x100) != 0;
          if (mode == "post") {
            PostMessageW(hw, WM_KEYDOWN, new IntPtr(vk), LParam(vk, 0, false));
            // no WM_CHAR here: the game's message pump translates the posted WM_KEYDOWN itself (posting both typed
            // every character twice, measured on D 2026-11-26)
            Thread.Sleep(30);
            PostMessageW(hw, WM_KEYUP, new IntPtr(vk), LParam(vk, 0, true));
          } else {
            if (shift) Real(0x10, 0, false);
            Real(vk, 0, false); Thread.Sleep(40); Real(vk, 0, true);
            if (shift) Real(0x10, 0, true);
          }
          Thread.Sleep(40); sent++;
        }
      } else throw new Exception("usage: keyin <hwnd> post|real text <chars> | key <NAME,...> | front");
      Console.WriteLine("{\"ok\":true,\"sent\":" + sent + ",\"front\":" + (front ? "true" : "false") + "}");
      return 0;
    } catch (Exception e) {
      Console.WriteLine("{\"ok\":false,\"error\":\"" + e.Message.Replace("\"", "'") + "\"}");
      return 1;
    }
  }
}

// Real Windows input into one game window (which must be in front): keys, relative mouse moves, clicks.
//   inp <hwnd> key F8,RETURN,ESCAPE[,CTRL+F]
//   inp <hwnd> move <dx> <dy>
//   inp <hwnd> click
// Prints one JSON line. Refuses to send anything unless the window is the foreground window.
using System;
using System.Runtime.InteropServices;
using System.Threading;

class Inp {
  [DllImport("user32.dll")] static extern void keybd_event(byte v, byte s, uint f, UIntPtr e);
  [DllImport("user32.dll")] static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool f);
  [DllImport("user32.dll")] static extern bool BringWindowToTop(IntPtr h);
  [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] static extern uint MapVirtualKey(uint c, uint t);
  [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  [DllImport("user32.dll")] static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  public struct POINT { public int X; public int Y; }
  public struct RECT { public int L; public int T; public int R; public int B; }

  static IntPtr hw;
  static bool Front() {
    if (GetForegroundWindow() == hw) return true;
    IntPtr fg = GetForegroundWindow();
    uint t1 = GetWindowThreadProcessId(fg, IntPtr.Zero), me = GetCurrentThreadId();
    AttachThreadInput(me, t1, true); BringWindowToTop(hw); SetForegroundWindow(hw); AttachThreadInput(me, t1, false);
    Thread.Sleep(300);
    return GetForegroundWindow() == hw;
  }
  static int Vk(string k) {
    switch (k) {
      case "DOWN": return 0x28; case "UP": return 0x26; case "LEFT": return 0x25; case "RIGHT": return 0x27;
      case "ESCAPE": return 0x1B; case "RETURN": return 0x0D; case "CTRL": return 0x11; case "F8": return 0x77;
      case "SPACE": return 0x20; case "MINUS": return 0xBD; case "EQUALS": return 0xBB; case "LBRACKET": return 0xDB; case "RBRACKET": return 0xDD; case "PERIOD": return 0xBE; case "COMMA": return 0xBC; case "SHIFT": return 0x10; case "TAB": return 0x09; case "I": return 0x49; case "0": return 0x30;
    }
    if (k.Length == 1) return (int)k[0];
    throw new Exception("unknown key " + k);
  }
  static void Key(int v, bool up) {
    byte sc = (byte)MapVirtualKey((uint)v, 0);
    uint ext = (v >= 0x21 && v <= 0x28) ? 1u : 0u;
    keybd_event((byte)v, sc, ext | (up ? 2u : 0u), UIntPtr.Zero);
  }
  static int Main(string[] a) {
    hw = new IntPtr(long.Parse(a[0]));
    if (a[1] == "pos") { SetWindowPos(hw, IntPtr.Zero, int.Parse(a[2]), int.Parse(a[3]), 0, 0, 0x0001 | 0x0004 | 0x0010); }
    if (a[1] == "where") { POINT p; GetCursorPos(out p); RECT r; GetWindowRect(hw, out r);
      Console.WriteLine("{\"cursor\":[" + p.X + "," + p.Y + "],\"win\":[" + r.L + "," + r.T + "," + r.R + "," + r.B + "]}"); return 0; }
    if (!Front()) { Console.WriteLine("{\"ok\":false,\"error\":\"not foreground\"}"); return 2; }
    if (a[1] == "key") {
      foreach (string k in a[2].Split(',')) {
        if (GetForegroundWindow() != hw) { Console.WriteLine("{\"ok\":false,\"error\":\"lost foreground\"}"); return 2; }
        string[] parts = k.Split('+');
        foreach (string p in parts) { Key(Vk(p), false); Thread.Sleep(40); }
        Thread.Sleep(90);
        for (int i = parts.Length - 1; i >= 0; i--) { Key(Vk(parts[i]), true); Thread.Sleep(20); }
        Thread.Sleep(350);
      }
    } else if (a[1] == "move") {
      int dx = int.Parse(a[2]), dy = int.Parse(a[3]);
      int n = Math.Max(1, (Math.Max(Math.Abs(dx), Math.Abs(dy)) + 9) / 10);
      int sx = 0, sy = 0;
      for (int i = 1; i <= n; i++) {
        int tx = dx * i / n, ty = dy * i / n;
        mouse_event(1, tx - sx, ty - sy, 0, UIntPtr.Zero); sx = tx; sy = ty;
        Thread.Sleep(15);
      }
      Thread.Sleep(250);
    } else if (a[1] == "click") {
      mouse_event(2, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(90); mouse_event(4, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(200);
    }
    Console.WriteLine("{\"ok\":true,\"t\":\"" + DateTime.Now.ToString("HH:mm:ss.fff") + "\"}");
    return 0;
  }
}

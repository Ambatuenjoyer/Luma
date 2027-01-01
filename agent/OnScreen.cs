using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace GoveeDreamView
{
    // Which programs can be seen on a screen right now. Looks at where windows are, never at what they show or are called.
    internal static class OnScreen
    {
        private static readonly string[] Desktop = { "Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd" };
        private delegate bool Found(IntPtr window, IntPtr data);
        [StructLayout(LayoutKind.Sequential)] internal struct Box { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)] private struct Point { public int X, Y; }
        [DllImport("user32.dll")] private static extern bool EnumWindows(Found found, IntPtr data);
        [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr parent, Found found, IntPtr data);
        [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
        [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr window);
        [DllImport("user32.dll")] private static extern int GetWindowLongW(IntPtr window, int index);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassNameW(IntPtr window, StringBuilder name, int size);
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);
        [DllImport("user32.dll")] private static extern bool GetLayeredWindowAttributes(IntPtr window, out uint key, out byte alpha, out uint flags);
        [DllImport("user32.dll")] private static extern IntPtr MonitorFromPoint(Point point, uint flags);
        [DllImport("dwmapi.dll")] private static extern int DwmGetWindowAttribute(IntPtr window, int what, out Box value, int size);
        [DllImport("dwmapi.dll")] private static extern int DwmGetWindowAttribute(IntPtr window, int what, out int value, int size);

        // Windows draws the frame of a store app in a process of its own. The app is the one inside.
        internal static int Owner(IntPtr window)
        {
            GetWindowThreadProcessId(window, out int pid);
            if (window == IntPtr.Zero || Class(window) != "ApplicationFrameWindow") return pid;
            int frame = pid;
            EnumChildWindows(window, (child, _) => {
                GetWindowThreadProcessId(child, out int inside);
                if (inside == frame || Class(child) != "Windows.UI.Core.CoreWindow") return true;
                pid = inside; return false;
            }, IntPtr.Zero);
            return pid;
        }

        private static string Class(IntPtr window)
        {
            var name = new StringBuilder(64);
            GetClassNameW(window, name, name.Capacity);
            return name.ToString();
        }

        // An eighth of the window has to be free. The list goes from the front to the back.
        internal static bool Free(Box window, List<Box> above, Func<int, int, bool> screen)
        {
            int free = 0;
            for (int i = 0; i < 64; i++)
            {
                int x = window.Left + (int)((long)(window.Right - window.Left) * (i % 8 * 2 + 1) / 16), y = window.Top + (int)((long)(window.Bottom - window.Top) * (i / 8 * 2 + 1) / 16);
                if (screen(x, y) && !above.Exists(b => x >= b.Left && x < b.Right && y >= b.Top && y < b.Bottom)) free++;
            }
            return free >= 8;
        }

        internal static string[] Visible()
        {
            const int Tool = 0x80, Through = 0x20, Layered = 0x80000;
            var above = new List<Box>(); var pids = new HashSet<int>();
            EnumWindows((window, _) => {
                if (!IsWindowVisible(window) || IsIconic(window)) return true;
                int style = GetWindowLongW(window, -20);
                if ((style & (Tool | Through)) != 0) return true; // bars and overlays
                if (DwmGetWindowAttribute(window, 14, out int cloaked, 4) == 0 && cloaked != 0) return true; // another desktop, or asleep
                if (DwmGetWindowAttribute(window, 9, out Box box, 16) != 0 || box.Right - box.Left < 100 || box.Bottom - box.Top < 100) return true;
                if (Array.IndexOf(Desktop, Class(window)) >= 0) return true;
                bool opaque = (style & Layered) == 0;
                if (!opaque && GetLayeredWindowAttributes(window, out uint __, out byte alpha, out uint flags) && (flags & 2) != 0)
                {
                    if (alpha < 30) return true;
                    opaque = alpha == 255;
                }
                if (Free(box, above, (x, y) => MonitorFromPoint(new Point { X = x, Y = y }, 0) != IntPtr.Zero)) pids.Add(Owner(window));
                if (opaque) above.Add(box);
                return true;
            }, IntPtr.Zero);
            var names = new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (int pid in pids)
                try { using (var p = Process.GetProcessById(pid)) if (!p.ProcessName.StartsWith("luma-", StringComparison.OrdinalIgnoreCase)) names.Add(p.ProcessName); }
                catch (Exception) { } // just ended
            var list = new string[names.Count]; names.CopyTo(list);
            return list;
        }
    }
}

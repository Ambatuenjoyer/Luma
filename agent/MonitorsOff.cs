using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;

namespace GoveeDreamView
{
    // Sends the monitors to sleep, as Windows does after a while without anybody there. The PC keeps running and is not locked.
    internal static class MonitorsOff
    {
        public const string Usual = "Ctrl+Alt+End";
        private static readonly string Store = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Luma", "core", "monitors-off.txt");

        // The keys for it. Empty: none wanted.
        public static string Keys
        {
            get
            {
                try { return File.Exists(Store) ? File.ReadAllText(Store).Trim() : Usual; }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException) { Log.Write("monitors-off.txt: " + ex.GetType().Name); return Usual; }
            }
            set { File.WriteAllText(Store, value); }
        }

        private static int waiting;

        // Letting go of the keys or the mouse would wake them again, so that comes first.
        public static void Soon()
        {
            if (Interlocked.Exchange(ref waiting, 1) != 0) return;
            ThreadPool.QueueUserWorkItem(_ =>
            {
                try
                {
                    DateTime start = DateTime.UtcNow, quiet = start;
                    GetCursorPos(out var last);
                    while (DateTime.UtcNow - quiet < TimeSpan.FromSeconds(.8) && DateTime.UtcNow - start < TimeSpan.FromSeconds(8))
                    {
                        Thread.Sleep(30);
                        GetCursorPos(out var at);
                        if (at.X != last.X || at.Y != last.Y || Held()) quiet = DateTime.UtcNow;
                        last = at;
                    }
                    var shell = GetShellWindow(); // None while Explorer restarts: then to everybody.
                    if (!PostMessage(shell != IntPtr.Zero ? shell : (IntPtr)0xFFFF, 0x0112, (IntPtr)0xF170, (IntPtr)2)) // WM_SYSCOMMAND, SC_MONITORPOWER, off
                        Log.Write("Monitors off: error " + Marshal.GetLastWin32Error());
                }
                finally { Volatile.Write(ref waiting, 0); }
            });
        }

        private static bool Held()
        {
            for (int key = 1; key < 255; key++) if (GetAsyncKeyState(key) < 0) return true;
            return false;
        }

        [StructLayout(LayoutKind.Sequential)] private struct POINT { public int X, Y; }
        [DllImport("user32.dll")] private static extern bool GetCursorPos(out POINT at);
        [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
        [DllImport("user32.dll")] private static extern IntPtr GetShellWindow();
        [DllImport("user32.dll", SetLastError = true)] private static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    }
}

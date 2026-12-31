using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace GoveeDreamView
{
    // Says when a game starts and ends. A game is a program in front that was started from the library folder
    // of a game shop. It counts as running until it closes, also while another window is in front.
    // Looks only at the program's path: it never opens the game's memory, so anti-cheat has nothing to object to.
    internal sealed class GameWatch : IDisposable
    {
        private static readonly Regex Library = new Regex(@"\\(steamapps\\common|GOG Galaxy\\Games|GOG Games|Epic Games|XboxGames|EA Games|Origin Games|Ubisoft Game Launcher\\games|Riot Games)\\", RegexOptions.IgnoreCase);
        private static readonly Regex Not = new Regex(@"\\Epic Games\\Launcher\\|\\(wallpaper_engine|Wallpaper Engine|SteamVR|Blender|Aseprite|Soundpad|OBS Studio|Steamworks Shared)\\|(launcher|crash|report|setup|install|redist|settings|config)[^\\]*\.exe$", RegexOptions.IgnoreCase);
        private readonly Action<string> _change; private readonly Timer _timer; private readonly string _pretend;
        public int GamePid => _game == IntPtr.Zero ? 0 : (int)_seen;
        private int _in; private uint _seen; private IntPtr _game; private string _last;

        public GameWatch(Action<string> change, string pretend = null) // the file that stands for a running game in tests
        { _change = change; _pretend = pretend; _timer = new Timer(_ => Look(), null, 1000, pretend == null ? 2000 : 200); }

        public static bool IsGame(string path) => Library.IsMatch(path) && !Not.IsMatch(path);

        private void Look()
        {
            if (Interlocked.Exchange(ref _in, 1) == 1) return;
            try
            {
                if (_pretend != null) { Say(System.IO.File.Exists(_pretend) ? "test" : null); return; }
                if (_game != IntPtr.Zero)
                {
                    if (WaitForSingleObject(_game, 0) != 0) return; // still running
                    CloseHandle(_game); _game = IntPtr.Zero; _seen = 0;
                }
                GetWindowThreadProcessId(GetForegroundWindow(), out uint pid);
                if (pid != 0 && pid != _seen)
                {
                    _seen = pid;
                    var h = OpenProcess(0x101000, false, pid); // synchronize, and the path and nothing else
                    if (h != IntPtr.Zero)
                    {
                        var path = new StringBuilder(1024); int n = path.Capacity;
                        if (QueryFullProcessImageNameW(h, 0, path, ref n) && IsGame(path.ToString())) { _game = h; Say(System.IO.Path.GetFileNameWithoutExtension(path.ToString())); return; }
                        CloseHandle(h);
                    }
                }
                Say(null);
            }
            catch (Exception ex) { Log.Write("Game watch: " + ex.Message); }
            finally { Volatile.Write(ref _in, 0); }
        }
        private void Say(string game) { if (_last == game) return; _last = game; _change(game); }
        public void Dispose() { _timer.Dispose(); if (_game != IntPtr.Zero) CloseHandle(_game); }

        [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
        [DllImport("kernel32.dll")] private static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll")] private static extern uint WaitForSingleObject(IntPtr h, uint ms);
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern bool QueryFullProcessImageNameW(IntPtr h, int flags, StringBuilder path, ref int n);
    }
}

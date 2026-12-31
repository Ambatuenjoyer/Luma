using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using Microsoft.Win32;

namespace GoveeDreamView
{
    // Says which game runs. A game is a program that was started from the library folder of a game shop, or that
    // Windows itself has on its list of games, once it is in front. It counts until it closes or another game comes
    // to the front. When that one closes, the first is the game again.
    // Looks only at the program's path: it never opens the game's memory, so anti-cheat has nothing to object to.
    internal sealed class GameWatch : IDisposable
    {
        private static readonly Regex Library = new Regex(@"\\(steamapps\\common|GOG Galaxy\\Games|GOG Games|Epic Games|XboxGames|EA Games|Origin Games|Ubisoft Game Launcher\\games|Riot Games|Rockstar Games|Amazon Games\\Library|itch\\apps)\\|\\(\.minecraft|Minecraft Launcher|Microsoft\.4297127D64EC6[^\\]*)\\.*\\javaw?\.exe$|\\RuneLite\\", RegexOptions.IgnoreCase);
        // Programs that shops sell or bring along, and that stay open next to a game.
        private static readonly Regex Not = new Regex(@"\\(Epic Games\\(Launcher|Epic Online Services)|Riot Games\\Riot Client|Rockstar Games\\(Launcher|Social Club))\\|\\steamapps\\common\\(wallpaper_engine|SteamVR|Blender|Aseprite|Soundpad|OBS Studio|Steamworks Shared|Lossless Scaling|VTube Studio|Crosshair X|Voicemod|Borderless ?Gaming|DisplayFusion|Virtual Desktop|OVR ?Toolkit|XSOverlay|fpsVR|OVR Advanced Settings|Godot Engine|Krita|Desktop Mate|Streamer\.?bot|MyDockFinder)[^\\]*\\|\\LeagueClient[^\\]*\.exe$|(launcher|crash|report|setup|install|redist|settings|config)[^\\]*\.exe$", RegexOptions.IgnoreCase);
        // Windows lists a few of these when somebody pressed Win+G in them.
        private static readonly Regex Never = new Regex(@"^[a-z]:\\Windows\\|\\(chrome|firefox|librewolf|msedge|brave|opera|vivaldi|discord|spotify|steam|steamwebhelper|obs64|vlc|mpv|explorer|code|devenv|luma-[a-z]+)\.exe$", RegexOptions.IgnoreCase);
        private sealed class Running { public uint Pid; public string Name; public IntPtr Handle; }
        private readonly Action<string> _change; private readonly Timer _timer; private readonly string _pretend;
        private readonly List<Running> _running = new List<Running>(); // the one that was in front last is the game
        public int GamePid { get; private set; }
        private int _in; private uint _seen; private string _last;

        public GameWatch(Action<string> change, string pretend = null) // the file that stands for a running game in tests
        { _change = change; _pretend = pretend; _timer = new Timer(_ => Look(), null, 1000, pretend == null ? 2000 : 200); }

        public static bool IsGame(string path) => !Not.IsMatch(path) && (Library.IsMatch(path) || !Never.IsMatch(path) && Listed(path));

        // The list behind the Game Bar and game mode. Windows adds a program when it recognises it as a game.
        private static bool Listed(string path)
        {
            using (var list = Registry.CurrentUser.OpenSubKey(@"System\GameConfigStore\Children"))
                foreach (var name in list?.GetSubKeyNames() ?? new string[0])
                    using (var entry = list.OpenSubKey(name))
                        if (string.Equals(entry?.GetValue("MatchedExeFullPath") as string, path, StringComparison.OrdinalIgnoreCase)) return true;
            return false;
        }

        private void Look()
        {
            if (Interlocked.Exchange(ref _in, 1) == 1) return;
            try
            {
                if (_pretend != null) { Say(System.IO.File.Exists(_pretend) ? "test" : null, 0); return; }
                _running.RemoveAll(g => {
                    if (GetExitCodeProcess(g.Handle, out uint code) && code == 259) return false; // still running
                    CloseHandle(g.Handle); return true;
                });
                GetWindowThreadProcessId(GetForegroundWindow(), out uint pid);
                if (pid != 0 && pid != _seen && Check(pid)) _seen = pid;
                var game = _running.Count == 0 ? null : _running[_running.Count - 1];
                Say(game?.Name, (int)(game?.Pid ?? 0));
            }
            catch (Exception ex) { Log.Write("Game watch: " + ex.Message); }
            finally { Volatile.Write(ref _in, 0); }
        }

        // False if Windows did not say what the program is. Then it is asked again.
        private bool Check(uint pid)
        {
            int at = _running.FindIndex(g => g.Pid == pid);
            if (at >= 0) { var game = _running[at]; _running.RemoveAt(at); _running.Add(game); return true; }
            var h = OpenProcess(0x1000, false, pid); // the path and whether it runs, nothing else
            if (h == IntPtr.Zero) return false;
            var keep = false;
            try
            {
                var path = new StringBuilder(1024); int n = path.Capacity;
                if (!QueryFullProcessImageNameW(h, 0, path, ref n)) return false;
                if (keep = IsGame(path.ToString())) _running.Add(new Running { Pid = pid, Handle = h, Name = System.IO.Path.GetFileNameWithoutExtension(path.ToString()) });
                return true;
            }
            finally { if (!keep) CloseHandle(h); }
        }

        private void Say(string game, int pid)
        {
            if (_last == game && GamePid == pid) return;
            _last = game; GamePid = pid; _change(game);
        }
        public void Dispose() { _timer.Dispose(); foreach (var g in _running) CloseHandle(g.Handle); }

        [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
        [DllImport("kernel32.dll")] private static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll")] private static extern bool GetExitCodeProcess(IntPtr h, out uint code);
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern bool QueryFullProcessImageNameW(IntPtr h, int flags, StringBuilder path, ref int n);
    }
}

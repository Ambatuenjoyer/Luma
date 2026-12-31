using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;

namespace GoveeDreamView
{
    // Key combinations the owner saved in hotkeys.json. A device names one of them, it never sends keys.
    internal static class Hotkeys
    {
        public sealed class Hotkey { public string name { get; set; } public string keys { get; set; } }

        private static readonly string Store = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Luma", "core", "hotkeys.json");

        public static Dictionary<string, Hotkey> Read()
        {
            try { return Load(); }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is InvalidOperationException || ex is UnauthorizedAccessException)
            { Log.Write("hotkeys.json: " + ex.GetType().Name); return new Dictionary<string, Hotkey>(); }
        }

        private static Dictionary<string, Hotkey> Load()
        {
            var all = File.Exists(Store) ? new JavaScriptSerializer().Deserialize<Dictionary<string, Hotkey>>(File.ReadAllText(Store)) : null;
            return (all ?? new Dictionary<string, Hotkey>()).Where(h => h.Value != null && Parse(h.Value.keys, out _, out _)).ToDictionary(h => h.Key, h => h.Value);
        }

        // Throws when the file cannot be read: it is somebody's work and is not replaced by a new list.
        public static void Change(Action<Dictionary<string, Hotkey>> change)
        {
            var all = Load();
            change(all);
            var next = Store + ".tmp";
            File.WriteAllText(next, new JavaScriptSerializer().Serialize(all));
            if (File.Exists(Store)) File.Replace(next, Store, null); else File.Move(next, Store);
        }

        private static readonly Dictionary<string, Keys> Names = new Dictionary<string, Keys>(StringComparer.OrdinalIgnoreCase)
        {
            ["Esc"] = Keys.Escape, ["Del"] = Keys.Delete, ["Entf"] = Keys.Delete, ["Ins"] = Keys.Insert, ["Einfg"] = Keys.Insert,
            ["PgUp"] = Keys.PageUp, ["PgDn"] = Keys.PageDown, ["PgDown"] = Keys.PageDown, ["Page Up"] = Keys.PageUp, ["Page Down"] = Keys.PageDown,
            ["Backspace"] = Keys.Back, ["Print"] = Keys.PrintScreen, ["Plus"] = Keys.Oemplus, ["Minus"] = Keys.OemMinus, ["Pos1"] = Keys.Home, ["Ende"] = Keys.End,
            ["Break"] = Keys.Pause, ["Enter"] = Keys.Return, ["Leertaste"] = Keys.Space
        };
        private static readonly (string Name, Keys Key, string[] Also)[] Held =
        {
            ("Win", Keys.LWin, new[] { "windows", "super" }), ("Ctrl", Keys.ControlKey, new[] { "control", "strg" }),
            ("Alt", Keys.Menu, new string[0]), ("Shift", Keys.ShiftKey, new[] { "umschalt" })
        };

        // "ctrl + shift+m" becomes Ctrl, Shift and M, and the text "Ctrl+Shift+M".
        public static bool Parse(string text, out Keys[] keys, out string clean)
        {
            keys = null; clean = null;
            if (string.IsNullOrWhiteSpace(text) || text.Length > 60) return false;
            var held = new HashSet<Keys>();
            Keys key = Keys.None; string shown = null;
            foreach (var piece in text.Split('+'))
            {
                var part = piece.Trim();
                var hold = Held.FirstOrDefault(h => part.Equals(h.Name, StringComparison.OrdinalIgnoreCase) || h.Also.Contains(part.ToLowerInvariant()));
                if (hold.Name != null) { if (!held.Add(hold.Key)) return false; continue; }
                if (key != Keys.None || !One(part, out key, out shown)) return false;
            }
            if (key == Keys.None) return false;
            keys = Held.Where(h => held.Contains(h.Key)).Select(h => h.Key).Concat(new[] { key }).ToArray();
            clean = string.Join("+", Held.Where(h => held.Contains(h.Key)).Select(h => h.Name).Concat(new[] { shown }));
            return true;
        }

        private static bool One(string part, out Keys key, out string shown)
        {
            key = Keys.None; shown = null;
            if (part.Length == 1)
            {
                char c = char.ToUpperInvariant(part[0]);
                if (c < 128 && char.IsLetterOrDigit(c)) key = (Keys)c;
                else
                {
                    // Where the character lies depends on the keyboard. One that needs Shift itself is not a single key.
                    short at = VkKeyScan(part[0]);
                    if (at <= 0 || at > 255) return false;
                    key = (Keys)at;
                }
                shown = c.ToString();
                return true;
            }
            if (part == "" || !char.IsLetter(part[0]) || part.Contains(",")) return false; // Enum.TryParse would take numbers and lists.
            if (!Names.TryGetValue(part, out key) && !Enum.TryParse(part, true, out key)) return false;
            // Mouse buttons and the keys that are held, left and right, are not keys to press here.
            if (key < Keys.Back || key > (Keys)254 || key >= Keys.ShiftKey && key <= Keys.Menu || key == Keys.LWin || key == Keys.RWin || key >= Keys.LShiftKey && key <= Keys.RMenu)
                return false;
            shown = char.ToUpperInvariant(part[0]) + part.Substring(1);
            return true;
        }

        // Windows keeps these two for a person at the keyboard.
        public static bool Reserved(Keys[] keys) =>
            keys.Last() == Keys.L && keys.Contains(Keys.LWin) || keys.Last() == Keys.Delete && keys.Contains(Keys.ControlKey) && keys.Contains(Keys.Menu);

        // Null when Windows took the keys. Whether the program did something with them, nobody can tell.
        public static string Press(string id)
        {
            if (id == null || !Read().TryGetValue(id, out var hotkey) || !Parse(hotkey.keys, out var keys, out _)) return "unknown_hotkey";
            if (FrontIsAdministrator()) return "front_is_administrator";
            var down = keys.Select(k => Make(k, false)).ToArray();
            var up = keys.Reverse().Select(k => Make(k, true)).ToArray();
            uint sent = SendInput((uint)down.Length, down, Marshal.SizeOf(typeof(INPUT)));
            Thread.Sleep(50); // Games look at the keyboard only once per picture.
            uint back = SendInput((uint)up.Length, up, Marshal.SizeOf(typeof(INPUT)));
            return sent == down.Length && back == up.Length ? null : "input_blocked";
        }

        private static INPUT Make(Keys key, bool up)
        {
            bool extended = key >= Keys.PageUp && key <= Keys.Down || key == Keys.Insert || key == Keys.Delete || key == Keys.LWin || key == Keys.Apps ||
                key == Keys.Divide || key == Keys.NumLock || key == Keys.PrintScreen || key >= Keys.BrowserBack && key <= Keys.LaunchApplication2;
            return new INPUT { type = 1, ki = new KEYBDINPUT { vk = (ushort)key, scan = (ushort)MapVirtualKey((uint)key, 0), flags = (up ? 2u : 0) | (extended ? 1u : 0) } };
        }

        // Windows drops keys for a program with more rights than the Agent, and does not tell the sender.
        private static bool FrontIsAdministrator()
        {
            GetWindowThreadProcessId(GetForegroundWindow(), out uint pid);
            if (pid == 0) return false;
            var process = OpenProcess(0x1000, false, pid); // PROCESS_QUERY_LIMITED_INFORMATION
            if (process == IntPtr.Zero) return false; // Some games close themselves off, which says nothing about their rights.
            try
            {
                if (!OpenProcessToken(process, 8, out var token)) return Marshal.GetLastWin32Error() == 5 && !Elevated(GetCurrentProcess());
                CloseHandle(token);
                return Elevated(process) && !Elevated(GetCurrentProcess());
            }
            finally { CloseHandle(process); }
        }

        private static bool Elevated(IntPtr process)
        {
            if (!OpenProcessToken(process, 8, out var token)) return false;
            try { return GetTokenInformation(token, 20, out int elevated, 4, out _) && elevated != 0; }
            finally { CloseHandle(token); }
        }

        [StructLayout(LayoutKind.Sequential)] private struct KEYBDINPUT { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
        // As large as the member for the mouse, which is the largest of the three.
        [StructLayout(LayoutKind.Explicit, Size = 40)] private struct INPUT { [FieldOffset(0)] public uint type; [FieldOffset(8)] public KEYBDINPUT ki; }
        [DllImport("user32.dll", SetLastError = true)] private static extern uint SendInput(uint count, INPUT[] inputs, int size);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern short VkKeyScan(char c);
        [DllImport("user32.dll")] private static extern uint MapVirtualKey(uint key, uint kind);
        [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll")] private static extern IntPtr GetCurrentProcess();
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
        [DllImport("advapi32.dll", SetLastError = true)] private static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
        [DllImport("advapi32.dll")] private static extern bool GetTokenInformation(IntPtr token, int kind, out int value, int size, out int needed);
    }
}

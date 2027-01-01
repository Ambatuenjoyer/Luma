using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // "Hotkeys" under "Tablet and phone".
    internal sealed partial class DevicePages
    {
        private const string OneHotkey = "devices.hotkey:";

        private string HotkeyPage(string id, List<Row> rows)
        {
            var all = Hotkeys.Read();
            if (id == "devices.hotkeys")
            {
                Warning = "Type the keys, then Enter. A button of your tablet can press them. The name comes after that.";
                rows.Add(Item("entry", "add", "Keys, such as Ctrl+Shift+M"));
                rows.AddRange(all.Select(h => Item("page", OneHotkey + h.Key, h.Value.name, null, h.Value.name == h.Value.keys ? "Without a name" : h.Value.keys)));
                return "Hotkeys";
            }
            if (!all.TryGetValue(id.Substring(OneHotkey.Length), out var one)) { rows.Add(Item("text", "", "Not in the list")); return "Hotkeys"; }
            rows.Add(Item("text", "", "Keys", one.keys));
            rows.Add(Item("entry", "name", "Another name"));
            rows.Add(Item("button", "forget", "Remove"));
            return one.name;
        }

        private void DoHotkey(string id, string key, string text)
        {
            text = (text ?? "").Trim();
            if (id == "devices.hotkeys" && key == "add")
            {
                if (!Hotkeys.Parse(text, out var keys, out var clean)) { Tell("Luma does not know these keys. Write them like Ctrl+Shift+M, Alt+F4 or F13."); return; }
                if (Hotkeys.Reserved(keys)) { Tell("Windows does not let a program press " + clean + "."); return; }
                SaveHotkeys(all => {
                    if (all.Values.Any(h => h.keys == clean)) return;
                    if (all.Count >= 100) throw new ArgumentException("there are a hundred already.");
                    all[Key(clean, all.Keys)] = new Hotkeys.Hotkey { name = clean, keys = clean };
                }, "Added " + clean + ".");
                return;
            }
            var name = id.StartsWith(OneHotkey) ? id.Substring(OneHotkey.Length) : "";
            if (key == "name")
            {
                if (text.Length == 0 || text.Length > 40) { Tell("A name has 1 to 40 letters."); return; }
                SaveHotkeys(all => { if (all.TryGetValue(name, out var one)) one.name = text; }, "Saved.");
            }
            else if (key == "forget" && name != "") SaveHotkeys(all => all.Remove(name), "Removed. Devices can no longer press it.");
            else throw new ArgumentException("Unknown action.");
        }

        private void SaveHotkeys(Action<Dictionary<string, Hotkeys.Hotkey>> change, string done)
        {
            try { Hotkeys.Change(change); Tell(done); }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is InvalidOperationException || ex is UnauthorizedAccessException)
            { Tell("The list could not be saved: " + ex.Message); }
        }
    }
}

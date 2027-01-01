using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Management;
using System.Net.Http;
using System.Security.Cryptography;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // "Tablet and phone" in Luma's settings: network access, pairing codes, paired devices and the programs they may open.
    // Pages in the same form as those of LightSettings, drawn by the shell. Everything goes through Core's documented
    // local API. Only apps.json is a file of the Agent's own.
    internal sealed partial class DevicePages
    {
        private const string Api = "http://127.0.0.1:17643/v1/";
        private static readonly string Folder = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Luma", "core");
        // Shorter than the time LumaPipe gives an answer.
        private static readonly HttpClient Http = new HttpClient(new HttpClientHandler { UseProxy = false })
            { Timeout = TimeSpan.FromSeconds(2.5) };

        // What the shell is told lasts a moment. A code stays when the panel closes: it works once and ends by itself.
        private string adapter = "", code = "", note = "", shown = "", notedOn = "";
        private DateTime until, noted, looked;
        private int paired;
        private bool scripts;
        private volatile bool isPublic;
        private volatile string lookedFor;

        private static string TextOf(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) ? Convert.ToString(v) ?? "" : "";
        private static bool Flag(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) && v is bool yes && yes;
        private static IEnumerable<Row> Rows(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) && v is IEnumerable all ? all.OfType<Row>() : Enumerable.Empty<Row>();

        // Null when Core does not answer. "error" is set when it refuses.
        private static async Task<Row> Send(string method, string path, object body = null)
        {
            try
            {
                var key = ProtectedData.Unprotect(File.ReadAllBytes(Path.Combine(Folder, "owner.dpapi")), null, DataProtectionScope.CurrentUser);
                using var request = new HttpRequestMessage(new HttpMethod(method), Api + path);
                request.Headers.TryAddWithoutValidation("Authorization", "Bearer " + Encoding.UTF8.GetString(key));
                var json = new JavaScriptSerializer();
                if (body != null) request.Content = new StringContent(json.Serialize(body), Encoding.UTF8, "application/json");
                using var reply = await Http.SendAsync(request).ConfigureAwait(false);
                var text = await reply.Content.ReadAsStringAsync().ConfigureAwait(false);
                Row result = null;
                try
                {
                    var read = json.DeserializeObject(text);
                    result = read as Row ?? (read is object[] all ? new Row { ["items"] = all } : null);
                } catch (ArgumentException) { }
                result = result ?? new Row();
                if (!reply.IsSuccessStatusCode && !result.ContainsKey("error")) result["error"] = "refused";
                return result;
            }
            catch (Exception ex) when (ex is HttpRequestException || ex is TaskCanceledException || ex is IOException ||
                ex is UnauthorizedAccessException || ex is CryptographicException)
            {
                Log.Write("Devices: " + ex.GetType().Name);
                return null;
            }
        }

        private static Row Ask(string method, string path, object body = null) => Send(method, path, body).GetAwaiter().GetResult();

        // The installer opens Core's port for private networks only, so on a public one Windows keeps every device out and
        // nobody would know why. Asked beside the page, which has to answer quickly: the next answer has it.
        // Nothing here changes the network or the firewall.
        private void LookAtNetwork(string name)
        {
            if (name == lookedFor && DateTime.UtcNow - looked < TimeSpan.FromSeconds(4)) return;
            if (name != lookedFor) isPublic = false;
            lookedFor = name; looked = DateTime.UtcNow;
            Task.Run(() =>
            {
                try
                {
                    bool found = false;
                    using (var search = new ManagementObjectSearcher(@"root\StandardCimv2", "SELECT InterfaceAlias, NetworkCategory FROM MSFT_NetConnectionProfile"))
                    using (var all = search.Get())
                        foreach (ManagementBaseObject one in all)
                            using (one) if (one["InterfaceAlias"] as string == name && Convert.ToInt32(one["NetworkCategory"]) == 0) found = true;
                    if (name == lookedFor) isPublic = found;
                }
                catch (Exception ex) { Log.Write("Network category: " + ex.GetType().Name); }
            });
        }

        private static string AppsFile => Path.Combine(Folder, "apps.json");
        private static Dictionary<string, string> ReadApps()
        {
            try
            {
                if (File.Exists(AppsFile))
                    return new JavaScriptSerializer().Deserialize<Dictionary<string, string>>(File.ReadAllText(AppsFile)) ?? new Dictionary<string, string>();
            }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is InvalidOperationException) { Log.Write("apps.json: " + ex.GetType().Name); }
            return new Dictionary<string, string>();
        }

        // Core accepts letters, digits, - and _ in the name of an app.
        internal static string Key(string name, ICollection<string> taken)
        {
            var clean = new string(name.Select(c => c < 128 && char.IsLetterOrDigit(c) ? c : '-').ToArray());
            clean = string.Join("-", clean.Split(new[] { '-' }, StringSplitOptions.RemoveEmptyEntries));
            if (clean == "") clean = "app";
            if (clean.Length > 60) clean = clean.Substring(0, 60).TrimEnd('-');
            var key = clean;
            for (int i = 2; taken.Contains(key); i++) key = clean + "-" + i;
            return key;
        }

        private void Tell(string text) { note = text; noted = DateTime.UtcNow; notedOn = shown; }

        private bool Did(Row reply, string done)
        {
            bool ok = reply != null && !reply.ContainsKey("error");
            Tell(reply == null ? "Luma Core does not answer." : ok ? done : "That did not work: " + TextOf(reply, "error").Replace('_', ' ') + ".");
            return ok;
        }

        private void WriteApps(Action<Dictionary<string, string>> change, string done)
        {
            try
            {
                // A file with a typing mistake is somebody's work. Never replace it with a new list.
                var all = File.Exists(AppsFile)
                    ? new JavaScriptSerializer().Deserialize<Dictionary<string, string>>(File.ReadAllText(AppsFile)) ?? new Dictionary<string, string>()
                    : new Dictionary<string, string>();
                change(all);
                var next = AppsFile + ".tmp";
                File.WriteAllText(next, new JavaScriptSerializer().Serialize(all));
                if (File.Exists(AppsFile)) File.Replace(next, AppsFile, null); else File.Move(next, AppsFile);
                Tell(done);
            }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is InvalidOperationException || ex is UnauthorizedAccessException)
            {
                Tell("The list could not be saved: " + ex.Message);
            }
        }

        // {"op":"setup","id":"devices"}, and setup.set and setup.do as in LightSettings.
        public Row Handle(Row q)
        {
            lock (Http)
            {
                string op = TextOf(q, "op"), id = TextOf(q, "id");
                shown = id;
                bool picked = false;
                if (op == "setup.set") Set(id, q.TryGetValue("values", out var v) ? v as Row : null);
                else if (op == "setup.do") picked = Do(id, TextOf(q, "key"), TextOf(q, "path"));
                else if (op != "setup") throw new ArgumentException("Unknown op.");
                var rows = Page(id, out var title);
                return new Row
                {
                    ["id"] = id, ["title"] = title, ["note"] = !Urgent && notedOn == id && DateTime.UtcNow - noted < TimeSpan.FromSeconds(20) ? note : Warning,
                    ["picked"] = picked, ["missing"] = new string[0], ["settings"] = rows
                };
            }
        }
        private string Warning = "";
        private bool Urgent; // The warning goes before what was just done.

        private static Row Item(string type, string key, string label, object value = null, string hint = "", string[] values = null) => new Row
        {
            ["type"] = type, ["key"] = key, ["label"] = label, ["value"] = value, ["hint"] = hint, ["values"] = values ?? new string[0],
            ["min"] = 0, ["max"] = 0, ["step"] = 0
        };
        private static string Caption(Row a) => TextOf(a, "name") + ", " + TextOf(a, "address");
        private static string Count(int n, string one, string many) => n == 0 ? "None yet" : n == 1 ? "1 " + one : n + " " + many;

        private List<Row> Page(string id, out string title)
        {
            Warning = ""; Urgent = false;
            title = "Tablet and phone";
            var rows = new List<Row>();
            if (id == "devices.apps")
            {
                title = "Programs they may open";
                Warning = "Installed Steam games are found without this list.";
                rows.Add(Item("file", "program", "Add a program"));
                rows.AddRange(ReadApps().Select(a => Item("page", "devices.app:" + a.Key, a.Key.Replace('-', ' '), null, a.Value)));
                return rows;
            }
            if (id.StartsWith("devices.app:"))
            {
                var name = id.Substring(12);
                title = name.Replace('-', ' ');
                if (ReadApps().TryGetValue(name, out var path)) { Warning = path; rows.Add(Item("button", "forget", "Remove from the list")); }
                else rows.Add(Item("text", "", "Not in the list"));
                return rows;
            }
            if (id.StartsWith("rules")) { title = RulePage(id, rows); return rows; }
            if (id.StartsWith("devices.hotkey")) { title = HotkeyPage(id, rows); return rows; }
            if (id == "server.copies") { title = "Copies of your setup"; CopiesPage(rows); return rows; }
            if (id.StartsWith("server.copy:")) { title = CopyPage(rows, id.Substring(12)); return rows; }
            if (id.StartsWith("server.tablet")) { title = TabletPage(id, rows); return rows; }
            if (id == "server") { title = "Analytics server"; ServerPage(rows); return rows; }
            if (id != "devices" && id != "devices.paired" && !id.StartsWith("devices.one:")) throw new ArgumentException("Unknown page.");

            var now = Ask("GET", "remote");
            var devices = Rows(now, "devices").ToArray();
            // A device used the code, or its time is up.
            if (code != "" && now != null && (!Flag(now, "pairing") || DateTime.UtcNow > until))
            {
                code = "";
                Tell(devices.Length > paired ? "Device paired." : "The code is no longer valid.");
            }
            if (now == null) { rows.Add(Item("text", "", "Luma Core", "does not answer")); return rows; }
            if (id == "devices.paired")
            {
                title = "Paired devices";
                rows.AddRange(devices.Select(d => Item("page", "devices.one:" + TextOf(d, "id"), TextOf(d, "name"), null, "Since " + Since(d))));
                if (rows.Count == 0) rows.Add(Item("text", "", "None yet"));
                return rows;
            }
            if (id != "devices")
            {
                var device = devices.FirstOrDefault(d => TextOf(d, "id") == id.Substring(12));
                title = device == null ? "Paired devices" : TextOf(device, "name");
                if (device == null) rows.Add(Item("text", "", "No longer paired"));
                else { rows.Add(Item("text", "", "Paired since", Since(device))); rows.Add(Item("button", "unpair", "Remove this device")); }
                return rows;
            }

            bool on = Flag(now, "enabled");
            string address = TextOf(now, "listening");
            var adapters = Rows(now, "adapters").ToArray();
            rows.Add(Item("boolean", "enabled", "Allow access from your network", on));
            if (!on)
            {
                if (adapters.Length == 0) rows.Add(Item("text", "", "Network", "not connected"));
                else rows.Add(Item("combobox", "adapter", "Network", Caption(Chosen(now, adapters)), "", adapters.Select(Caption).ToArray()));
            }
            else
            {
                rows.Add(Item("text", "", "Address", address != "" ? address : TextOf(now, "error") == "address_unavailable" ? "taken by another program" : "waiting for the network"));
                LookAtNetwork(TextOf(Chosen(now, adapters), "name"));
                if (isPublic)
                {
                    Urgent = true;
                    Warning = "Windows treats this network as public and blocks your devices. At home, set it to private there:";
                    rows.Add(Item("button", "network", "Open the network in Windows settings"));
                }
                if (code != "")
                {
                    rows.Add(Item("headline", "code", code, null, "Type this on your device within five minutes"));
                    rows.Add(Item("button", "withdraw", "Withdraw the code"));
                }
                else if (address != "")
                {
                    if (!isPublic) Warning = "Press Connect on your device. This PC then asks you.";
                    rows.Add(Item("button", "pair", "Pair with a code instead"));
                    rows.Add(Item("boolean", "scripts", "A code also allows my scripts", scripts));
                }
            }
            rows.Add(Item("page", "devices.paired", "Paired devices", null, Count(devices.Length, "device", "devices")));
            rows.Add(Item("page", "devices.apps", "Programs they may open", null, Count(ReadApps().Count, "program", "programs")));
            rows.Add(Item("page", "devices.hotkeys", "Hotkeys", null, Count(Hotkeys.Read().Count, "hotkey", "hotkeys")));
            return rows;
        }

        // Luma Server, which keeps the activity for good. See docs/CORE.md.
        private void ServerPage(List<Row> rows)
        {
            var now = Ask("GET", "server");
            if (now == null || now.ContainsKey("error") && !now.ContainsKey("connected")) { rows.Add(Item("text", "", "Luma Core", "does not answer")); return; }
            if (!Flag(now, "connected"))
            {
                Warning = "Copy the line that begins with luma-server from the log of the server, then:";
                rows.Add(Item("button", "connect", "Connect with the copied line"));
                return;
            }
            string error = TextOf(now, "error"), last = TextOf(now, "last"), waiting = TextOf(now, "waiting");
            rows.Add(Item("text", "", "Address", TextOf(now, "address")));
            rows.Add(Item("text", "", "Server", error == "access_ended" ? "ended the access" : error != "" ? "not reachable" : last == "" ? "connecting" : Flag(now, "old") ? "connected, needs an update" : "connected"));
            rows.Add(Item("text", "", "Last sent", last == "" ? "not since the start" : DateTimeOffset.FromUnixTimeMilliseconds(Convert.ToInt64(now["last"])).ToLocalTime().ToString("t")));
            rows.Add(Item("text", "", "Still to send", waiting == "0" ? "nothing" : waiting == "1" ? "1 entry" : waiting + " entries"));
            if (error == "access_ended") Warning = "Disconnect, then connect again with a new line from its log.";
            else rows.Add(Item("button", "send", "Send now"));
            if (error == "") rows.Add(Item("page", "server.copies", "Copies of your setup", null, "Dock, lights, display profiles and more"));
            if (error == "") rows.Add(Item("page", "server.tablets", "Tablets it manages", null, "Install apps and change settings there"));
            rows.Add(Item("button", "part", "Disconnect"));
        }

        // What the server keeps of this PC's setup, and of PCs before it. Core makes them by itself.
        private Row[] copies = new Row[0];
        private static string When(object at)
        {
            var day = DateTimeOffset.FromUnixTimeMilliseconds(Convert.ToInt64(at)).ToLocalTime();
            var name = day.Date == DateTime.Today ? "Today" : day.Date == DateTime.Today.AddDays(-1) ? "Yesterday" : day.ToString("d MMMM", System.Globalization.CultureInfo.InvariantCulture);
            return name + ", " + day.ToString("t");
        }

        private bool Refused(Row reply, List<Row> rows)
        {
            var error = TextOf(reply, "error");
            if (reply != null && error == "") return false;
            rows.Add(Item("text", "", reply == null ? "Luma Core" : "Server", reply == null ? "does not answer" : error == "server_too_old" ? "needs an update for this" : "not reachable"));
            return true;
        }

        private void CopiesPage(List<Row> rows)
        {
            var now = Ask("GET", "setup");
            if (Refused(now, rows)) return;
            var last = now.TryGetValue("restored", out var r) ? r as Row : null;
            Warning = TextOf(last, "status") == "failed" ? "The last try did not work, nothing or not all was put back." : TextOf(last, "status") == "running" ? "One is being put back. Luma restarts for it." : "A new one is made by itself when something changed.";
            copies = Rows(now, "copies").ToArray();
            rows.Add(Item("button", "copy", "Make one now"));
            // After Windows was installed again, those of the old one are what somebody is looking for.
            rows.AddRange(copies.Take(40).Select(c => Item("page", "server.copy:" + TextOf(c, "id"), When(c["at"]), null, Flag(c, "own") ? "This PC" : TextOf(c, "pc") + ", before")));
            if (copies.Length == 0) rows.Add(Item("text", "", "None yet"));
        }

        private string CopyPage(List<Row> rows, string copy)
        {
            var one = copies.FirstOrDefault(c => TextOf(c, "id") == copy);
            var name = one == null ? "Copy of your setup" : When(one["at"]);
            var now = Ask("GET", "setup/" + copy);
            if (Refused(now, rows)) return name;
            Warning = "Luma closes for a few seconds. What is there now is saved as a copy first.";
            foreach (var part in new[] { ("pinned_apps", "Pinned apps"), ("lights", "Lights"), ("scenes", "Light scenes"), ("effects", "Imported effects"),
                ("display_profiles", "Display profiles"), ("routines", "Rules"), ("calendar_entries", "Calendar entries") })
                if (TextOf(now, part.Item1) is var n && n != "" && n != "0") rows.Add(Item("text", "", part.Item2, n));
            rows.Add(Item("button", "restore", "Put this back"));
            var programs = Rows(now, "programs").ToArray();
            if (programs.Length > 0)
            {
                // A tablet or a click can start these. They come from outside this PC, so they are shown and asked for separately.
                rows.Add(Item("button", "restore.all", "Put it back with these programs"));
                rows.AddRange(programs.Take(60).Select(p => Item("text", "", TextOf(p, "name"), TextOf(p, "does"))));
            }
            return name;
        }

        private void Connect()
        {
            string text = "";
            // The clipboard answers only a thread of this kind.
            var look = new Thread(() => { try { text = Clipboard.GetText(); } catch (ExternalException) { } }) { IsBackground = true };
            look.SetApartmentState(ApartmentState.STA);
            look.Start();
            if (!look.Join(1000)) { Tell("Another program keeps the clipboard busy. Try again."); return; }
            var line = Regex.Match(text ?? "", @"\bluma-server\s+([A-Za-z0-9.-]{1,253}(?::\d{1,5})?)\s+([0-9A-Za-z]{5}(?:-[0-9A-Za-z]{5}){3})\b");
            if (!line.Success) { Tell("The clipboard does not have that line."); return; }
            if (line.Groups[1].Value.StartsWith("ADDRESS-OF")) { Tell("The server does not know its address. Put it in place of ADDRESS-OF-THIS-SERVER first."); return; }
            var reply = Ask("PUT", "server", new { address = line.Groups[1].Value, code = line.Groups[2].Value });
            switch (TextOf(reply, "error"))
            {
                case "wrong_or_used_code": Tell("The code is used up. The newest line in the log has another one."); break;
                case "server_unreachable": Tell("No answer from " + line.Groups[1].Value + "."); break;
                default: Did(reply, "Connected. The first upload takes a moment."); break;
            }
        }

        private static string Since(Row device) => DateTimeOffset.FromUnixTimeMilliseconds(Convert.ToInt64(device["paired_at"])).ToLocalTime().ToString("d");
        private Row Chosen(Row now, Row[] adapters) =>
            adapters.FirstOrDefault(a => TextOf(a, "id") == adapter) ?? adapters.FirstOrDefault(a => TextOf(a, "id") == TextOf(now, "adapter")) ?? adapters.FirstOrDefault();

        private void Set(string id, Row values)
        {
            if (id.StartsWith("rules")) { SetRule(id, values); return; }
            if (id.StartsWith("server.tablet")) { SetTablet(id, values); return; }
            if (id != "devices" || values == null || values.Count != 1) throw new ArgumentException("One value is needed.");
            var one = values.First();
            if (one.Key == "scripts" && one.Value is bool allow) { scripts = allow; return; }
            if (one.Key != "enabled" && one.Key != "adapter") throw new ArgumentException("Unknown setting.");
            var now = Ask("GET", "remote");
            var adapters = Rows(now, "adapters").ToArray();
            if (one.Key == "adapter")
            {
                adapter = TextOf(adapters.FirstOrDefault(a => Caption(a) == one.Value as string) ?? throw new ArgumentException("Unknown choice."), "id");
                return;
            }
            if (!(one.Value is bool on)) throw new ArgumentException("enabled must be true or false.");
            if (now == null) { Tell("Luma Core does not answer."); return; }
            if (on && adapters.Length == 0) { Tell("This PC is not connected to a network."); return; }
            // Off keeps the adapter, whether or not it is there at the moment.
            var use = on ? TextOf(Chosen(now, adapters), "id") : TextOf(now, "adapter");
            if (Did(Ask("PUT", "remote", new { enabled = on, adapter = use }), on ? "Network access is on." : "Network access is off.") && !on) code = "";
        }

        // Returns whether a picked file was taken: the panel is closed then, so the shell shows the note as a notice.
        private bool Do(string id, string key, string path)
        {
            if (id == "devices" && key == "pair")
            {
                var scopes = new List<string> { "read", "apps", "media", "lighting", "display", "audio", "sleep", "assistant" };
                if (scripts) scopes.Add("scripts");
                paired = Rows(Ask("GET", "remote"), "devices").Count();
                var reply = Ask("POST", "remote/pairing", new { scopes });
                if (TextOf(reply, "code") == "") { Tell("No code. Check that network access is on."); return false; }
                code = TextOf(reply, "code");
                until = DateTime.UtcNow.AddSeconds(Convert.ToInt32(reply["expires_in"]));
                note = "";
            }
            else if (id.StartsWith("rules")) DoRule(id, key);
            else if (id.StartsWith("devices.hotkey")) DoHotkey(id, key, path);
            else if (id.StartsWith("server.tablet")) return DoTablet(id, key, path);
            else if (id == "server" && key == "connect") Connect();
            else if (id == "server" && key == "send") Did(Ask("POST", "server/send"), "Sending.");
            else if (id == "server.copies" && key == "copy") Did(Ask("POST", "setup"), "Saved.");
            else if (id.StartsWith("server.copy:") && (key == "restore" || key == "restore.all"))
                Did(Ask("POST", "setup/" + id.Substring(12) + "/restore", new { programs = key == "restore.all" }), "Luma restarts for a moment.");
            else if (id == "server" && key == "part") Did(Ask("DELETE", "server"), "Disconnected. What the server has stays there.");
            else if (id == "devices" && key == "network") Process.Start("ms-settings:network-status")?.Dispose();
            else if (id == "devices" && key == "withdraw") { if (Did(Ask("DELETE", "remote/pairing"), "The code is withdrawn.")) code = ""; }
            else if (id.StartsWith("devices.one:") && key == "unpair")
                Did(Ask("DELETE", "devices/" + Uri.EscapeDataString(id.Substring(12))), "Device removed. It has no access any more.");
            else if (id.StartsWith("devices.app:") && key == "forget") WriteApps(all => all.Remove(id.Substring(12)), "Removed. Devices can no longer open it.");
            else if (id == "devices.apps" && key == "program")
            {
                if (!path.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) || !File.Exists(path)) throw new ArgumentException("A program is needed.");
                var name = FileVersionInfo.GetVersionInfo(path).FileDescription;
                if (string.IsNullOrWhiteSpace(name)) name = Path.GetFileNameWithoutExtension(path);
                WriteApps(all => {
                    if (!all.Values.Contains(path, StringComparer.OrdinalIgnoreCase)) all[Key(name.Trim(), all.Keys)] = path;
                }, "Your devices may open " + name.Trim());
                return true;
            }
            else throw new ArgumentException("Unknown action.");
            return false;
        }
    }
}

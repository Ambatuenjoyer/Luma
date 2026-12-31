using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // Pairing codes, paired devices and the programs they may open. Everything goes
    // through Core's documented local API. Only apps.json is a file of the Agent's own.
    internal sealed class DevicePanel : IDisposable
    {
        private const string Api = "http://127.0.0.1:17643/v1/";
        private static readonly string Folder = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Luma", "core");
        private static readonly HttpClient Http = new HttpClient(new HttpClientHandler { UseProxy = false })
            { Timeout = TimeSpan.FromSeconds(8) };

        private readonly SynchronizationContext ui;
        private readonly EventWaitHandle open = new EventWaitHandle(false, EventResetMode.AutoReset, @"Local\Luma.Agent.v1.Devices");
        private readonly RegisteredWaitHandle show;
        private readonly System.Windows.Forms.Timer follow = new System.Windows.Forms.Timer { Interval = 1500 };
        private Form form;
        private ComboBox adapters;
        private ListBox devices, apps;
        private CheckBox scripts;
        private Label state, code, status;
        private Button toggle, pairing, unpair, forget;
        private Row last;
        private DateTime until;
        private bool busy, disposed;

        public DevicePanel(SynchronizationContext context)
        {
            ui = context;
            show = ThreadPool.RegisterWaitForSingleObject(open, (_, __) => ui.Post(_ => ShowPanel(), null), null, Timeout.Infinite, false);
            follow.Tick += async (_, __) => await Refresh();
        }

        private sealed class Choice
        {
            public string Id, Caption;
            public override string ToString() => Caption;
        }
        private static string TextOf(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) ? Convert.ToString(v) ?? "" : "";
        private static bool Flag(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) && v is bool yes && yes;
        private static IEnumerable<Row> Rows(Row row, string key) =>
            row != null && row.TryGetValue(key, out var v) && v is IEnumerable all ? all.OfType<Row>() : Enumerable.Empty<Row>();

        // Null when Core does not answer. "error" is set when it refuses.
        private static async Task<Row> Ask(string method, string path, object body = null)
        {
            try
            {
                var key = ProtectedData.Unprotect(File.ReadAllBytes(Path.Combine(Folder, "owner.dpapi")), null, DataProtectionScope.CurrentUser);
                using var request = new HttpRequestMessage(new HttpMethod(method), Api + path);
                request.Headers.TryAddWithoutValidation("Authorization", "Bearer " + Encoding.UTF8.GetString(key));
                var json = new JavaScriptSerializer();
                if (body != null) request.Content = new StringContent(json.Serialize(body), Encoding.UTF8, "application/json");
                using var reply = await Http.SendAsync(request);
                var text = await reply.Content.ReadAsStringAsync();
                Row result = null;
                try { result = json.DeserializeObject(text) as Row; } catch (ArgumentException) { }
                result = result ?? new Row();
                if (!reply.IsSuccessStatusCode && !result.ContainsKey("error")) result["error"] = "refused";
                return result;
            }
            catch (Exception ex) when (ex is HttpRequestException || ex is TaskCanceledException || ex is IOException ||
                ex is UnauthorizedAccessException || ex is CryptographicException)
            {
                Log.Write("Device panel: " + ex.GetType().Name);
                return null;
            }
        }

        private async Task Refresh()
        {
            if (disposed || busy || form == null || form.IsDisposed) return;
            busy = true;
            try
            {
                var next = await Ask("GET", "remote");
                if (disposed || form == null || form.IsDisposed) return;
                // A device used the code, or its time is up.
                if (until != default && (!Flag(next, "pairing") || DateTime.UtcNow > until))
                {
                    bool paired = Rows(next, "devices").Count() > Rows(last, "devices").Count();
                    until = default;
                    code.Text = "";
                    status.Text = paired ? "Device paired." : "The code is no longer valid.";
                }
                last = next;
                Render();
            }
            finally { busy = false; }
        }

        private async Task Run(string method, string path, object body, string done)
        {
            var reply = await Ask(method, path, body);
            if (form == null || form.IsDisposed) return;
            status.Text = reply == null ? "Luma Core does not answer." :
                reply.ContainsKey("error") ? "That did not work: " + TextOf(reply, "error").Replace('_', ' ') + "." : done;
            await Refresh();
        }

        private static void Fill(ListControl control, IList items, IEnumerable<Choice> wanted, string preferred = null)
        {
            var choices = wanted.ToArray();
            if (items.Cast<Choice>().Select(c => (c.Id, c.Caption)).SequenceEqual(choices.Select(c => (c.Id, c.Caption)))) return;
            var old = control.SelectedIndex >= 0 ? ((Choice)items[control.SelectedIndex]).Id : preferred;
            items.Clear();
            foreach (var c in choices) items.Add(c);
            int at = Array.FindIndex(choices, c => c.Id == old);
            control.SelectedIndex = at >= 0 ? at : control is ComboBox && choices.Length > 0 ? 0 : -1;
        }

        private void Render()
        {
            bool on = Flag(last, "enabled");
            string address = TextOf(last, "listening");
            state.Text = last == null ? "Luma Core does not answer." :
                !on ? "Off. Only programs on this PC can reach Luma Core." :
                address != "" ? "On. Address for your device:  " + address :
                TextOf(last, "error") == "address_unavailable" ? "On, but the address is taken by another program. Trying again." :
                "On, waiting for the network connection.";
            if (on && address != "" && PublicNetwork())
                state.Text += "\r\nWindows treats this network as public and its firewall keeps devices out. Set it to private in Settings, Network.";
            if (!adapters.DroppedDown)
                Fill(adapters, adapters.Items, Rows(last, "adapters").Select(a => new Choice { Id = TextOf(a, "id"),
                    Caption = TextOf(a, "name") + "   ·   " + TextOf(a, "address") }), TextOf(last, "adapter"));
            Fill(devices, devices.Items, Rows(last, "devices").Select(d => new Choice { Id = TextOf(d, "id"),
                Caption = TextOf(d, "name") + "   ·   since " +
                    DateTimeOffset.FromUnixTimeMilliseconds(Convert.ToInt64(d["paired_at"])).ToLocalTime().ToString("d") }));
            Fill(apps, apps.Items, ReadApps().Select(a => new Choice { Id = a.Key, Caption = a.Key.Replace('-', ' ') + "   ·   " + a.Value }));
            toggle.Text = on ? "Turn off" : "Turn on";
            toggle.Enabled = last != null && (on || adapters.Items.Count > 0);
            adapters.Enabled = last != null && !on;
            pairing.Enabled = address != "";
            pairing.Text = until == default ? "Pair a device" : "New code";
            unpair.Enabled = devices.SelectedIndex >= 0;
            forget.Enabled = apps.SelectedIndex >= 0;
        }

        // The installer opens Core's port for private networks only.
        private static bool PublicNetwork()
        {
            try
            {
                dynamic manager = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("DCB00C01-570F-4A9B-8D69-199FDBA5723B")));
                foreach (dynamic network in manager.GetNetworks(1)) if ((int)network.GetCategory() == 0) return true;
            }
            catch (Exception ex) { Log.Write("Network category: " + ex.GetType().Name); }
            return false;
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

        private void WriteApps(Action<Dictionary<string, string>> change)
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
            }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is InvalidOperationException || ex is UnauthorizedAccessException)
            {
                status.Text = "The list could not be saved: " + ex.Message;
            }
            Render();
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

        private void AddApp()
        {
            using var pick = new OpenFileDialog { Title = "Allow a program", Filter = "Programs (*.exe)|*.exe", CheckFileExists = true };
            if (pick.ShowDialog(form) != DialogResult.OK) return;
            var name = FileVersionInfo.GetVersionInfo(pick.FileName).FileDescription;
            if (string.IsNullOrWhiteSpace(name)) name = Path.GetFileNameWithoutExtension(pick.FileName);
            WriteApps(all => {
                if (!all.Values.Contains(pick.FileName, StringComparer.OrdinalIgnoreCase)) all[Key(name.Trim(), all.Keys)] = pick.FileName;
            });
        }

        private async Task Pair()
        {
            var scopes = new List<string> { "read", "apps", "media", "lighting", "display", "audio" };
            if (scripts.Checked) scopes.Add("scripts");
            pairing.Enabled = false;
            var reply = await Ask("POST", "remote/pairing", new { scopes });
            if (form == null || form.IsDisposed) return;
            if (TextOf(reply, "code") == "") { status.Text = "No code. Check that network access is on."; await Refresh(); return; }
            code.Text = TextOf(reply, "code");
            until = DateTime.UtcNow.AddSeconds(Convert.ToInt32(reply["expires_in"]));
            status.Text = "Type this code on your device within five minutes. It works once.";
            await Refresh();
        }

        private async void ShowPanel()
        {
            if (disposed) return;
            if (form == null || form.IsDisposed) Build();
            form.Show(); form.WindowState = FormWindowState.Normal; form.Activate();
            Render();
            follow.Start();
            await Refresh();
        }

        private void Build()
        {
            var bg = Color.FromArgb(22, 24, 29);
            var card = Color.FromArgb(38, 41, 49);
            var accent = Color.FromArgb(178, 205, 252);
            last = null; until = default;
            form = new Form { Text = "Luma Devices", StartPosition = FormStartPosition.CenterScreen,
                ClientSize = new Size(650, 640), Font = new Font("Segoe UI", 10), BackColor = bg, ForeColor = Color.WhiteSmoke,
                FormBorderStyle = FormBorderStyle.FixedDialog, MaximizeBox = false, AutoScaleMode = AutoScaleMode.Dpi,
                AutoScaleDimensions = new SizeF(96, 96), AutoScroll = true };
            form.FormClosed += async (_, __) => {
                follow.Stop();
                if (until != default) { until = default; await Ask("DELETE", "remote/pairing"); }
            };
            Label Line(string text, int y, int h = 26, bool title = false)
            {
                var label = new Label { Text = text, Left = 24, Top = y, Width = 602, Height = h,
                    ForeColor = title ? accent : Color.Gainsboro, Font = title ? new Font(form.Font, FontStyle.Bold) : form.Font };
                form.Controls.Add(label); return label;
            }
            Button ActionAt(string title, int x, int y, int width, Action handler)
            {
                var b = new Button { Left = x, Top = y, Width = width, Height = 32, Text = title, FlatStyle = FlatStyle.Flat,
                    BackColor = card, ForeColor = Color.WhiteSmoke, UseVisualStyleBackColor = false };
                b.FlatAppearance.BorderSize = 0; b.Click += (_, __) => handler(); form.Controls.Add(b); return b;
            }
            ListBox ListAt(int y, int height)
            {
                var box = new ListBox { Left = 24, Top = y, Width = 381, Height = height, BackColor = card, ForeColor = Color.WhiteSmoke,
                    BorderStyle = BorderStyle.None, IntegralHeight = false };
                box.SelectedIndexChanged += (_, __) => { unpair.Enabled = devices.SelectedIndex >= 0; forget.Enabled = apps.SelectedIndex >= 0; };
                form.Controls.Add(box); return box;
            }
            Line("CONTROL LUMA FROM YOUR NETWORK", 20, 24, true);
            state = Line("", 48, 62);
            adapters = new ComboBox { Left = 24, Top = 116, Width = 381, DropDownStyle = ComboBoxStyle.DropDownList,
                BackColor = card, ForeColor = Color.WhiteSmoke, FlatStyle = FlatStyle.Flat };
            form.Controls.Add(adapters);
            toggle = ActionAt("Turn on", 417, 113, 209, async () => {
                bool on = Flag(last, "enabled");
                await Run("PUT", "remote", new { enabled = !on, adapter = (adapters.SelectedItem as Choice)?.Id },
                    on ? "Network access is off." : "Network access is on.");
            });
            pairing = ActionAt("Pair a device", 417, 158, 209, async () => await Pair());
            code = new Label { Left = 24, Top = 156, Width = 381, Height = 42, Font = new Font("Consolas", 20, FontStyle.Bold), ForeColor = accent };
            form.Controls.Add(code);
            scripts = new CheckBox { Left = 26, Top = 202, Width = 600, Height = 26, Text = "New devices may also run my approved scripts", ForeColor = Color.Gainsboro };
            form.Controls.Add(scripts);
            Line("PAIRED DEVICES", 246, 24, true);
            devices = ListAt(276, 84);
            unpair = ActionAt("Remove device", 417, 276, 209, async () => {
                if (devices.SelectedItem is Choice c) await Run("DELETE", "devices/" + c.Id, null, "Device removed. It has no access any more.");
            });
            Line("PROGRAMS THEY MAY OPEN", 380, 24, true);
            apps = ListAt(410, 130);
            ActionAt("Add a program", 417, 410, 209, AddApp);
            forget = ActionAt("Remove program", 417, 450, 209, () => { if (apps.SelectedItem is Choice c) WriteApps(all => all.Remove(c.Id)); });
            Line("Installed Steam games are\r\nfound without this list.", 0, 0).SetBounds(417, 492, 209, 48);
            status = Line("Connections are encrypted. Each device needs its own code.", 560, 60);
        }

        public void Dispose()
        {
            disposed = true;
            show.Unregister(null); open.Dispose(); follow.Dispose(); form?.Dispose();
        }
    }
}

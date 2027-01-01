using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;

namespace GoveeDreamView
{
    internal sealed class EffectSetting
    {
        public string Key, Label, Type, Default; public double Min, Max; public string[] Values;
        // Only what the script declared is accepted. Returns null for anything else.
        public object Check(object v)
        {
            var s = Convert.ToString(v, System.Globalization.CultureInfo.InvariantCulture) ?? "";
            switch (Type)
            {
                case "number": case "hue":
                    return double.TryParse(s, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var n) && !double.IsNaN(n) && !double.IsInfinity(n) ? (object)Math.Max(Min, Math.Min(Max, n)) : null;
                case "boolean": return s == "1" || s.Equals("true", StringComparison.OrdinalIgnoreCase) ? true : s == "0" || s.Equals("false", StringComparison.OrdinalIgnoreCase) ? (object)false : null;
                case "color": return Regex.IsMatch(s, "^#[0-9a-fA-F]{6}$") ? s : null;
                case "combobox": return Values.Contains(s) ? s : null;
                default: return s.Length <= 200 ? s : null;
            }
        }
    }

    internal sealed class EffectFile
    {
        public string Id, Path, Title, By, About; public List<EffectSetting> Settings = new List<EffectSetting>();
        public List<string> Missing = new List<string>(); public DateTime Stamp; public bool Events, Palette, Sound;

        private static readonly string[] Known = { "engine.audio", "engine.audio.level" };
        public static EffectFile Read(string path)
        {
            var info = new FileInfo(path);
            if (info.Length > 4 << 20) throw new ArgumentException("The effect is larger than 4 MB.");
            var html = File.ReadAllText(path);
            var e = new EffectFile { Id = info.Name, Path = path, Stamp = info.LastWriteTimeUtc, Title = System.IO.Path.GetFileNameWithoutExtension(path), By = "", About = "" };
            var t = Regex.Match(html, @"<title>\s*([^<]*?)\s*</title>", RegexOptions.IgnoreCase);
            if (t.Success && t.Groups[1].Value != "") e.Title = Cut(WebUtility.HtmlDecode(t.Groups[1].Value), 60);
            foreach (Match m in Regex.Matches(html, @"<meta\s((?:[^>""']|""[^""]*""|'[^']*')*)>", RegexOptions.IgnoreCase))
            {
                var a = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                foreach (Match p in Regex.Matches(m.Groups[1].Value, @"([\w-]+)\s*=\s*(?:""([^""]*)""|'([^']*)')")) a[p.Groups[1].Value] = WebUtility.HtmlDecode(p.Groups[2].Value + p.Groups[3].Value);
                string Of(string k, string or = "") => a.TryGetValue(k, out var v) ? v : or;
                if (a.ContainsKey("publisher")) e.By = Cut(Of("publisher"), 60);
                if (a.ContainsKey("description")) e.About = Cut(Of("description"), 300);
                var key = Of("property");
                if (!Regex.IsMatch(key, @"^[A-Za-z_$][\w$]{0,63}$") || e.Settings.Count >= 60) continue;
                double Num(string k, double or) => double.TryParse(Of(k), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var v) ? v : or;
                var s = new EffectSetting { Key = key, Label = Cut(Of("label", key), 60), Type = Of("type", "textfield").ToLowerInvariant(), Default = Of("default"), Min = Num("min", 0), Max = Num("max", 100), Values = Of("values").Split(new[] { ',' }, StringSplitOptions.RemoveEmptyEntries).Select(v => v.Trim()).ToArray() };
                if (s.Type == "hue") s.Max = Num("max", 360);
                if (!new[] { "number", "hue", "boolean", "color", "combobox", "textfield" }.Contains(s.Type)) { e.Missing.Add("setting type \"" + Cut(s.Type, 20) + "\""); s.Type = "textfield"; }
                if (e.Settings.All(x => x.Key != key)) e.Settings.Add(s);
            }
            foreach (Match m in Regex.Matches(html, @"\bengine\.(?:audio\.)?[A-Za-z_]\w*")) if (!Known.Contains(m.Value) && !e.Missing.Contains(m.Value)) e.Missing.Add(m.Value);
            if (Regex.IsMatch(html, @"<(script|link|img)\b[^>]*\b(src|href)\s*=\s*[""']?(https?:)?//", RegexOptions.IgnoreCase)) e.Missing.Add("files from the internet");
            e.Events = html.Contains("onCanvasApiEvent"); e.Palette = e.Events && html.Contains("palette"); e.Sound = html.Contains("engine.audio");
            return e;
        }
        private static string Cut(string s, int n) => s.Length > n ? s.Substring(0, n) : s;
    }

    // Runs SignalRGB's HTML Lightscripts. Each effect draws its canvas in its own Edge WebView2 page that
    // nobody sees. The page gets no network, no files, no dialogs and nothing of this program except the
    // messages below: a tick goes in, a small picture comes out. Nothing runs while no light shows it.
    internal sealed class ScriptHost : IDisposable
    {
        public const int W = 64, H = 40;
        private const int MaxPages = 8, IdleMs = 5000, StallMs = 8000, StartMs = 40000;
        private bool _warm; // the browser has drawn something. Its first start can take far longer than an effect may: right after signing in, or on a busy PC.
        private sealed class Saved
        {
            public Dictionary<string, Dictionary<string, object>> Values { get; set; } = new Dictionary<string, Dictionary<string, object>>();
            public List<string> Favorites { get; set; } = new List<string>();
            public Dictionary<string, Dictionary<string, Dictionary<string, object>>> Presets { get; set; } = new Dictionary<string, Dictionary<string, Dictionary<string, object>>>();
        }

        // The latest picture of one effect, read like a screen.
        private sealed class Picture : IScreen
        {
            public volatile byte[] Rgb;
            public void Capture() { }
            public double HorizontalInset(int mode) => 0;
            public void AverageRegion(double x0, double y0, double x1, double y1, byte[] rgb, int off, double dominance = 0, bool adaptive = false)
            {
                var p = Rgb; if (p == null) return;
                int a = Clamp((int)(x0 * W), W - 1), b = Clamp((int)Math.Ceiling(x1 * W) - 1, W - 1), c = Clamp((int)(y0 * H), H - 1), d = Clamp((int)Math.Ceiling(y1 * H) - 1, H - 1);
                int r = 0, g = 0, l = 0, n = 0;
                for (int y = c; y <= Math.Max(c, d); y++) for (int x = a; x <= Math.Max(a, b); x++) { int i = (y * W + x) * 3; r += p[i]; g += p[i + 1]; l += p[i + 2]; n++; }
                rgb[off] = (byte)(r / n); rgb[off + 1] = (byte)(g / n); rgb[off + 2] = (byte)(l / n);
            }
            private static int Clamp(int v, int hi) => v < 0 ? 0 : v > hi ? hi : v;
            public void Dispose() { }
        }

        private sealed class Page
        {
            public EffectFile File; public string Key; public Picture Shot = new Picture(); public CoreWebView2Controller View;
            public long Used, Asked; public bool Ready, Waiting, Closed; public int Frames;
            public readonly List<string> Missing = new List<string>(); public string Error;
        }

        private readonly object _gate = new object();
        private readonly string _own, _store, _profile; private readonly string[] _folders;
        private readonly Func<IScreen> _screen;
        private string _said;
        private readonly Dictionary<string, Page> _pages = new Dictionary<string, Page>();
        private readonly Dictionary<string, long> _failed = new Dictionary<string, long>();
        private readonly Stopwatch _clock = Stopwatch.StartNew();
        private readonly Thread _thread; private readonly ManualResetEventSlim _ready = new ManualResetEventSlim();
        private SynchronizationContext _ui; private CoreWebView2Environment _env; private bool _starting; private volatile bool _stop;
        private readonly Saved _saved; private readonly AudioLevel _audio = new AudioLevel();
        private readonly EventServer _server;
        private IScreen _shot; private long _palette; private bool _grey;

        public ScriptHost(string data, string[] folders, Func<IScreen> screen, int eventPort)
        {
            _own = Path.Combine(data, "effects"); _store = Path.Combine(data, "effects.json"); _profile = Path.Combine(data, "webview");
            _folders = new[] { _own }.Concat(folders).ToArray(); _screen = screen;
            try { if (File.Exists(_store)) _saved = new JavaScriptSerializer().Deserialize<Saved>(Files.Read(_store)); }
            catch (Exception ex) { Log.Write("effects.json unreadable: " + ex.Message); try { File.Copy(_store, _store + ".bad", true); } catch { } }
            _saved = _saved ?? new Saved();
            _thread = new Thread(Loop) { IsBackground = true, Name = "scripts" };
            _thread.SetApartmentState(ApartmentState.STA); _thread.Start(); _ready.Wait();
            if (eventPort > 0) _server = new EventServer(eventPort, Event);
        }

        // ---- library ----------------------------------------------------------------------

        private readonly Dictionary<string, EffectFile> _files = new Dictionary<string, EffectFile>(StringComparer.OrdinalIgnoreCase);
        private long _scanned = -10000;
        private void Scan()
        {
            if (_clock.ElapsedMilliseconds - _scanned < 2000) return;
            int patience = _scanned < 0 && _files.Count == 0 ? 1000 : 0; // at the start lights wait for their effect, and one that is missing then is forgotten
            _scanned = _clock.ElapsedMilliseconds;
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var folder in _folders.Where(Directory.Exists))
                foreach (var path in Directory.GetFiles(folder, "*.htm*").OrderBy(p => p).Take(300))
                {
                    var id = Path.GetFileName(path);
                    if (!seen.Add(id)) continue;
                    try { if (!_files.TryGetValue(id, out var f) || f.Path != path || f.Stamp != File.GetLastWriteTimeUtc(path)) { _files[id] = Files.Try(() => EffectFile.Read(path), patience); Version++; } }
                    catch (Exception ex) { if (!_files.ContainsKey(id)) seen.Remove(id); Log.Write("Effect " + id + ": " + ex.Message); }
                }
            foreach (var gone in _files.Keys.Where(k => !seen.Contains(k)).ToList()) { _files.Remove(gone); Version++; }
        }
        public bool Has(string id) { lock (_gate) { Scan(); return _files.ContainsKey(id); } }
        private EffectFile Known(string id) { Scan(); return _files.TryGetValue(id, out var f) ? f : throw new ArgumentException("Unknown effect."); }
        public string Title(string id) { lock (_gate) return _files.TryGetValue(id, out var f) ? f.Title : id; }

        public object List()
        {
            lock (_gate)
            {
                Scan();
                return _files.Values.OrderBy(f => f.Title, StringComparer.CurrentCultureIgnoreCase).Select(f => new Dictionary<string, object> { ["id"] = f.Id, ["title"] = f.Title, ["by"] = f.By, ["favorite"] = _saved.Favorites.Contains(f.Id), ["missing"] = Gaps(f).Count }).ToList();
            }
        }
        /// Goes up whenever Plan() would say something else.
        public int Version { get; private set; }
        /// Every effect with its settings, for Luma Server. Core reads the files themselves.
        public List<object> Plan(string mark)
        {
            lock (_gate)
            {
                Scan();
                return _files.Values.OrderBy(f => f.Title, StringComparer.CurrentCultureIgnoreCase).Select(f =>
                {
                    var now = Values(f); var gaps = Gaps(f);
                    return (object)new Dictionary<string, object>
                    {
                        ["id"] = mark + f.Id, ["name"] = f.Title, ["path"] = f.Path, ["favorite"] = _saved.Favorites.Contains(f.Id),
                        ["only_pc"] = f.Palette ? "It follows the screen" : f.Sound ? "It follows the sound" : gaps.Count > 0 ? "It wants " + gaps[0] : "",
                        ["settings"] = f.Settings.Select(s => new { key = s.Key, label = s.Label, type = s.Type, min = s.Min, max = s.Max, values = s.Values, value = now[s.Key] }).ToList(),
                        ["own"] = _saved.Values.Keys.Where(k => k.StartsWith(f.Id + "|")).ToDictionary(k => k.Substring(f.Id.Length + 1), k => Values(f, k))
                    };
                }).ToList();
            }
        }
        /// What was set for one light while the server drove it. Null: it shares the settings of the others.
        public void Take(string id, string light, Dictionary<string, object> values)
        {
            lock (_gate)
            {
                var f = Known(id); var own = Own(id, light);
                if (values == null) { if (_saved.Values.Remove(own)) Save(); return; }
                var good = Values(f);
                foreach (var s in f.Settings) if (values.TryGetValue(s.Key, out var v)) good[s.Key] = s.Check(v) ?? good[s.Key];
                _saved.Values[own] = good; Push(own, good); Save();
            }
        }

        // A light may have its own settings for an effect. They are kept, and drawn, under "file|light"; a file name cannot contain "|".
        private static string Own(string id, string light) => id + "|" + light;
        public string For(string id, string light) { lock (_gate) return _saved.Values.ContainsKey(Own(id, light)) ? Own(id, light) : id; }

        public object Describe(string id, string light = "")
        {
            lock (_gate)
            {
                var key = light == "" ? id : For(id, light);
                var f = Known(id); var now = Values(f, key); _pages.TryGetValue(key, out var p);
                return new Dictionary<string, object>
                {
                    ["light"] = light, ["own"] = key != id,
                    ["id"] = f.Id, ["title"] = f.Title, ["by"] = f.By, ["about"] = f.About, ["favorite"] = _saved.Favorites.Contains(id), ["running"] = p?.Shot.Rgb != null, ["frames"] = p?.Frames ?? 0, ["error"] = p?.Error ?? "", ["missing"] = Gaps(f),
                    ["presets"] = _saved.Presets.TryGetValue(id, out var sets) ? sets.Keys.ToList() : new List<string>(),
                    ["settings"] = f.Settings.Select(s => new Dictionary<string, object> { ["key"] = s.Key, ["label"] = s.Label, ["type"] = s.Type, ["min"] = s.Min, ["max"] = s.Max, ["values"] = s.Values, ["value"] = now[s.Key] }).ToList()
                };
            }
        }
        private List<string> Gaps(EffectFile f) => _pages.TryGetValue(f.Id, out var p) ? f.Missing.Union(p.Missing).ToList() : f.Missing;
        private Dictionary<string, object> Values(EffectFile f, string key = null)
        {
            _saved.Values.TryGetValue(key ?? f.Id, out var set);
            return f.Settings.ToDictionary(s => s.Key, s => (set != null && set.TryGetValue(s.Key, out var v) ? s.Check(v) : null) ?? s.Check(s.Default) ?? (s.Type == "number" || s.Type == "hue" ? (object)s.Min : s.Type == "boolean" ? false : s.Type == "color" ? "#FFFFFF" : (object)(s.Values.FirstOrDefault() ?? "")));
        }

        public void Set(string id, Dictionary<string, object> values, string light = "")
        {
            lock (_gate)
            {
                var f = Known(id); var good = new Dictionary<string, object>();
                foreach (var v in values) good[v.Key] = f.Settings.FirstOrDefault(s => s.Key == v.Key)?.Check(v.Value) ?? throw new ArgumentException("Not a value for " + v.Key + ".");
                if (light != "")
                {
                    var own = Own(id, light);
                    if (!_saved.Values.ContainsKey(own)) Push(own, _saved.Values[own] = Values(f)); // starts as a copy of the shared ones
                    id = own;
                }
                if (!_saved.Values.TryGetValue(id, out var set)) _saved.Values[id] = set = new Dictionary<string, object>();
                foreach (var v in good) set[v.Key] = v.Value;
                Push(id, good); Save();
            }
        }
        // For one light: back to the settings it shares with the others.
        public void Defaults(string id, string light = "") { lock (_gate) if (light != "") { Known(id); if (_saved.Values.Remove(Own(id, light))) Save(); } else { var f = Known(id); _saved.Values.Remove(id); Push(id, Values(f)); Save(); } }
        public void Favorite(string id, bool on) { lock (_gate) { Known(id); _saved.Favorites.Remove(id); if (on) _saved.Favorites.Add(id); Save(); } }
        public void Preset(string id, string name, string what)
        {
            lock (_gate)
            {
                var f = Known(id);
                if (!_saved.Presets.TryGetValue(id, out var sets)) sets = new Dictionary<string, Dictionary<string, object>>();
                if (what == "save") { if (sets.Count >= 20) throw new ArgumentException("Too many presets."); sets[name] = Values(f); _saved.Presets[id] = sets; }
                else if (!sets.ContainsKey(name)) throw new ArgumentException("Unknown preset.");
                else if (what == "delete") sets.Remove(name);
                else { _saved.Values[id] = new Dictionary<string, object>(sets[name]); Push(id, Values(f)); }
                Save();
            }
        }
        public string Import(string path)
        {
            if (!Regex.IsMatch(path, @"\.html?$", RegexOptions.IgnoreCase) || !File.Exists(path)) throw new ArgumentException("Choose an .html file.");
            EffectFile.Read(path);
            var to = Path.Combine(_own, Path.GetFileName(path));
            if (File.Exists(to) && !File.ReadAllBytes(to).SequenceEqual(File.ReadAllBytes(path))) throw new ArgumentException("There already is another effect with that file name.");
            Directory.CreateDirectory(_own); File.Copy(path, to, true);
            lock (_gate) { _scanned = -10000; Scan(); }
            return Path.GetFileName(path);
        }
        private void Save()
        {
            Version++;
            try { Directory.CreateDirectory(Path.GetDirectoryName(_store)); Files.Write(_store, new JavaScriptSerializer().Serialize(_saved), 1000); }
            catch (Exception ex) { Log.Write("effects.json: " + ex.Message); }
        }

        // ---- running ----------------------------------------------------------------------

        // Null until the first picture is there. Asking keeps the effect running.
        public IScreen Get(string id)
        {
            lock (_gate)
            {
                long now = _clock.ElapsedMilliseconds;
                // Until a light's own picture is there, it shows the shared one.
                int cut = id.IndexOf('|'); IScreen shared = cut > 0 && _pages.TryGetValue(id.Substring(0, cut), out var s) && s.Shot.Rgb != null ? s.Shot : null;
                if (_pages.TryGetValue(id, out var p)) { p.Used = now; return p.Shot.Rgb == null ? shared : p.Shot; }
                if (_stop || _pages.Count >= MaxPages || _failed.TryGetValue(id, out var until) && now < until) return shared;
                Scan();
                if (!_files.TryGetValue(cut > 0 ? id.Substring(0, cut) : id, out var f)) return null;
                _pages[id] = p = new Page { File = f, Key = id, Used = now, Asked = now };
                _ui.Post(_ => Start(p), null);
                return shared;
            }
        }
        public string Snapshot(string id) { Get(id); lock (_gate) return _pages.TryGetValue(id, out var p) && p.Shot.Rgb != null ? Convert.ToBase64String(p.Shot.Rgb) : ""; }

        // Game events, in SignalRGB's form: onCanvasApiEvent({sender, event}).
        public void Event(string sender, string name)
        {
            if (sender.Length > 64 || name.Length > 256) return;
            lock (_gate) foreach (var p in _pages.Values.Where(p => p.File.Events)) Post(p, new Dictionary<string, object> { ["t"] = "event", ["sender"] = sender, ["event"] = name });
        }
        private void Push(string id, Dictionary<string, object> values) { if (_pages.TryGetValue(id, out var p)) Post(p, new Dictionary<string, object> { ["t"] = "set", ["values"] = values }); }
        private void Post(Page p, object message)
        {
            var json = new JavaScriptSerializer().Serialize(message);
            _ui.Post(_ => { try { if (!p.Closed) p.View?.CoreWebView2.PostWebMessageAsJson(json); } catch (Exception ex) { Log.Write("Effect message: " + ex.Message); } }, null);
        }

        private void Loop()
        {
            SynchronizationContext.SetSynchronizationContext(_ui = new WindowsFormsSynchronizationContext());
            using (var tick = new System.Windows.Forms.Timer { Interval = 30 })
            {
                tick.Tick += (s, e) => { try { Tick(); } catch (Exception ex) { Log.Write("Effects: " + ex.Message); } };
                tick.Start(); _ready.Set();
                Application.Run();
            }
            lock (_gate) foreach (var p in _pages.Values.ToList()) Close(p, null);
        }

        private async void Start(Page p)
        {
            try
            {
                while (_starting) await System.Threading.Tasks.Task.Delay(50);
                if (_env == null)
                {
                    _starting = true;
                    // The pages are 320 x 200 and unseen, so the graphics card and its extra process are not worth it.
                    var o = new CoreWebView2EnvironmentOptions("--disable-gpu --disable-background-timer-throttling --disable-renderer-backgrounding --force-webrtc-ip-handling-policy=disable_non_proxied_udp");
                    try { _env = await CoreWebView2Environment.CreateAsync(null, _profile, o); } finally { _starting = false; }
                }
                var view = await _env.CreateCoreWebView2ControllerAsync(new IntPtr(-3)); // a message-only window
                if (p.Closed || _stop) { view.Close(); return; }
                p.View = view; view.IsVisible = false; view.Bounds = new System.Drawing.Rectangle(0, 0, 320, 200);
                var web = view.CoreWebView2; var set = web.Settings;
                set.AreHostObjectsAllowed = set.AreDevToolsEnabled = set.AreDefaultContextMenusEnabled = set.AreDefaultScriptDialogsEnabled = set.IsStatusBarEnabled = false;
                web.PermissionRequested += (s, e) => e.State = CoreWebView2PermissionState.Deny;
                web.NewWindowRequested += (s, e) => e.Handled = true;
                web.DownloadStarting += (s, e) => e.Cancel = true;
                web.IsMuted = true;
                web.NavigationCompleted += (s, e) => p.Ready = true; // a tick sent earlier would be lost, and the answer waited for
                bool loaded = false;
                web.NavigationStarting += (s, e) => { if (loaded || e.Uri != "https://effect.invalid/") e.Cancel = true; loaded = true; };
                web.FrameNavigationStarting += (s, e) => e.Cancel = true;
                web.ProcessFailed += (s, e) =>
                {
                    Log.Write("Effect " + p.File.Id + ": " + e.ProcessFailedKind + ", " + e.Reason + ", code " + e.ExitCode + " " + e.ProcessDescription);
                    // Helper processes restart by themselves. Without the browser the whole environment is gone.
                    if (e.ProcessFailedKind == CoreWebView2ProcessFailedKind.BrowserProcessExited) { _env = null; _warm = false; }
                    else if (e.ProcessFailedKind != CoreWebView2ProcessFailedKind.RenderProcessExited && e.ProcessFailedKind != CoreWebView2ProcessFailedKind.RenderProcessUnresponsive) return;
                    // Closing a hung effect can take the browser down with it. That is not the fault of the others.
                    bool shared = e.ProcessFailedKind == CoreWebView2ProcessFailedKind.BrowserProcessExited && p.Frames > 0;
                    lock (_gate) { Close(p, "its process ended"); if (shared) _failed.Remove(p.Key); }
                };
                web.WebMessageReceived += (s, e) => { string m = null; try { m = e.TryGetWebMessageAsString(); } catch (ArgumentException) { } if (m != null) Said(p, m); };
                web.AddWebResourceRequestedFilter("*", CoreWebView2WebResourceContext.All);
                web.WebResourceRequested += (s, e) =>
                {
                    bool own = e.Request.Uri == "https://effect.invalid/";
                    var body = own ? new MemoryStream(Encoding.UTF8.GetBytes(File.ReadAllText(p.File.Path))) : null;
                    e.Response = _env.CreateWebResourceResponse(body, own ? 200 : 403, own ? "OK" : "Blocked",
                        "Content-Type: text/html; charset=utf-8\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval'; style-src 'unsafe-inline'; img-src data: blob:; font-src data:");
                };
                string first; lock (_gate) first = new JavaScriptSerializer().Serialize(Values(p.File, p.Key));
                await web.AddScriptToExecuteOnDocumentCreatedAsync(Shim.Replace("/*VALUES*/", first).Replace("/*W*/", W.ToString()).Replace("/*H*/", H.ToString()));
                web.Navigate("https://effect.invalid/");
            }
            catch (Exception ex) { lock (_gate) Close(p, ex.Message); }
        }

        private void Said(Page p, string m)
        {
            lock (_gate)
            {
                if (p.Closed || m.Length < 1) return;
                if (m[0] == 'F' && m.Length < 20000)
                {
                    p.Waiting = false;
                    if (m.Length == 1) return; // nothing drawn yet
                    byte[] rgb; try { rgb = Convert.FromBase64String(m.Substring(1)); } catch (FormatException) { return; }
                    if (rgb.Length == W * H * 3) { p.Shot.Rgb = rgb; p.Frames++; _warm = true; }
                }
                else if (m[0] == 'M' && p.Missing.Count < 20) { var what = Clean(m, 60); if (!p.File.Missing.Contains(what) && !p.Missing.Contains(what)) { p.Missing.Add(what); Version++; Log.Write("Effect " + p.File.Id + " asks for " + what + ", which Luma does not have"); } }
                else if (m[0] == 'E' && p.Error == null) { p.Error = Clean(m, 200); Log.Write("Effect " + p.File.Id + ": " + p.Error); }
            }
        }
        private static string Clean(string m, int n) => new string(m.Substring(1).Where(c => !char.IsControl(c)).Take(n).ToArray());

        private void Tick()
        {
            long now = _clock.ElapsedMilliseconds;
            double level = -100; bool heard = false; string palette = null;
            lock (_gate)
            {
                foreach (var p in _pages.Values.ToList())
                {
                    if (_stop) return;
                    if (now - p.Used > IdleMs) { Close(p, null); continue; }
                    if (now - p.Asked > (_warm ? StallMs : StartMs) && (p.Waiting || p.Shot.Rgb == null)) { Close(p, "the effect stopped answering"); continue; }
                    if (!p.Ready || p.View == null || p.Waiting) continue;
                    if (!heard) { level = _audio.Read(); heard = true; }
                    p.Waiting = true; if (p.Shot.Rgb != null) p.Asked = now;
                    p.View.CoreWebView2.PostWebMessageAsJson("{\"t\":\"tick\",\"level\":" + level.ToString("0.0", System.Globalization.CultureInfo.InvariantCulture) + "}");
                }
                bool wants = _screen != null && _pages.Values.Any(p => p.File.Palette && p.Shot.Rgb != null);
                if (!wants && _shot != null) { _shot.Dispose(); _shot = null; }
                if (wants && now >= _palette) { _palette = now + 250; palette = Colors(now); }
            }
            if (palette != null) Event("LightControl", palette);
        }

        // Three main colours of the screen, left to right, without its edges where HUDs and bars sit.
        private string Colors(long now)
        {
            try
            {
                if (_shot == null) _shot = _screen();
                _shot.Capture();
                var c = new byte[9];
                for (int i = 0; i < 3; i++) _shot.AverageRegion(.1 + i * .8 / 3, .12, .1 + (i + 1) * .8 / 3, .82, c, i * 3, .9);
                if (c.All(v => v == 0)) return null; // protected or not captured
                // A screen without colour would turn every light into the same grey. The effect then stays with its own colours.
                int vivid = Enumerable.Range(0, 3).Max(i => c.Skip(i * 3).Take(3).Max() - c.Skip(i * 3).Take(3).Min());
                if (_grey = vivid < (_grey ? 48 : 32)) return null;
                return "palette:" + string.Join(":", Enumerable.Range(0, 3).Select(i => string.Concat(c.Skip(i * 3).Take(3).Select(v => v.ToString("X2")))));
            }
            catch (Exception ex) { if (_said != ex.Message) Log.Write("Screen colours: " + (_said = ex.Message)); _shot?.Dispose(); _shot = null; _palette = now + 5000; return null; }
        }

        // Called with the lock held.
        private void Close(Page p, string error)
        {
            if (p.Closed) return;
            p.Closed = true; _pages.Remove(p.Key);
            if (error != null) { Log.Write("Effect " + p.File.Id + " closed: " + error); _failed[p.Key] = _clock.ElapsedMilliseconds + 15000; }
            var v = p.View; p.View = null;
            if (v != null) _ui.Post(_ => { try { v.Close(); } catch (Exception) { } }, null);
        }

        public void Dispose()
        {
            _stop = true; _server?.Dispose();
            _ui.Post(_ => { lock (_gate) foreach (var p in _pages.Values.ToList()) Close(p, null); _shot?.Dispose(); _shot = null; _ui.Post(__ => Application.ExitThread(), null); }, null);
            _thread.Join(3000);
        }

        // Runs before the effect. The page is never visible, so Edge would hold back its animation frames
        // and timers: both are kept here and served on each tick, which also sets the pace.
        private const string Shim = @"(function(){
'use strict';
var out=window.chrome.webview,post=out.postMessage.bind(out),values=/*VALUES*/,W=/*W*/,H=/*H*/;
var frames=new Map(),timers=new Map(),next=1,clock=performance.now.bind(performance);
window.requestAnimationFrame=function(f){frames.set(++next,f);return next;};
window.cancelAnimationFrame=function(i){frames.delete(i);};
function timer(f,ms,again,args){timers.set(++next,{f:f,at:clock()+(+ms||0),every:again?Math.max(+ms||0,1):0,a:args});return next;}
window.setTimeout=function(f,ms){return timer(f,ms,false,[].slice.call(arguments,2));};
window.setInterval=function(f,ms){return timer(f,ms,true,[].slice.call(arguments,2));};
window.clearTimeout=window.clearInterval=function(i){timers.delete(i);};
['RTCPeerConnection','webkitRTCPeerConnection','Worker','SharedWorker'].forEach(function(n){try{window[n]=undefined;}catch(e){}});
var told={};function miss(n){if(!told[n]){told[n]=1;post('M'+n);}}
function report(name,o){return new Proxy(o,{get:function(t,k){if(k in t)return t[k];if(typeof k==='string')miss(name+'.'+k);return undefined;}});}
var sound={level:-100};
var audio={get level(){return sound.level;},get density(){miss('engine.audio.density');return 0;},get width(){miss('engine.audio.width');return 0;},get freq(){miss('engine.audio.freq');return new Int8Array(200);}};
window.engine=report('engine',{audio:report('engine.audio',audio)});
function assign(v,tell){for(var k in v){try{window[k]=v[k];if(tell&&typeof window['on'+k+'Changed']==='function')window['on'+k+'Changed']();}catch(e){fail(e);}}}
var failed=0;function fail(e){if(failed++<3)post('E'+(e&&e.message||e));}
window.addEventListener('error',function(e){fail(e.message||'could not load a file');},true);
assign(values,false);
var small=null,ctx=null;
function shoot(){
 var c=document.getElementById('exCanvas')||document.querySelector('canvas');
 if(!c||!c.width||!c.height){post('F');return;}
 if(!small){small=document.createElement('canvas');small.width=W;small.height=H;ctx=small.getContext('2d',{willReadFrequently:true});ctx.imageSmoothingQuality='medium';}
 ctx.fillStyle='#000';ctx.fillRect(0,0,W,H);ctx.drawImage(c,0,0,W,H);
 var d=ctx.getImageData(0,0,W,H).data,s='';
 for(var i=0;i<d.length;i+=4)s+=String.fromCharCode(d[i],d[i+1],d[i+2]);
 post('F'+btoa(s));
}
out.addEventListener('message',function(e){
 var m=e.data;
 if(m.t==='set'){assign(m.values,true);return;}
 if(m.t==='event'){try{if(typeof window.onCanvasApiEvent==='function')window.onCanvasApiEvent({sender:m.sender,event:m.event});}catch(x){fail(x);}return;}
 if(m.t!=='tick')return;
 sound.level=m.level;var now=clock();
 Array.from(timers).forEach(function(p){var t=p[1];if(!timers.has(p[0])||t.at>now)return;if(t.every)t.at=now+t.every;else timers.delete(p[0]);try{typeof t.f==='function'?t.f.apply(window,t.a):(0,eval)(t.f);}catch(x){fail(x);}});
 var run=Array.from(frames.values());frames.clear();
 run.forEach(function(f){try{f(now);}catch(x){fail(x);}});
 try{shoot();}catch(x){fail(x);post('F');}
});
})();";
    }

    // Loudness of what the PC plays, as SignalRGB gives it: -100 (silence) to 0 decibels.
    internal sealed class AudioLevel
    {
        private IAudioMeterInformation _meter; private long _again; private readonly Stopwatch _clock = Stopwatch.StartNew();
        public double Read()
        {
            try
            {
                if (_meter == null || _clock.ElapsedMilliseconds > _again) // the default output may have changed
                {
                    _again = _clock.ElapsedMilliseconds + 5000;
                    var all = (IMMDeviceEnumerator)new MMDeviceEnumerator();
                    if (all.GetDefaultAudioEndpoint(0, 1, out var dev) != 0) { _meter = null; return -100; }
                    var id = typeof(IAudioMeterInformation).GUID;
                    dev.Activate(ref id, 23, IntPtr.Zero, out var o); _meter = (IAudioMeterInformation)o;
                }
                return _meter.GetPeakValue(out float peak) != 0 || peak < 1e-5 ? -100 : Math.Max(-100, Math.Min(0, 20 * Math.Log10(peak)));
            }
            catch (Exception) { _meter = null; return -100; }
        }
        [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] private class MMDeviceEnumerator { }
        [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDeviceEnumerator { [PreserveSig] int EnumAudioEndpoints(int f, int s, out IntPtr c); [PreserveSig] int GetDefaultAudioEndpoint(int f, int r, out IMMDevice d); }
        [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDevice { [PreserveSig] int Activate(ref Guid id, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
        [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IAudioMeterInformation { [PreserveSig] int GetPeakValue(out float p); }
    }

    // The address game add-ons already send SignalRGB events to: POST /canvas/event?sender=..&event=..
    // This PC only. SignalRGB holds the port while it runs, so taking it is tried again now and then.
    internal sealed class EventServer : IDisposable
    {
        public const int Port = 16034;
        private volatile bool _stop; private TcpListener _listen;
        public EventServer(int port, Action<string, string> say)
        {
            new Thread(() =>
            {
                while (!_stop)
                {
                    try
                    {
                        if (port == Port && UsbLights.SignalRgbRuns()) throw new SocketException();
                        var l = _listen = new TcpListener(IPAddress.Loopback, port); l.ExclusiveAddressUse = true; l.Start(8);
                        while (!_stop)
                        {
                            if (l.Server.Poll(1000000, SelectMode.SelectRead)) { using (var c = l.AcceptTcpClient()) try { Answer(c, say); } catch (IOException) { } }
                            else if (port == Port && UsbLights.SignalRgbRuns()) break; // it needs the address itself
                        }
                    }
                    catch (SocketException) { }
                    catch (ObjectDisposedException) { }
                    catch (Exception ex) { Log.Write("Game events: " + ex.Message); }
                    try { _listen?.Stop(); } catch { }
                    for (int i = 0; i < 100 && !_stop; i++) Thread.Sleep(100);
                }
            }) { IsBackground = true, Name = "game-events" }.Start();
        }
        private static void Answer(TcpClient c, Action<string, string> say)
        {
            c.ReceiveTimeout = c.SendTimeout = 1000;
            var s = c.GetStream(); var buf = new byte[4096]; int n = 0;
            while (n < buf.Length) { int got = s.Read(buf, n, buf.Length - n); if (got == 0) break; n += got; if (Encoding.ASCII.GetString(buf, 0, n).Contains("\r\n\r\n")) break; }
            var head = Encoding.ASCII.GetString(buf, 0, n);
            var m = Regex.Match(head, @"^POST /canvas/event\?(\S*) HTTP/1");
            // A web page in a browser always names its origin. Only programs on this PC may send events.
            bool ok = m.Success && !Regex.IsMatch(head, @"\r\nOrigin:", RegexOptions.IgnoreCase);
            if (ok)
            {
                var q = m.Groups[1].Value.Split('&').Select(p => p.Split(new[] { '=' }, 2)).Where(p => p.Length == 2).GroupBy(p => p[0]).ToDictionary(g => g.Key, g => Uri.UnescapeDataString(g.First()[1].Replace('+', ' ')));
                if (q.TryGetValue("event", out var e)) say(q.TryGetValue("sender", out var who) ? who : "", e);
            }
            var r = Encoding.ASCII.GetBytes("HTTP/1.1 " + (ok ? "200 OK" : "403 Forbidden") + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            s.Write(r, 0, r.Length);
        }
        public void Dispose() { _stop = true; try { _listen?.Stop(); } catch { } }
    }
}

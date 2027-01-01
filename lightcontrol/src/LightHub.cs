using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace GoveeDreamView
{
    // What a light should look like. Used both as live state and inside saved room scenes.
    internal sealed class LightLook
    {
        public bool On { get; set; }
        public int Brightness { get; set; } = 100;
        public string Color { get; set; } = "#FFFFFF";
        public int Kelvin { get; set; }          // 0 = coloured, otherwise white at this temperature
        public bool Ambient { get; set; }        // follows the screen (DreamView stream)
        public string Effect { get; set; } = ""; // one of RoomStream.Effects, made from Palette at Speed
        public List<string> Palette { get; set; } // replaced as a whole, never changed in place
        public int Speed { get; set; } = 40;      // 1-100
        public LightLook Copy() => (LightLook)MemberwiseClone();
    }

    internal sealed class LightDevice
    {
        public string Id { get; set; }
        public string Ip { get; set; }
        public string Sku { get; set; } = "";
        public string Name { get; set; }
        public string Icon { get; set; }
        public string Area { get; set; } = "all"; // which part of the screen DreamView shows here
        public bool Split { get; set; }           // takes DreamView packets: one colour per segment
        public bool Try { get; set; }             // new here: whether it takes them is found out with its first effect
        public int Segments { get; set; }         // how many; 0 = as usual for its model
        [ScriptIgnore] public int Count => Segments > 0 ? Segments : GoveeModels.Segments(Sku);
        public bool Flip { get; set; }            // mounted the other way round
        public LightLook Look { get; set; } = new LightLook();
        public bool Own { get; set; }             // USB only: Luma lights it. Off until the person sets something.
        public List<double> Place { get; set; }   // x, y, width, height on the room picture; null = by Area
        public List<double> Gain { get; set; }    // red, green, blue, 0-1, to match the other lights
        public int Vivid { get; set; } = 100;    // colour strength in percent, for lights that look pale or too strong
        [ScriptIgnore] public bool Usb => Id.StartsWith("usb:");
        [ScriptIgnore] public DateTime Seen;     // last answer from the device
        [ScriptIgnore] public DateTime Streams;  // when it last said that it takes the stream
        [ScriptIgnore] public DateTime Touched;  // last command: a status sent before it must not undo it
    }

    internal sealed class RoomScene
    {
        public string Id { get; set; }
        public string Name { get; set; }
        public Dictionary<string, LightLook> Lights { get; set; } = new Dictionary<string, LightLook>();
    }

    // Every Govee light on the LAN, plus room scenes. Uses Govee's documented LAN API:
    // scan, devStatus, turn, brightness and colorwc. Anything that moves goes through RoomStream.
    // No account and no cloud.
    internal sealed class LightHub : IDisposable
    {
        private sealed class Store
        {
            public List<LightDevice> Devices { get; set; } = new List<LightDevice>();
            public List<LightDevice> Removed { get; set; } = new List<LightDevice>();
            public List<RoomScene> Scenes { get; set; } = new List<RoomScene>();
            public string Scene { get; set; } = "";
            public bool Gaming { get; set; } = true;                   // show GameEffect while a game runs
            public string GameEffect { get; set; } = "Adaptive-Gaming.html";
            public Dictionary<string, LightLook> Before { get; set; }  // what to go back to; null = no game
        }

        internal static readonly object ReplyPortGate = new object(); // one reader of UDP 4002 at a time in this process
        public static readonly string[] Icons = { "bulb", "desk", "bars", "strip", "monitor", "ceiling" };

        private readonly object _gate = new object();
        private readonly string _file;
        private readonly int _controlPort, _replyPort;
        private readonly bool _scan;
        private readonly Socket _send = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
        private readonly Store _store;
        private readonly RoomStream _stream;
        private readonly UsbLights _usb;
        private readonly ScriptHost _scripts;
        private readonly Timer _later, _look;
        private readonly Dictionary<string, LightLook> _again = new Dictionary<string, LightLook>(); // what moved when the program closed
        private string _open = ""; // scene whose lights are part of the answers, while it is being edited
        private bool _dirty;
        public Func<Dictionary<string, object>, Dictionary<string, object>> Pages; // the pages about displays and paired devices, which Luma Agent adds
        public LightSettings Settings; // the pages behind "Settings" in Luma's lighting panel
        public Action Owned; // a light on USB was taken over or given back
        public bool Owns(string id) { lock (_gate) return _store.Devices.Any(d => d.Id == id && d.Own); }
        private int _refreshing;
        private DateTime _lastRefresh = DateTime.MinValue, _lastScan = DateTime.MinValue;

        public LightHub(string file, int controlPort = 4003, int replyPort = 4002, string[] fixedIps = null, RoomStream stream = null, UsbLights usb = null, ScriptHost scripts = null)
        {
            _usb = usb; _scripts = scripts;
            _later = new Timer(_ => { lock (_gate) Save(); });
            _file = file; _controlPort = controlPort; _replyPort = replyPort; _scan = fixedIps == null; _stream = stream;
            _look = new Timer(_ =>
            {
                var before = _ticked; _ticked = DateTime.UtcNow;
                if (!Monitor.TryEnter(_gate, 200)) return;
                try
                {
                    Share(before);
                    if (_store.Devices.Any(d => !d.Usb && Moving(d))) Refresh(false);
                    if (DateTime.UtcNow < _soon) _look.Change(400, 5000); // just started: does it take the stream?
                }
                finally { Monitor.Exit(_gate); }
            }, null, Timeout.Infinite, Timeout.Infinite);
            _store = Load(file);
            _store.Removed ??= new List<LightDevice>();
            _store.Removed.RemoveAll(d => d.Sku == "H6047"); // the bars Luma no longer has anything for
            foreach (var d in _store.Devices.Where(d => !d.Usb))
            {
                var look = _store.Before != null && _store.Before.TryGetValue(d.Id, out var before) ? before : d.Look; // closed during a game
                if (look.On && (look.Ambient || !string.IsNullOrEmpty(look.Effect))) _again[d.Id] = look.Copy();
            }
            // Nothing streams yet, so do not claim that a light still moves.
            foreach (var d in _store.Devices.Where(d => !d.Usb)) { d.Look.Ambient = false; d.Look.Effect = ""; }
            foreach (var ip in fixedIps ?? new string[0])
                if (_store.Removed.All(d => d.Id != "ip:" + ip) && _store.Devices.All(d => d.Ip != ip)) _store.Devices.Add(New("ip:" + ip, ip, ""));
            _store.Devices.RemoveAll(d => d.Usb && usb?.Find(d.Id) == null);
            foreach (var u in usb?.All ?? new UsbLight[0])
            {
                if (_store.Removed.Any(x => x.Id == u.Id)) continue;
                var d = _store.Devices.FirstOrDefault(x => x.Id == u.Id);
                if (d == null) _store.Devices.Add(d = new LightDevice { Id = u.Id, Ip = "", Sku = u.Name, Name = u.Name, Icon = u.Icon });
                d.Look.Effect = d.Look.Effect ?? "";
                if (_store.Before != null && _store.Before.TryGetValue(d.Id, out var was)) d.Look = was; // closed during a game
                if (d.Own) _stream?.Set(d, d.Look); // these keep nothing themselves, so they go on where they were
            }
            _store.Before = null;
            _go = new Timer(_ => { lock (_gate) if (_mine) GoOn(); });
            _look.Change(5000, 5000);
            if (_again.Count > 0) Refresh(false); // a light may still be in the stream from before
        }
        private DateTime _soon;

        private static Store Load(string file)
        {
            try { if (File.Exists(file)) return new JavaScriptSerializer().Deserialize<Store>(Files.Read(file)) ?? new Store(); }
            catch (Exception ex)
            {
                // Keep the unreadable file: it may hold scenes the person made.
                Log.Write("lights.json unreadable, starting empty: " + ex.Message);
                try { File.Copy(file, file + ".bad", true); } catch { }
            }
            return new Store();
        }

        private void Save()
        {
            // What still waits to go on is what the light should show, and not what it shows meanwhile.
            var shown = _store.Devices.ToDictionary(d => d, d => d.Look);
            foreach (var d in _store.Devices) d.Look = Wanted(d);
            try { Files.Write(_file, new JavaScriptSerializer().Serialize(_store), 300); _unsaved = false; }
            catch (Exception ex)
            {
                if (!_unsaved) Log.Write("lights.json, will be tried again: " + ex.Message);
                _unsaved = true;
                try { _later.Change(2000, Timeout.Infinite); } catch (ObjectDisposedException) { }
            }
            finally { foreach (var d in shown) d.Key.Look = d.Value; }
        }
        private bool _unsaved;

        private static LightDevice New(string id, string ip, string sku) => new LightDevice
        {
            Id = id, Ip = ip, Sku = sku, Name = "Govee " + (sku.Length > 0 ? sku : ip),
            Icon = sku.StartsWith("H61") ? "strip" : "bulb", Split = true, Try = true
        };

        // ---- requests from the pipe -------------------------------------------------------

        /// `hand`: somebody does this right now. What Luma does by itself, for a game or at a time of day, is not.
        public Dictionary<string, object> Handle(Dictionary<string, object> q, bool hand = false)
        {
            var op = Str(q, "op");
            if (op.StartsWith("setup") && q.TryGetValue("id", out var about) && about is string page && (page.StartsWith("devices") || page.StartsWith("displays") || page.StartsWith("server") || page.StartsWith("rules")))
                return (Pages ?? throw new InvalidOperationException("These settings are not available."))(q);
            if (op.StartsWith("setup")) return (Settings ?? throw new InvalidOperationException("Settings are not available.")).Handle(q); // not under the lock: it may wait for a file
            if (op.StartsWith("effect") && op != "effect.all" || op == "event") return Effects(op, q);
            lock (_gate)
            try
            {
                _hand = hand;
                switch (op)
                {
                    case "list": break;
                    case "scan": _lastScan = _lastRefresh = DateTime.MinValue; break;
                    case "set": Set(Find(Str(q, "id")), q); break;
                    case "all":
                        foreach (var d in _store.Devices.Where(d => Online(d) && (!d.Usb || d.Own))) Apply(d, With(d.Look, l => l.On = Bool(q, "on")));
                        _dirty = true;
                        break;
                    case "match": // one colour on every moving light, to compare them by eye. It ends by itself.
                        _stream?.Compare(Str(q, "color") == "" ? null : Hex(Str(q, "color")));
                        break;
                    case "lamps.plan": return Plan();
                    case "lamps.take": Take(q); break;
                    case "again": _hand = false; Again(new[] { Str(q, "id") }); break;
                    case "remove":
                    {
                        var light = Find(Str(q, "id"));
                        _store.Devices.Remove(light);
                        _store.Removed.Add(light);
                        _stream?.Remove(light.Id);
                        _again.Remove(light.Id);
                        _store.Before?.Remove(light.Id);
                        foreach (var scene in _store.Scenes) scene.Lights.Remove(light.Id);
                        light.Own = false;
                        light.Look = new LightLook();
                        Save();
                        Owned?.Invoke();
                        break;
                    }
                    case "restore":
                    {
                        var light = _store.Removed.FirstOrDefault(x => x.Id == Str(q, "id"))
                            ?? throw new ArgumentException("Unknown removed light.");
                        _store.Removed.Remove(light);
                        _store.Devices.Add(light);
                        _lastScan = _lastRefresh = DateTime.MinValue;
                        Save();
                        break;
                    }
                    case "release": // the device goes back to its own lighting
                        var gone = Find(Str(q, "id"));
                        if (!gone.Usb) throw new ArgumentException("Only for lights on USB.");
                        gone.Own = false; gone.Look = new LightLook(); _stream?.Remove(gone.Id); Save(); Owned?.Invoke();
                        break;
                    case "game":
                        if (q.ContainsKey("id")) { if (_scripts == null || !_scripts.Has(Str(q, "id"))) throw new ArgumentException("Unknown effect."); if (_store.Before == null) _store.GameEffect = Str(q, "id"); else throw new ArgumentException("Not while a game runs."); }
                        if (q.ContainsKey("on")) _store.Gaming = Bool(q, "on");
                        Save();
                        break;
                    case "effect.all": // every light that is on, and those on USB that nobody has set yet
                        var fx = RoomStream.ScriptMark + Str(q, "id");
                        if (_scripts == null || !_scripts.Has(Str(q, "id"))) throw new ArgumentException("Unknown effect.");
                        foreach (var d in _store.Devices.Where(d => Online(d) && (d.Look.On || d.Usb && !d.Own))) Apply(d, With(d.Look, l => { l.On = true; l.Ambient = false; l.Effect = fx; }));
                        _dirty = true;
                        break;
                    case "scene.apply":
                        var s = Scene(Str(q, "id"));
                        // A light the scene does not know keeps what it is doing.
                        foreach (var d in _store.Devices)
                            if (s.Lights.TryGetValue(d.Id, out var look)) Apply(d, look.Copy());
                        _store.Scene = s.Id; _dirty = false; Save();
                        break;
                    case "scene.save":
                        var made = new RoomScene { Id = Guid.NewGuid().ToString("N").Substring(0, 8), Name = Name(q, "Scene " + (_store.Scenes.Count + 1)) };
                        if (_store.Scenes.Count >= 24) throw new ArgumentException("Too many scenes.");
                        Snapshot(made); _store.Scenes.Add(made); _store.Scene = made.Id; _dirty = false; Save();
                        break;
                    case "scene.update": var u = Scene(Str(q, "id")); Snapshot(u); _store.Scene = u.Id; _dirty = false; Save(); break;
                    case "scene.open": _open = Str(q, "id"); break;
                    case "scene.light": SceneLight(Scene(Str(q, "id")), Find(Str(q, "light")), q); break;
                    case "scene.rename": Scene(Str(q, "id")).Name = Name(q, null); Save(); break;
                    case "scene.delete":
                        _store.Scenes.Remove(Scene(Str(q, "id")));
                        if (_store.Scene == Str(q, "id")) _store.Scene = "";
                        Save();
                        break;
                    default: throw new ArgumentException("Unknown op.");
                }
                if (DateTime.UtcNow - _lastRefresh > TimeSpan.FromSeconds(2)) Refresh();
                return Describe();
            }
            finally { _hand = false; }
        }

        // ---- set by hand ------------------------------------------------------------------
        // An automation of Home Assistant may be at work on a lamp. Luma Server ends its run when it hears that somebody has set
        // the lamp here. One last step of it can come in between, so the lamp then gets once more what was chosen.

        private sealed class Hand { public long At; public LightLook Look; }
        private readonly Dictionary<string, Hand> _hands = new Dictionary<string, Hand>();
        private bool _hand;
        private void Chosen(LightDevice d, LightLook want)
        {
            if (_hand) _hands[d.Id] = new Hand { At = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(), Look = want.Copy() };
            else if (_hands.TryGetValue(d.Id, out var h)) h.Look = null; // Luma has gone on to something else
        }
        /// When which lamp was last set by hand, in ms since 1970.
        public Dictionary<string, long> Hands { get { lock (_gate) return _hands.ToDictionary(h => h.Key, h => h.Value.At); } }
        public void Again(IEnumerable<string> ids)
        {
            lock (_gate)
                foreach (var id in ids)
                {
                    var d = _store.Devices.FirstOrDefault(x => x.Id == id);
                    if (d == null || !_hands.TryGetValue(id, out var h) || h.Look == null) continue;
                    var look = h.Look.Copy();
                    d.Look = With(d.Look, l => l.On = false); // so that everything is sent, also what seems to be there
                    _stream?.Rearm(id);
                    Apply(d, look);
                    h.Look = look.Copy();
                }
        }

        // ---- shared with Luma Server ------------------------------------------------------
        // The server goes on with the effects of the lamps on the network while this PC is away. A lamp cannot tell two senders
        // apart. So nothing is sent to them from here until Luma Core has asked the server to stop, see core/src/lamps.rs.
        // What is set here meanwhile waits in _again.

        private const int PatienceSeconds = 20; // without Core nobody asks the server, and the lamps should work all the same
        private bool _mine = true, _shared, _leased, _started, _orphan;
        private DateTime _closed, _heard, _ticked = DateTime.UtcNow;
        private readonly HashSet<string> _asked = new HashSet<string>(); // set here while closed: that wins over what was set at the server
        private readonly Timer _go;
        public bool Shared { set { lock (_gate) { _shared = value; if (value) Close(); } } }

        private void Close(bool orphan = false)
        {
            _closed = DateTime.UtcNow; _orphan = orphan;
            if (!_mine) return;
            _mine = _leased = false; _asked.Clear();
            foreach (var d in _store.Devices.Where(d => !d.Usb && Moving(d)))
            {
                _again[d.Id] = d.Look.Copy();
                _stream.Remove(d.Id, false); _watch.Remove(d.Id); d.Streams = DateTime.MinValue;
            }
        }
        /// The PC goes to sleep, or has just woken up.
        public void Away() { lock (_gate) if (_shared) Close(); }

        private void Open(bool leased)
        {
            _leased = leased; _heard = DateTime.UtcNow;
            if (_mine) return;
            _mine = true; _orphan = false;
            if (!_started) return;
            Refresh(false); // a lamp that still takes the stream goes on without a blink
            _go.Change(900, Timeout.Infinite);
        }

        private void Share(DateTime before)
        {
            if (!_shared) return;
            var now = DateTime.UtcNow;
            // This PC has slept without saying so, long enough for the server to begin.
            if (now - before > TimeSpan.FromSeconds(18)) Close();
            else if (_mine && _leased && now - _heard > TimeSpan.FromSeconds(15)) { Log.Write("Luma Core is silent, the lamps are left to the server"); Close(true); }
            else if (!_mine && !_orphan && now - _closed > TimeSpan.FromSeconds(PatienceSeconds)) { Log.Write("Nobody has asked the server, the lamps go on"); Open(false); }
        }

        /// From Core, every few seconds. Tells it whether the lamps wait for it, and what to compare to see that the plan is another.
        public object Heard()
        {
            lock (_gate)
            {
                _heard = DateTime.UtcNow;
                var lamps = Lamps();
                return new { open = _mine, count = lamps.Count, plan = new JavaScriptSerializer().Serialize(lamps).GetHashCode() + "." + (_scripts?.Version ?? 0) };
            }
        }

        // What the server needs to go on with the lamps. During a game that is what they showed before.
        private List<object> Lamps() => _store.Devices.Where(d => !d.Usb).Select(d =>
        {
            var l = _store.Before != null && _store.Before.TryGetValue(d.Id, out var before) ? before : Wanted(d);
            return (object)new Dictionary<string, object>
            {
                ["id"] = d.Id, ["name"] = d.Name, ["ip"] = d.Ip, ["segments"] = d.Count, ["split"] = d.Split, ["flip"] = d.Flip, ["area"] = d.Area, ["depth"] = _stream?.Depth ?? .2,
                ["place"] = d.Place, ["gain"] = d.Gain, ["vivid"] = d.Vivid,
                ["look"] = new { on = l.On, brightness = l.Brightness, color = l.Color, kelvin = l.Kelvin, effect = l.Effect ?? "", palette = l.Palette ?? new List<string>(), speed = l.Speed }
            };
        }).ToList();
        private Dictionary<string, object> Plan() => new Dictionary<string, object> { ["lamps"] = Lamps(), ["effects"] = _scripts?.Plan(RoomStream.ScriptMark) ?? new List<object>() };

        // The lamps are ours again. `changed` are those that were set at the server since.
        private void Take(Dictionary<string, object> q)
        {
            if (!_mine && q.TryGetValue("changed", out var list) && list is System.Collections.IEnumerable all)
                foreach (var c in all.OfType<Dictionary<string, object>>())
                {
                    var d = _store.Devices.FirstOrDefault(x => x.Id == Str(c, "id") && !x.Usb);
                    if (d == null || _asked.Contains(d.Id) || !(c["look"] is Dictionary<string, object> set)) continue;
                    var look = Wanted(d).Copy(); look.Ambient = false;
                    try { Edit(look, set.Where(s => s.Key != "on" && s.Key != "kelvin").ToDictionary(s => s.Key, s => s.Value)); }
                    catch (ArgumentException ex) { Log.Write("From the server: " + ex.Message); continue; }
                    look.On = Bool(set, "on");
                    Log.Write(d.Sku + ": was set at the server, " + (look.On && look.Effect != "" ? look.Effect : "no effect"));
                    if (look.Effect.StartsWith(RoomStream.ScriptMark)) _scripts.Take(look.Effect.Substring(RoomStream.ScriptMark.Length), d.Id, c.TryGetValue("own", out var own) ? own as Dictionary<string, object> : null);
                    if (_store.Before != null && _store.Before.ContainsKey(d.Id)) _store.Before[d.Id] = look;
                    else if (look.On && look.Effect != "") _again[d.Id] = look;
                    else { _again.Remove(d.Id); d.Look.Effect = ""; d.Look.Ambient = false; } // its colour it tells itself
                    _dirty = true;
                    _later.Change(2000, Timeout.Infinite);
                }
            Open(Bool(q, "leased"));
        }

        private LightLook Wanted(LightDevice d) => _again.TryGetValue(d.Id, out var look) ? look : d.Look;

        // Once at the start: lights that showed an effect or the screen go on with it.
        public void Resume() { lock (_gate) { _started = true; if (_mine) GoOn(); } }
        private void GoOn()
        {
            foreach (var d in _store.Devices)
            {
                if (!_again.TryGetValue(d.Id, out var look)) continue;
                bool effect = !string.IsNullOrEmpty(look.Effect);
                if (effect && look.Effect.StartsWith(RoomStream.ScriptMark) && (_scripts == null || !_scripts.Has(look.Effect.Substring(RoomStream.ScriptMark.Length)))) continue;
                if (effect || look.Ambient) Log.Write(d.Sku + ": goes on with " + (effect ? look.Effect : "the screen"));
                else d.Look = With(d.Look, l => l.On = false); // so that everything is sent, whatever the server did
                Apply(d, look);
            }
            _again.Clear();
        }

        // Called when a game starts (its name) and when it has closed (null).
        public void Game(string name)
        {
            lock (_gate)
            {
                if (name != null)
                {
                    if (!_store.Gaming || _store.Before != null || _scripts == null || !_scripts.Has(_store.GameEffect)) return;
                    Log.Write("Game: " + name + ", lights show " + _store.GameEffect);
                    var on = _store.Devices.Where(d => Online(d) && (!d.Usb || d.Own) && Live(d).On).ToList();
                    _store.Before = on.ToDictionary(d => d.Id, d => Live(d));
                    foreach (var d in on) Apply(d, With(d.Look, l => { l.Ambient = false; l.Effect = RoomStream.ScriptMark + _store.GameEffect; }));
                }
                else if (_store.Before != null)
                {
                    Log.Write("Game closed, lights go back");
                    // A light the person changed during the game keeps that.
                    foreach (var d in _store.Devices)
                        if (_store.Before.TryGetValue(d.Id, out var was) && Wanted(d).On && Wanted(d).Effect == RoomStream.ScriptMark + _store.GameEffect) Apply(d, was);
                    _store.Before = null;
                }
                else return;
                Save();
            }
        }

        private Dictionary<string, object> Effects(string op, Dictionary<string, object> q)
        {
            if (_scripts == null) throw new InvalidOperationException("Effects are not available.");
            string id = Str(q, "id"), light = Str(q, "light");
            if (light != "") lock (_gate) Find(light);
            switch (op)
            {
                case "effects": return new Dictionary<string, object> { ["effects"] = _scripts.List() };
                case "event": _scripts.Event(Str(q, "sender"), Str(q, "event")); return new Dictionary<string, object>();
                case "effect.import": id = _scripts.Import(Str(q, "path")); break;
                case "effect.info": break;
                case "effect.set": _scripts.Set(id, q.TryGetValue("values", out var v) && v is Dictionary<string, object> set ? set : throw new ArgumentException("values are needed."), light); break;
                case "effect.defaults": _scripts.Defaults(id, light); break;
                case "effect.favorite": _scripts.Favorite(id, Bool(q, "on")); break;
                case "effect.preset": _scripts.Preset(id, Name(q, null), Str(q, "do")); break;
                case "effect.frame": if (!_scripts.Has(id)) throw new ArgumentException("Unknown effect."); return new Dictionary<string, object> { ["w"] = ScriptHost.W, ["h"] = ScriptHost.H, ["rgb"] = _scripts.Snapshot(id) };
                default: throw new ArgumentException("Unknown op.");
            }
            return (Dictionary<string, object>)_scripts.Describe(id, light);
        }

        private void Set(LightDevice d, Dictionary<string, object> q)
        {
            bool meta = false;
            if (q.ContainsKey("name")) { d.Name = Name(q, null); meta = true; }
            if (q.ContainsKey("icon")) { var i = Str(q, "icon"); if (!Icons.Contains(i)) throw new ArgumentException("Unknown icon."); d.Icon = i; meta = true; }
            if (q.ContainsKey("area")) { var a = Str(q, "area"); if (!RoomStream.Areas.Contains(a)) throw new ArgumentException("Unknown area."); d.Area = a; meta = true; }
            if (q.ContainsKey("split")) { d.Split = Bool(q, "split"); d.Try = false; meta = true; }
            if (q.ContainsKey("segments")) { d.Segments = Range(q, "segments", 0, RoomStream.MaxSegments); meta = true; }
            if (q.ContainsKey("flip")) { d.Flip = Bool(q, "flip"); meta = true; }
            if (q.ContainsKey("place")) { d.Place = Numbers(q, "place", 4); if (d.Place != null && (d.Place[2] < .01 || d.Place[3] < .01 || d.Place[0] + d.Place[2] > 1.001 || d.Place[1] + d.Place[3] > 1.001)) { d.Place = null; throw new ArgumentException("place must lie inside the picture."); } meta = true; }
            if (q.ContainsKey("gain")) { d.Gain = Numbers(q, "gain", 3); meta = true; }
            if (q.ContainsKey("vivid")) { d.Vivid = Range(q, "vivid", 0, 200); meta = true; }
            if (q.ContainsKey("gain") || q.ContainsKey("vivid")) _stream?.Compare(_stream.Comparing);
            if (meta && _stream != null && _stream.Has(d.Id)) _stream.Set(d, d.Look);
            var look = Wanted(d).Copy();
            if (Edit(look, q)) { Apply(d, look); _dirty = true; }
            if (meta) Save();
        }

        // Changes one light inside a saved scene. The room only follows while that scene is on.
        private void SceneLight(RoomScene s, LightDevice d, Dictionary<string, object> q)
        {
            if (q.ContainsKey("in") && !Bool(q, "in")) { s.Lights.Remove(d.Id); Save(); return; }
            var look = s.Lights.TryGetValue(d.Id, out var had) ? had.Copy() : Live(d);
            bool change = Edit(look, q);
            s.Lights[d.Id] = look;
            if (change && _store.Scene == s.Id) Apply(d, look.Copy());
            Save();
        }

        private bool Edit(LightLook look, Dictionary<string, object> q)
        {
            bool change = false;
            if (q.ContainsKey("on")) { look.On = Bool(q, "on"); change = true; }
            if (q.ContainsKey("brightness")) { look.Brightness = Range(q, "brightness", 1, 100); look.On = true; change = true; }
            if (q.ContainsKey("color")) { look.Color = Hex(Str(q, "color")); look.Kelvin = 0; look.Ambient = false; look.Effect = ""; look.On = true; change = true; }
            if (q.ContainsKey("kelvin")) { look.Kelvin = Range(q, "kelvin", 2000, 9000); look.Ambient = false; look.Effect = ""; look.On = true; change = true; }
            if (q.ContainsKey("ambient")) { look.Ambient = Bool(q, "ambient"); if (look.Ambient) { look.On = true; look.Effect = ""; } change = true; }
            if (q.ContainsKey("effect"))
            {
                var e = Str(q, "effect");
                if (e != "" && !RoomStream.Effects.Contains(e) && !(e.StartsWith(RoomStream.ScriptMark) && _scripts != null && _scripts.Has(e.Substring(RoomStream.ScriptMark.Length)))) throw new ArgumentException("Unknown effect.");
                look.Effect = e; look.Ambient = false; if (e != "") look.On = true; change = true;
            }
            if (q.TryGetValue("palette", out var raw))
            {
                var list = (raw as System.Collections.IEnumerable ?? throw new ArgumentException("palette must be a list.")).Cast<object>().Select(c => Hex(c as string ?? "")).ToList();
                if (raw is string || list.Count > 8) throw new ArgumentException("palette takes up to 8 colors.");
                look.Palette = list; change = true;
            }
            if (q.ContainsKey("speed")) { look.Speed = Range(q, "speed", 1, 100); change = true; }
            return change;
        }

        // Brings one light to `want`, sending only what differs.
        private void Apply(LightDevice d, LightLook want)
        {
            if (!d.Usb && !_mine)
            {
                if (_orphan && _hand) Open(false); // somebody sits here, and Core does not come back
                else
                {
                    Chosen(d, want);
                    if (!want.On) want.Ambient = false;
                    if (want.Ambient) want.Effect = "";
                    _again[d.Id] = want; _asked.Add(d.Id);
                    _later.Change(2000, Timeout.Infinite);
                    return;
                }
            }
            var now = d.Look;
            _watch.Remove(d.Id); _again.Remove(d.Id);
            if (d.Usb)
            {
                if (!want.On) want.Ambient = false;
                want.Effect = want.Effect ?? "";
                bool taken = !d.Own;
                d.Look = want; d.Own = true; d.Touched = DateTime.UtcNow;
                if (taken) Owned?.Invoke();
                _stream?.Set(d, want);
                _later.Change(2000, Timeout.Infinite); // not on every step of a slider
                return;
            }
            Chosen(d, want);
            if (!want.On) want.Ambient = false;
            if (want.Ambient) want.Effect = "";
            if (_stream == null) want.Ambient = false;
            bool move = _stream != null && want.On && (want.Ambient || !string.IsNullOrEmpty(want.Effect));
            bool moved = _stream != null && _stream.Has(d.Id);
            if (moved && !move) { _stream.Remove(d.Id); d.Streams = DateTime.MinValue; }
            else if (!move && d.Streams != DateTime.MinValue)
            {
                // Still in the stream from before a restart. There it would miss a plain command now and then.
                try { using (var c = new GoveeClient(d.Ip, _controlPort)) c.Deactivate(); } catch (Exception ex) { Log.Write("Light " + d.Sku + ": " + ex.Message); }
                d.Streams = DateTime.MinValue; moved = true;
            }
            if (move)
            {
                _stream.Set(d, want, d.Split && now.On && DateTime.UtcNow - d.Streams < TimeSpan.FromSeconds(10), now.Brightness);
                if (!moved) { _soon = DateTime.UtcNow.AddSeconds(3); _look.Change(700, 5000); }
            }
            else if (!want.On) Send(d, "turn", "{\"value\":0}");
            else
            {
                if (!now.On || moved) Send(d, "turn", "{\"value\":1}");
                if (!now.On || moved || now.Brightness != want.Brightness) Send(d, "brightness", "{\"value\":" + want.Brightness + "}");
                if (!now.On || moved || now.Color != want.Color || now.Kelvin != want.Kelvin)
                {
                    int c = Convert.ToInt32(want.Color.Substring(1), 16);
                    Send(d, "colorwc", "{\"color\":{\"r\":" + (c >> 16) + ",\"g\":" + ((c >> 8) & 255) + ",\"b\":" + (c & 255) + "},\"colorTemInKelvin\":" + want.Kelvin + "}");
                }
            }
            d.Look = want;
            d.Touched = DateTime.UtcNow;
            _later.Change(2000, Timeout.Infinite);
        }

        private void Snapshot(RoomScene s)
        {
            // A light that is unplugged right now keeps what the scene already knew about it.
            foreach (var d in _store.Devices.Where(d => Online(d) && (!d.Usb || d.Own))) s.Lights[d.Id] = Live(d);
        }
        private LightLook Live(LightDevice d) => _again.ContainsKey(d.Id) ? Wanted(d).Copy() : With(d.Look, l => { l.Ambient = Following(d); l.On |= l.Ambient; });
        private bool Moving(LightDevice d) => _stream != null && _stream.Has(d.Id);

        private void Send(LightDevice d, string cmd, string data)
        {
            try { _send.SendTo(Encoding.UTF8.GetBytes("{\"msg\":{\"cmd\":\"" + cmd + "\",\"data\":" + data + "}}"), new IPEndPoint(IPAddress.Parse(d.Ip), _controlPort)); }
            catch (Exception ex) { Log.Write("Light " + d.Sku + " " + cmd + ": " + ex.Message); }
        }

        private Dictionary<string, object> Describe() => new Dictionary<string, object>
        {
            ["removed"] = _store.Removed.Select(d => new { id = d.Id, name = d.Name }).ToList(),
            ["devices"] = _store.Devices.Select(d => new Dictionary<string, object>
            {
                ["id"] = d.Id, ["name"] = d.Name, ["model"] = d.Sku, ["icon"] = d.Icon, ["online"] = Online(d),
                ["area"] = d.Area, ["split"] = d.Split, ["segments"] = d.Count, ["flip"] = d.Flip, ["usb"] = d.Usb, ["own"] = d.Own, ["screen"] = Settings?.Screen == true && d.Id == OledScreen.Keyboard, ["busy"] = _usb?.Find(d.Id)?.Busy ?? "",
                ["place"] = d.Place ?? _usb?.Find(d.Id)?.Place.ToList(), ["gain"] = d.Gain ?? new List<double> { 1, 1, 1 }, ["vivid"] = d.Vivid,
                ["look"] = _again.ContainsKey(d.Id) ? Show(Wanted(d), Wanted(d).Ambient) : Show(d.Look, Following(d))
            }).ToList(),
            ["open"] = _store.Scenes.Where(s => s.Id == _open).SelectMany(s => s.Lights).ToDictionary(l => l.Key, l => (object)Show(l.Value, l.Value.Ambient)),
            ["scenes"] = _store.Scenes.Select(s => new Dictionary<string, object> { ["id"] = s.Id, ["name"] = s.Name }).ToList(),
            ["scene"] = _store.Scene, ["dirty"] = _dirty, ["match"] = _stream?.Comparing ?? "",
            ["game"] = new Dictionary<string, object> { ["on"] = _store.Gaming, ["effect"] = _store.GameEffect, ["now"] = _store.Before != null }
        };

        private Dictionary<string, object> Show(LightLook l, bool ambient) => new Dictionary<string, object>
        {
            ["on"] = l.On, ["color"] = l.Color, ["kelvin"] = l.Kelvin, ["brightness"] = l.Brightness, ["ambient"] = ambient,
            ["effect"] = l.Effect ?? "", ["effectName"] = (l.Effect ?? "").StartsWith(RoomStream.ScriptMark) ? _scripts?.Title(l.Effect.Substring(RoomStream.ScriptMark.Length)) ?? "" : "", ["palette"] = l.Palette ?? new List<string>(), ["speed"] = l.Speed
        };

        // ---- talking to the lights --------------------------------------------------------

        // A strip that is streaming answers nothing else, but it is clearly there.
        private bool Online(LightDevice d) => d.Usb ? _usb?.Find(d.Id)?.Present == true : DateTime.UtcNow - d.Seen < TimeSpan.FromSeconds(30);

        private bool Following(LightDevice d) => Moving(d) && d.Look.Ambient;

        private void Refresh(bool mayScan = true)
        {
            if (Interlocked.Exchange(ref _refreshing, 1) == 1) return;
            _lastRefresh = DateTime.UtcNow;
            bool scan = mayScan && _scan && DateTime.UtcNow - _lastScan > TimeSpan.FromSeconds(60);
            if (scan) _lastScan = DateTime.UtcNow;
            ThreadPool.QueueUserWorkItem(_ =>
            {
                try { Poll(scan); }
                catch (Exception ex) { Log.Write("Light status: " + ex.Message); }
                finally { Volatile.Write(ref _refreshing, 0); }
            });
        }

        private void Poll(bool scan)
        {
            lock (ReplyPortGate)
            using (var sock = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp))
            {
                sock.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                sock.Bind(new IPEndPoint(_scan ? IPAddress.Any : IPAddress.Loopback, _replyPort));
                // Windows otherwise turns "port unreachable" from an unplugged light into a receive error.
                sock.IOControl(unchecked((int)0x9800000C), new byte[] { 0, 0, 0, 0 }, null);
                var asked = DateTime.UtcNow;
                if (scan)
                {
                    var hello = Encoding.UTF8.GetBytes("{\"msg\":{\"cmd\":\"scan\",\"data\":{\"account_topic\":\"reserve\"}}}");
                    // Through every network, not only the one Windows prefers: that can be a VPN, where no light hears it.
                    foreach (var nic in System.Net.NetworkInformation.NetworkInterface.GetAllNetworkInterfaces())
                    {
                        if (nic.OperationalStatus != System.Net.NetworkInformation.OperationalStatus.Up || nic.NetworkInterfaceType == System.Net.NetworkInformation.NetworkInterfaceType.Loopback) continue;
                        foreach (var a in nic.GetIPProperties().UnicastAddresses)
                        {
                            if (a.Address.AddressFamily != AddressFamily.InterNetwork) continue;
                            try
                            {
                                sock.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastInterface, a.Address.GetAddressBytes());
                                sock.SendTo(hello, new IPEndPoint(IPAddress.Parse("239.255.255.250"), 4001));
                            }
                            catch (SocketException) { }
                        }
                    }
                }
                List<string> ips; HashSet<string> moving;
                if (!Monitor.TryEnter(_gate, 200)) return;
                try { ips = _store.Devices.Where(d => !d.Usb).Select(d => d.Ip).ToList(); moving = new HashSet<string>(_store.Devices.Where(d => !d.Usb && d.Split).Select(d => d.Ip)); } finally { Monitor.Exit(_gate); }
                foreach (var ip in ips) { Ask(sock, ip); if (moving.Contains(ip)) Ask(sock, ip, "status"); }
                var buf = new byte[8192];
                var end = DateTime.UtcNow.AddMilliseconds(scan ? 1500 : 700);
                while (true)
                {
                    int left = (int)(end - DateTime.UtcNow).TotalMilliseconds;
                    if (left <= 0) break;
                    sock.ReceiveTimeout = left;
                    EndPoint from = new IPEndPoint(IPAddress.Any, 0);
                    int n;
                    try { n = sock.ReceiveFrom(buf, ref from); } catch (SocketException) { break; }
                    var ip = ((IPEndPoint)from).Address.ToString();
                    try { if (Learn(ip, Encoding.UTF8.GetString(buf, 0, n), asked)) Ask(sock, ip); }
                    catch (Exception ex) { Log.Write("Ignored answer from a light: " + ex.Message); }
                }
            }
        }
        private void Ask(Socket s, string ip, string what = "devStatus")
        {
            try { s.SendTo(Encoding.UTF8.GetBytes("{\"msg\":{\"cmd\":\"" + what + "\",\"data\":{}}}"), new IPEndPoint(IPAddress.Parse(ip), _controlPort)); } catch (SocketException) { }
        }

        // Returns true for a device that should be asked for its state.
        private bool Learn(string ip, string json, DateTime asked)
        {
            var msg = (Dictionary<string, object>)new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(json)["msg"];
            var data = (Dictionary<string, object>)msg["data"];
            if (!Monitor.TryEnter(_gate, 200)) return false; // see Poll
            try
            {
                if (Str(msg, "cmd") == "scan")
                {
                    // Only trust the sender's own address, never one named inside the packet.
                    var id = Str(data, "device");
                    if (id.Length == 0 || id.Length > 64) return false;
                    var removed = _store.Removed.FirstOrDefault(x => x.Id == id);
                    if (removed != null)
                    {
                        if (removed.Ip != ip) { removed.Ip = ip; Save(); }
                        return false;
                    }
                    var d = _store.Devices.FirstOrDefault(x => x.Id == id);
                    if (d == null)
                    {
                        if (_store.Devices.Count + _store.Removed.Count >= 40) return false;
                        var sku = new string(Str(data, "sku").Where(char.IsLetterOrDigit).Take(12).ToArray());
                        _store.Devices.Add(d = New(id, ip, sku));
                        Log.Write("Found light " + sku);
                        Save();
                    }
                    else if (d.Ip != ip) { d.Ip = ip; if (Moving(d)) _stream.Set(d, d.Look); Save(); }
                    return true;
                }
                bool mode = Str(msg, "cmd") == "status";
                if (!mode && Str(msg, "cmd") != "devStatus") return false;
                var light = _store.Devices.FirstOrDefault(x => x.Ip == ip);
                if (light == null) return false;
                light.Seen = DateTime.UtcNow;
                if (mode)
                {
                    bool takes = Str(data, "pt") == "uwABsgEJ" && (!data.TryGetValue("onOff", out var lit) || Convert.ToInt32(lit) == 1);
                    light.Streams = takes && light.Touched.AddSeconds(1.5) < asked ? DateTime.UtcNow : DateTime.MinValue;
                    if (Moving(light)) { if (light.Touched.AddSeconds(.3) < asked) _stream.Taken(light.Id, takes); Streams(light, Str(data, "pt")); }
                    return false;
                }
                // Lights report a new state a moment late; do not let the slider jump back.
                if (light.Touched.AddSeconds(1.5) > asked) return false;
                var look = light.Look.Copy();
                look.Ambient = false;
                look.On = Convert.ToInt32(data["onOff"]) == 1;
                look.Brightness = Math.Max(1, Math.Min(100, Convert.ToInt32(data["brightness"])));
                var c = (Dictionary<string, object>)data["color"];
                look.Color = "#" + string.Concat(new[] { "r", "g", "b" }.Select(k => ((byte)Math.Max(0, Math.Min(255, Convert.ToInt32(c[k])))).ToString("X2")));
                look.Kelvin = data.TryGetValue("colorTemInKelvin", out var kelvin) ? Convert.ToInt32(kelvin) : 0;
                if (Moving(light)) { Compare(light, look); return false; }
                if (look.On) look.Effect = ""; // switched on by somebody else: no effect runs
                light.Look = look;
                return false;
            }
            finally { Monitor.Exit(_gate); }
        }

        // ---- somebody else at the lights --------------------------------------------------
        // Alexa, Home Assistant or the Govee app may take a light that shows an effect here. It then belongs to them until an
        // effect is started again. While it streams, a light still reports its last plain colour, and whether it takes the stream.

        private sealed class Watch { public LightLook First, Last; public int Off, Color, Left, Silent; }
        private readonly Dictionary<string, Watch> _watch = new Dictionary<string, Watch>();
        private Watch Watching(LightDevice d)
        {
            // Not while it starts, or after a break: its answers lag behind, and it may have dropped the stream by itself.
            if (_stream.Steady(d.Id) < 8000) { _watch.Remove(d.Id); return null; }
            return _watch.TryGetValue(d.Id, out var w) ? w : _watch[d.Id] = new Watch();
        }
        private void Compare(LightDevice d, LightLook now)
        {
            var w = Watching(d); if (w == null) return;
            w.Last = now; w.First = w.First ?? now;
            w.Off = now.On ? 0 : w.Off + 1;
            // Without segments the effect itself is made of plain colours.
            w.Color = d.Split && (now.Color != w.First.Color || now.Kelvin != w.First.Kelvin) ? w.Color + 1 : 0;
            if (w.Off > 1 || w.Color > 1) Yield(d, now);
            else if (d.Try && d.Split && ++w.Silent > 2) Plain(d); // it never said that it takes the stream
        }
        private void Streams(LightDevice d, string pt)
        {
            if (pt != "uwABsgEJ" && pt != "uwABsgAI") return; // BB 00 01 B2 01 09: takes the stream; 00 08: does not
            var w = Watching(d); if (w == null) return;
            w.Left = pt == "uwABsgAI" ? w.Left + 1 : 0;
            if (d.Try && w.Left == 0) { d.Try = false; Log.Write(d.Sku + ": takes colors along its length, " + d.Count + " of them"); Save(); }
            if (d.Try && w.Left > 1) Plain(d);
            else if (w.Left > 1 && w.Last != null) Yield(d, w.Last);
        }
        private void Plain(LightDevice d)
        {
            Log.Write(d.Sku + ": takes one color only");
            d.Split = d.Try = false; _watch.Remove(d.Id); _stream.Set(d, d.Look); Save();
        }
        private void Yield(LightDevice d, LightLook now)
        {
            Log.Write(d.Sku + ": somebody else took over (" + (now.On ? now.Color : "off") + "), the effect ends");
            _watch.Remove(d.Id); _stream.Remove(d.Id);
            now.Effect = ""; now.Ambient = false; d.Look = now; _dirty = true;
            Save();
        }

        // ---- for the settings -------------------------------------------------------------

        public List<(string Id, string Name, int Count)> Long() // lights with colours along their length: id, name, how many
        {
            lock (_gate) return _store.Devices.Where(d => !d.Usb && d.Split).Select(d => (d.Id, d.Name, d.Count)).ToList();
        }
        // Returns false while the light shows no effect, for then it cannot show the count either.
        public bool Count(string id, int segments)
        {
            lock (_gate)
            {
                var d = Find(id); d.Segments = segments; Save();
                if (!Moving(d)) return false;
                _stream.Set(d, d.Look); _stream.Count(id);
                return true;
            }
        }

        // ---- input checks -----------------------------------------------------------------

        private LightDevice Find(string id) => _store.Devices.FirstOrDefault(d => d.Id == id) ?? throw new ArgumentException("Unknown light.");
        private RoomScene Scene(string id) => _store.Scenes.FirstOrDefault(s => s.Id == id) ?? throw new ArgumentException("Unknown scene.");
        private static LightLook With(LightLook l, Action<LightLook> f) { l = l.Copy(); f(l); return l; }
        private static string Str(Dictionary<string, object> q, string k) => q.TryGetValue(k, out var v) ? v as string ?? "" : "";
        private static bool Bool(Dictionary<string, object> q, string k) => q.TryGetValue(k, out var v) && v is bool b ? b : throw new ArgumentException(k + " must be true or false.");
        private static int Range(Dictionary<string, object> q, string k, int lo, int hi) => Math.Max(lo, Math.Min(hi, Convert.ToInt32(q[k])));
        // null in the request means: back to the default.
        private static List<double> Numbers(Dictionary<string, object> q, string k, int n)
        {
            if (q[k] == null) return null;
            var l = q[k] is string ? null : (q[k] as System.Collections.IEnumerable)?.Cast<object>().Select(Convert.ToDouble).ToList();
            return l != null && l.Count == n && l.All(v => v >= 0 && v <= 1) ? l : throw new ArgumentException(k + " takes " + n + " numbers from 0 to 1.");
        }
        private static string Hex(string s) => s.Length == 7 && s[0] == '#' && s.Skip(1).All(Uri.IsHexDigit) ? s.ToUpperInvariant() : throw new ArgumentException("color must be #RRGGBB.");
        private static string Name(Dictionary<string, object> q, string fallback)
        {
            var s = new string(Str(q, "name").Where(c => !char.IsControl(c)).ToArray()).Trim();
            if (s.Length == 0) return fallback ?? throw new ArgumentException("A name is needed.");
            return s.Length > 32 ? s.Substring(0, 32) : s;
        }
        public void Dispose() { _look.Dispose(); _go.Dispose(); _later.Dispose(); lock (_gate) if (_store.Devices.Any(d => d.Own)) Save(); _send.Dispose(); }
    }
}

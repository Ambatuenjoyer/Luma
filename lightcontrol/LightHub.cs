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
        public bool Flip { get; set; }            // mounted the other way round
        public LightLook Look { get; set; } = new LightLook();
        [ScriptIgnore] public DateTime Seen;     // last answer from the device
        [ScriptIgnore] public DateTime Touched;  // last command: a status sent before it must not undo it
    }

    internal sealed class RoomScene
    {
        public string Id { get; set; }
        public string Name { get; set; }
        public Dictionary<string, LightLook> Lights { get; set; } = new Dictionary<string, LightLook>();
    }

    // The screen-following stream belongs to TrayApp. The hub only asks it to start or stop, so
    // there is never a second sender for one strip.
    internal interface IAmbient
    {
        string ActiveIp { get; }                 // null when nothing streams
        bool Supports(string ip, string sku);
        void Start(string ip);
        void Stop();
        void Brightness(int value);
    }

    // Every Govee light on the LAN, plus room scenes. Uses Govee's documented LAN API:
    // scan, devStatus, turn, brightness and colorwc. Anything that moves goes through RoomStream.
    // No account and no cloud.
    internal sealed class LightHub : IDisposable
    {
        private sealed class Store
        {
            public List<LightDevice> Devices { get; set; } = new List<LightDevice>();
            public List<RoomScene> Scenes { get; set; } = new List<RoomScene>();
            public string Scene { get; set; } = "";
        }

        internal static readonly object ReplyPortGate = new object(); // one reader of UDP 4002 at a time in this process
        public static readonly string[] Icons = { "bulb", "desk", "bars", "strip", "monitor", "ceiling" };

        private readonly object _gate = new object();
        private readonly string _file;
        private readonly int _controlPort, _replyPort;
        private readonly bool _scan;
        private readonly IAmbient _ambient;
        private readonly Socket _send = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
        private readonly Store _store;
        private readonly RoomStream _stream;
        private string _open = ""; // scene whose lights are part of the answers, while it is being edited
        private bool _dirty;
        private int _refreshing;
        private DateTime _lastRefresh = DateTime.MinValue, _lastScan = DateTime.MinValue;

        public LightHub(string file, IAmbient ambient, int controlPort = 4003, int replyPort = 4002, string[] fixedIps = null, RoomStream stream = null)
        {
            _file = file; _ambient = ambient; _controlPort = controlPort; _replyPort = replyPort; _scan = fixedIps == null; _stream = stream;
            _store = Load(file);
            // Nothing streams yet, so do not claim that a light still moves.
            foreach (var d in _store.Devices) { d.Look.Ambient = false; d.Look.Effect = ""; }
            foreach (var ip in fixedIps ?? new string[0])
                if (_store.Devices.All(d => d.Ip != ip)) _store.Devices.Add(New("ip:" + ip, ip, ""));
        }

        private static Store Load(string file)
        {
            try { if (File.Exists(file)) return new JavaScriptSerializer().Deserialize<Store>(File.ReadAllText(file)) ?? new Store(); }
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
            try
            {
                var temp = file_temp();
                File.WriteAllText(temp, new JavaScriptSerializer().Serialize(_store));
                if (File.Exists(_file)) File.Replace(temp, _file, null); else File.Move(temp, _file);
            }
            catch (Exception ex) { Log.Write("lights.json: " + ex.Message); }
        }
        private string file_temp() => _file + ".tmp";

        private static LightDevice New(string id, string ip, string sku) => new LightDevice
        {
            Id = id, Ip = ip, Sku = sku, Name = "Govee " + (sku.Length > 0 ? sku : ip),
            Icon = sku == "H6047" || sku == "H6046" || sku == "H6056" ? "bars" : sku.StartsWith("H61") ? "strip" : "bulb",
            Split = sku == "H6047" || sku == "H6046" || sku == "H6056" || sku == "H6609"
        };

        // ---- requests from the pipe -------------------------------------------------------

        public Dictionary<string, object> Handle(Dictionary<string, object> q)
        {
            var op = Str(q, "op");
            lock (_gate)
            {
                switch (op)
                {
                    case "list": break;
                    case "scan": _lastScan = _lastRefresh = DateTime.MinValue; break;
                    case "set": Set(Find(Str(q, "id")), q); break;
                    case "all":
                        foreach (var d in _store.Devices.Where(Online)) Apply(d, With(d.Look, l => l.On = Bool(q, "on")));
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
        }

        private void Set(LightDevice d, Dictionary<string, object> q)
        {
            bool meta = false;
            if (q.ContainsKey("name")) { d.Name = Name(q, null); meta = true; }
            if (q.ContainsKey("icon")) { var i = Str(q, "icon"); if (!Icons.Contains(i)) throw new ArgumentException("Unknown icon."); d.Icon = i; meta = true; }
            if (q.ContainsKey("area")) { var a = Str(q, "area"); if (!RoomStream.Areas.Contains(a)) throw new ArgumentException("Unknown area."); d.Area = a; meta = true; }
            if (q.ContainsKey("split")) { d.Split = Bool(q, "split"); meta = true; }
            if (q.ContainsKey("flip")) { d.Flip = Bool(q, "flip"); meta = true; }
            if (meta && _stream != null && _stream.Has(d.Id)) _stream.Set(d, d.Look);
            var look = d.Look.Copy();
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

        private static bool Edit(LightLook look, Dictionary<string, object> q)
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
                if (e != "" && !RoomStream.Effects.Contains(e)) throw new ArgumentException("Unknown effect.");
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
            var now = d.Look;
            bool streaming = _ambient != null && _ambient.ActiveIp == d.Ip;
            if (!want.On) want.Ambient = false;
            if (want.Ambient) want.Effect = "";
            bool tray = want.Ambient && _ambient != null && _ambient.Supports(d.Ip, d.Sku); // the light bars keep their own tuned stream
            if (want.Ambient && !tray && _stream == null) want.Ambient = false;
            bool move = _stream != null && want.On && !tray && (want.Ambient || !string.IsNullOrEmpty(want.Effect));
            bool moved = _stream != null && _stream.Has(d.Id);
            if (streaming && !tray) _ambient.Stop();
            if (moved && !move) _stream.Remove(d.Id);
            if (move) _stream.Set(d, want);
            else if (tray)
            {
                if (!streaming) _ambient.Start(d.Ip);
                if (now.Brightness != want.Brightness || !streaming) _ambient.Brightness(want.Brightness);
            }
            else if (!want.On) Send(d, "turn", "{\"value\":0}");
            else
            {
                streaming |= moved;
                if (!now.On || streaming) Send(d, "turn", "{\"value\":1}");
                if (!now.On || streaming || now.Brightness != want.Brightness) Send(d, "brightness", "{\"value\":" + want.Brightness + "}");
                if (!now.On || streaming || now.Color != want.Color || now.Kelvin != want.Kelvin)
                {
                    int c = Convert.ToInt32(want.Color.Substring(1), 16);
                    Send(d, "colorwc", "{\"color\":{\"r\":" + (c >> 16) + ",\"g\":" + ((c >> 8) & 255) + ",\"b\":" + (c & 255) + "},\"colorTemInKelvin\":" + want.Kelvin + "}");
                }
            }
            d.Look = want;
            d.Touched = DateTime.UtcNow;
        }

        private void Snapshot(RoomScene s)
        {
            // A light that is unplugged right now keeps what the scene already knew about it.
            foreach (var d in _store.Devices.Where(Online)) s.Lights[d.Id] = Live(d);
        }
        private LightLook Live(LightDevice d) => With(d.Look, l => { l.Ambient = Following(d); l.On |= l.Ambient; });
        private bool Moving(LightDevice d) => _stream != null && _stream.Has(d.Id);

        private void Send(LightDevice d, string cmd, string data)
        {
            try { _send.SendTo(Encoding.UTF8.GetBytes("{\"msg\":{\"cmd\":\"" + cmd + "\",\"data\":" + data + "}}"), new IPEndPoint(IPAddress.Parse(d.Ip), _controlPort)); }
            catch (Exception ex) { Log.Write("Light " + d.Sku + " " + cmd + ": " + ex.Message); }
        }

        private Dictionary<string, object> Describe() => new Dictionary<string, object>
        {
            ["devices"] = _store.Devices.Select(d => new Dictionary<string, object>
            {
                ["id"] = d.Id, ["name"] = d.Name, ["model"] = d.Sku, ["icon"] = d.Icon, ["online"] = Online(d),
                ["area"] = d.Area, ["split"] = d.Split, ["flip"] = d.Flip, ["tuned"] = _ambient != null && _ambient.Supports(d.Ip, d.Sku),
                ["look"] = Show(d.Look, Following(d))
            }).ToList(),
            ["open"] = _store.Scenes.Where(s => s.Id == _open).SelectMany(s => s.Lights).ToDictionary(l => l.Key, l => (object)Show(l.Value, l.Value.Ambient)),
            ["scenes"] = _store.Scenes.Select(s => new Dictionary<string, object> { ["id"] = s.Id, ["name"] = s.Name }).ToList(),
            ["scene"] = _store.Scene, ["dirty"] = _dirty
        };

        private static Dictionary<string, object> Show(LightLook l, bool ambient) => new Dictionary<string, object>
        {
            ["on"] = l.On, ["color"] = l.Color, ["kelvin"] = l.Kelvin, ["brightness"] = l.Brightness, ["ambient"] = ambient,
            ["effect"] = l.Effect ?? "", ["palette"] = l.Palette ?? new List<string>(), ["speed"] = l.Speed
        };

        // ---- talking to the lights --------------------------------------------------------

        // A strip that is streaming answers nothing else, but it is clearly there.
        private bool Online(LightDevice d) => DateTime.UtcNow - d.Seen < TimeSpan.FromSeconds(30) || (_ambient != null && _ambient.ActiveIp == d.Ip);

        // The tray menu can start the stream too, and starting takes a few seconds.
        private bool Following(LightDevice d) => (Moving(d) && d.Look.Ambient) || _ambient != null && (_ambient.ActiveIp == d.Ip || (d.Look.Ambient && d.Touched.AddSeconds(10) > DateTime.UtcNow));

        private void Refresh()
        {
            if (Interlocked.Exchange(ref _refreshing, 1) == 1) return;
            _lastRefresh = DateTime.UtcNow;
            bool scan = _scan && DateTime.UtcNow - _lastScan > TimeSpan.FromSeconds(60);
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
                List<string> ips;
                // Never wait long for _gate here: its holder may be waiting for the UI thread, which in turn
                // may be waiting for this port.
                if (!Monitor.TryEnter(_gate, 200)) return;
                try { ips = _store.Devices.Select(d => d.Ip).ToList(); } finally { Monitor.Exit(_gate); }
                foreach (var ip in ips) Ask(sock, ip);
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
        private void Ask(Socket s, string ip)
        {
            try { s.SendTo(Encoding.UTF8.GetBytes("{\"msg\":{\"cmd\":\"devStatus\",\"data\":{}}}"), new IPEndPoint(IPAddress.Parse(ip), _controlPort)); } catch (SocketException) { }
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
                    var d = _store.Devices.FirstOrDefault(x => x.Id == id);
                    if (d == null)
                    {
                        if (_store.Devices.Count >= 40) return false;
                        var sku = new string(Str(data, "sku").Where(char.IsLetterOrDigit).Take(12).ToArray());
                        _store.Devices.Add(d = New(id, ip, sku));
                        Log.Write("Found light " + sku);
                        Save();
                    }
                    else if (d.Ip != ip) { d.Ip = ip; Save(); }
                    return true;
                }
                if (Str(msg, "cmd") != "devStatus") return false;
                var light = _store.Devices.FirstOrDefault(x => x.Ip == ip);
                if (light == null) return false;
                light.Seen = DateTime.UtcNow;
                // Lights report a new state a moment late; do not let the slider jump back.
                if (light.Touched.AddSeconds(1.5) > asked || (_ambient != null && _ambient.ActiveIp == ip) || Moving(light)) return false;
                var look = light.Look.Copy();
                look.Ambient = false;
                look.On = Convert.ToInt32(data["onOff"]) == 1;
                look.Brightness = Math.Max(1, Math.Min(100, Convert.ToInt32(data["brightness"])));
                var c = (Dictionary<string, object>)data["color"];
                look.Color = "#" + string.Concat(new[] { "r", "g", "b" }.Select(k => ((byte)Math.Max(0, Math.Min(255, Convert.ToInt32(c[k])))).ToString("X2")));
                look.Kelvin = data.TryGetValue("colorTemInKelvin", out var kelvin) ? Convert.ToInt32(kelvin) : 0;
                light.Look = look;
                return false;
            }
            finally { Monitor.Exit(_gate); }
        }

        // ---- input checks -----------------------------------------------------------------

        private LightDevice Find(string id) => _store.Devices.FirstOrDefault(d => d.Id == id) ?? throw new ArgumentException("Unknown light.");
        private RoomScene Scene(string id) => _store.Scenes.FirstOrDefault(s => s.Id == id) ?? throw new ArgumentException("Unknown scene.");
        private static LightLook With(LightLook l, Action<LightLook> f) { l = l.Copy(); f(l); return l; }
        private static string Str(Dictionary<string, object> q, string k) => q.TryGetValue(k, out var v) ? v as string ?? "" : "";
        private static bool Bool(Dictionary<string, object> q, string k) => q.TryGetValue(k, out var v) && v is bool b ? b : throw new ArgumentException(k + " must be true or false.");
        private static int Range(Dictionary<string, object> q, string k, int lo, int hi) => Math.Max(lo, Math.Min(hi, Convert.ToInt32(q[k])));
        private static string Hex(string s) => s.Length == 7 && s[0] == '#' && s.Skip(1).All(Uri.IsHexDigit) ? s.ToUpperInvariant() : throw new ArgumentException("color must be #RRGGBB.");
        private static string Name(Dictionary<string, object> q, string fallback)
        {
            var s = new string(Str(q, "name").Where(c => !char.IsControl(c)).ToArray()).Trim();
            if (s.Length == 0) return fallback ?? throw new ArgumentException("A name is needed.");
            return s.Length > 32 ? s.Substring(0, 32) : s;
        }
        public void Dispose() => _send.Dispose();
    }
}

using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;

namespace GoveeDreamView
{
    internal interface IScreen : IDisposable
    {
        void Capture();
        double HorizontalInset(int mode);
        void AverageRegion(double x0, double y0, double x1, double y1, byte[] rgb, int off, double dominance = 0, bool adaptive = false);
    }

    // Moving light for every light: DreamView (the
    // light follows its part of the screen) and effects made here from a few colours.
    // Lights that take DreamView packets get one colour per segment. For the rest the same picture is
    // averaged to one colour and sent with the documented colorwc command, a few times a second.
    internal sealed class RoomStream : IDisposable
    {
        public static readonly string[] Effects = { "breathe", "cycle", "wave", "candle" };
        public static readonly string[] Areas = { "all", "left", "right", "top", "bottom" };
        public const int MaxSegments = 84; // more do not fit into one packet
        private const int PlainEveryMs = 120;

        private sealed class Target
        {
            public GoveeClient Client;       // or, for a light on USB:
            public UsbLight Usb;
            public double[] Place, Gain; public int Vivid = 100;
            public string Id, Ip, Area;
            public bool Split, Flip; public int Segments; public long CountUntil;
            public LightLook Look;
            public int Sent = -1;            // brightness last sent
            public long Started, LastPlain = -1000;
            public int Armed; public bool Taken; // the light itself said that it is on and takes the stream
            public string Show; public double[] From; public long FromAt, FadeAt; // what it showed before the last change
            public byte[] Out;
            public long SentAt = -100000, Steady; // last colours that went out; since when without a break
            public double[] Now;
            public byte[] Last;
            public readonly Random Dice = new Random();
            public double Flame = 1, FlameTo = 1;
        }

        private readonly object _gate = new object();
        private readonly Dictionary<string, Target> _targets = new Dictionary<string, Target>();
        private readonly Func<Config> _cfg;
        private readonly Func<Config, IScreen> _open;
        private readonly int _port;
        private readonly System.Diagnostics.Stopwatch _clock = System.Diagnostics.Stopwatch.StartNew();
        private readonly UsbLights _usb;
        private readonly ScriptHost _scripts;
        private Thread _worker;
        private bool _stop;
        private string _same; private long _sameUntil;

        public RoomStream(Func<Config> cfg, Func<Config, IScreen> open, int port = 4003, UsbLights usb = null, ScriptHost scripts = null) { _cfg = cfg; _open = open; _port = port; _usb = usb; _scripts = scripts; }

        public double Depth => _cfg().SamplingDepth;
        public bool Has(string id) { lock (_gate) return _targets.ContainsKey(id); }

        // `streams`: the light still takes the stream, as after a restart of this program. To begin anew would make it blink.
        public void Set(LightDevice d, LightLook look, bool streams = false, int brightness = -1)
        {
            lock (_gate)
            {
                if (_targets.TryGetValue(d.Id, out var t) && (t.Ip != d.Ip || t.Split != d.Split)) { Leave(t); _targets.Remove(d.Id); t = null; }
                if (t == null)
                {
                    var usb = _usb?.Find(d.Id);
                    if (d.Usb && usb == null) return;
                    _targets[d.Id] = t = new Target { Id = d.Id, Ip = d.Ip, Usb = usb, Client = usb != null ? null : new GoveeClient(d.Ip, _port), Started = _clock.ElapsedMilliseconds };
                    if (streams && usb == null) { t.Armed = 3; t.Taken = true; t.Sent = brightness; t.SentAt = t.Steady = _clock.ElapsedMilliseconds; }
                }
                t.Place = d.Place?.ToArray() ?? t.Usb?.Place; t.Gain = d.Gain?.ToArray(); t.Vivid = d.Vivid;
                t.Area = d.Area; t.Split = d.Split; t.Segments = d.Count; t.Flip = d.Flip; t.Look = look;
                if (_worker == null) { _worker = new Thread(Run) { IsBackground = true, Name = "room-stream" }; _worker.Start(); }
            }
        }

        // The colour all moving lights show for comparison, or null.
        public string Comparing { get { lock (_gate) return _same != null && _clock.ElapsedMilliseconds < _sameUntil ? _same : null; } }
        public void Compare(string color) { lock (_gate) { _same = color; _sameUntil = _clock.ElapsedMilliseconds + 60000; } }
        private bool Same(double[] want)
        {
            var hex = Comparing; if (hex == null) return false;
            int c = Rgb(hex);
            for (int i = 0; i < want.Length; i += 3) { want[i] = c >> 16; want[i + 1] = c >> 8 & 255; want[i + 2] = c & 255; }
            return true;
        }

        // After sleep a light has left the stream mode, without saying so.
        public void Rearm(string id = null, bool all = true) { lock (_gate) foreach (var t in _targets.Values.Where(t => (id == null || t.Id == id) && (all || !t.Taken))) { t.Armed = 0; t.Taken = false; t.Started = _clock.ElapsedMilliseconds; } }
        public void Taken(string id, bool yes) { lock (_gate) if (_targets.TryGetValue(id, out var t)) t.Taken = yes; }

        // How long a light has been getting its colours without a break, in ms.
        public long Steady(string id)
        {
            lock (_gate)
            {
                long now = _clock.ElapsedMilliseconds;
                return !_targets.TryGetValue(id, out var t) || t.Armed == 0 || t.Split && now - t.SentAt > 3000 ? 0 : now - t.Steady;
            }
        }

        // For a minute the last segment is red and the others are blue, to see whether their number is right.
        public void Count(string id) { lock (_gate) if (_targets.TryGetValue(id, out var t)) t.CountUntil = _clock.ElapsedMilliseconds + 60000; }

        // `leave` = false: only falls silent, so that somebody else can go on without a blink.
        public void Remove(string id, bool leave = true)
        {
            lock (_gate) if (_targets.TryGetValue(id, out var t)) { _targets.Remove(id); if (leave || t.Client == null) Leave(t); else t.Client.Dispose(); }
        }

        private static void Leave(Target t) { if (t.Usb != null) { t.Usb.Release(); return; } if (t.Split) t.Client.Deactivate(); t.Client.Dispose(); }

        private void Run()
        {
            IScreen screen = null;
            Config used = null;
            long retry = 0;
            bool said = false;
            try
            {
                while (true)
                {
                    long start = _clock.ElapsedMilliseconds;
                    var cfg = _cfg();
                    bool follow, moving;
                    lock (_gate)
                    {
                        if (_stop || _targets.Count == 0) { _worker = null; return; }
                        follow = _targets.Values.Any(t => t.Look.On && t.Look.Ambient);
                        moving = follow || _targets.Values.Any(t => t.Usb == null || t.Look.On && !string.IsNullOrEmpty(t.Look.Effect));
                    }
                    if (screen != null && (!follow || used != cfg)) { screen.Dispose(); screen = null; }
                    double inset = 0;
                    if (follow && start >= retry)
                    {
                        // Outside the lock: a still desktop makes this wait a frame.
                        try
                        {
                            if (screen == null) { screen = _open(cfg); used = cfg; }
                            screen.Capture();
                            inset = screen.HorizontalInset(cfg.AspectMode);
                            said = false;
                        }
                        catch (Exception ex)
                        {
                            // Locked, asleep or changing resolution: the lights keep their last colour meanwhile.
                            if (!said) Log.Write("DreamView capture: " + ex.Message);
                            said = true; retry = start + 1000;
                            screen?.Dispose(); screen = null;
                        }
                    }
                    lock (_gate)
                        foreach (var t in _targets.Values)
                            try { Frame(t, cfg, screen, inset, start); }
                            catch (Exception ex) { t.SentAt = -100000; t.Steady = start; if (start - t.Started < 5000) Log.Write("Light stream: " + ex.Message); }
                    int wait = !moving ? 100 : Math.Max(1000 / Math.Max(1, Math.Min(cfg.Fps, 40)) - (int)(_clock.ElapsedMilliseconds - start), 1);
                    Thread.Sleep(wait);
                }
            }
            finally { screen?.Dispose(); }
        }

        private void Frame(Target t, Config cfg, IScreen screen, double inset, long now)
        {
            if (t.Usb != null) { Keys(t, cfg, screen, inset, now); return; }
            long age = now - t.Started;
            // Commands sent while a light is still switching on get lost, so say it again shortly after.
            if (t.Armed < 3 && age >= t.Armed * 1500)
            {
                // Once it has answered that it takes the stream, more of it would only make it blink.
                if (!t.Taken) t.Client.Power(true);
                t.Client.SetBrightness(t.Look.Brightness);
                if (t.Split && !t.Taken) { Thread.Sleep(100); t.Client.EnterStream(); } // sent at once, it is dropped
                t.Sent = t.Look.Brightness; t.Armed++; t.Last = null; t.SentAt = t.Steady = now;
            }
            if (t.Sent != t.Look.Brightness) { t.Client.SetBrightness(t.Look.Brightness); t.Sent = t.Look.Brightness; }
            if (!t.Split && now - t.LastPlain < PlainEveryMs) return;

            int n = t.Split ? t.Segments : 1;
            var want = new double[n * 3];
            if (Same(want)) { }
            else if (t.Look.Effect.StartsWith(ScriptMark))
            {
                var drawn = Drawn(t);
                if (drawn == null) { Changed(t, now); Hold(t, now); return; }
                Picture(t, cfg, drawn, 0, n, want, false);
            }
            else if (!t.Look.Ambient) Effect(t, Enumerable.Range(0, n).Select(i => (double)(t.Flip ? n - 1 - i : i) / n).ToArray(), now / 1000.0, want);
            else if (screen == null) return;
            else Picture(t, cfg, screen, inset, n, want, true);
            Tune(t, want);
            if (!Blend(t, want, now)) { Hold(t, now); return; }

            if (t.Now == null || t.Now.Length != want.Length) t.Now = want;
            else
            {
                double keep = t.Look.Ambient ? cfg.Smoothing * (t.Split ? 1 : .5) : 0;
                for (int i = 0; i < want.Length; i++) t.Now[i] = t.Now[i] * keep + want[i] * (1 - keep);
            }
            var rgb = t.Now.Select(v => (byte)Math.Max(0, Math.Min(255, v))).ToArray();
            if (t.Split)
            {
                if (now < t.CountUntil) for (int i = 0; i < n; i++) { rgb[i * 3] = (byte)(i == n - 1 ? 255 : 0); rgb[i * 3 + 1] = 0; rgb[i * 3 + 2] = (byte)(i < n - 1 ? 90 : 0); }
                // Without colours for a while (no network, an effect that hung) it may have left the stream mode.
                // Not when it says that it still takes it: after a start an effect can need longer than that for its first picture.
                if (now - t.SentAt > 10000 && !(t.Out == null && t.Taken)) { t.Client.EnterStream(); t.Steady = now; }
                t.Client.SendColors(t.Out = rgb, n); t.SentAt = now; return;
            }
            if (t.Last != null && Math.Abs(t.Last[0] - rgb[0]) + Math.Abs(t.Last[1] - rgb[1]) + Math.Abs(t.Last[2] - rgb[2]) < 4) return;
            t.Client.SetColor(rgb[0], rgb[1], rgb[2]);
            t.Last = rgb; t.LastPlain = now;
        }

        // ---- from one effect to the next ---------------------------------------------------
        // A new effect takes a moment to draw, and may begin with black. Until then the light keeps what it showed, and
        // then turns into the new one: a gap or a jump looks like a blink.

        private static void Changed(Target t, long now)
        {
            var show = !t.Look.On ? null : t.Look.Ambient ? "screen" : t.Look.Effect;
            if (t.Show == show) return;
            t.From = t.Show != null && show != null ? t.Now?.ToArray() : null;
            t.Show = show; t.FromAt = now; t.FadeAt = 0;
        }
        // Returns false while the old colours should stay.
        private static bool Blend(Target t, double[] want, long now)
        {
            Changed(t, now);
            if (t.From == null) return true;
            if (t.From.Length != want.Length) { t.From = null; return true; }
            if (t.FadeAt == 0)
            {
                if (want.Max() < 8 && t.From.Max() >= 8 && now - t.FromAt < 3000) return false;
                t.FadeAt = now;
            }
            double k = (now - t.FadeAt) / 600.0;
            if (k >= 1) { t.From = null; return true; }
            for (int i = 0; i < want.Length; i++) want[i] = t.From[i] * (1 - k) + want[i] * k;
            return true;
        }
        private static void Hold(Target t, long now)
        {
            if (!t.Split || t.Out == null) return;
            t.Client.SendColors(t.Out, t.Out.Length / 3); t.SentAt = now;
        }

        public const string ScriptMark = "html:";
        private IScreen Drawn(Target t) => _scripts?.Get(_scripts.For(t.Look.Effect.Substring(ScriptMark.Length), t.Id));

        // Lights on USB get every state from here, also a still colour and off.
        private void Keys(Target t, Config cfg, IScreen screen, double inset, long now)
        {
            var u = t.Usb; int n = u.X.Length; var look = t.Look;
            var want = new double[n * 3];
            bool script = look.Effect.StartsWith(ScriptMark);
            var from = !look.On ? null : script ? Drawn(t) : look.Ambient ? screen : null;
            if (!look.On || Same(want)) { }
            else if (script || look.Ambient)
            {
                if (from == null) { Changed(t, now); return; }
                var one = new byte[3]; var p = t.Place; double wide = 1 - 2 * inset;
                if (script) { inset = 0; wide = 1; }
                for (int i = 0; i < n; i++)
                {
                    double x = p[0] + (t.Flip ? 1 - u.X[i] : u.X[i]) * p[2], y = p[1] + u.Y[i] * p[3];
                    from.AverageRegion(inset + Math.Max(0, x - .01) * wide, Math.Max(0, y - .015), inset + Math.Min(1, x + .01) * wide, Math.Min(1, y + .015), one, 0);
                    want[i * 3] = one[0]; want[i * 3 + 1] = one[1]; want[i * 3 + 2] = one[2];
                }
            }
            else if (look.Effect != "") Effect(t, t.Flip ? u.X.Select(x => 1 - x).ToArray() : u.X, now / 1000.0, want);
            else
            {
                var c = look.Kelvin > 0 ? White(look.Kelvin) : Rgb(look.Color);
                for (int i = 0; i < n; i++) { want[i * 3] = c >> 16; want[i * 3 + 1] = c >> 8 & 255; want[i * 3 + 2] = c & 255; }
            }
            for (int i = 0; i < want.Length; i++) want[i] *= look.Brightness / 100.0;
            Tune(t, want);
            if (!Blend(t, want, now)) return;
            if (look.Ambient && look.On && t.Now != null) for (int i = 0; i < want.Length; i++) want[i] = t.Now[i] * cfg.Smoothing + want[i] * (1 - cfg.Smoothing);
            t.Now = want;
            var rgb = want.Select(v => (byte)Math.Max(0, Math.Min(255, v))).ToArray();
            if (t.Last != null && rgb.SequenceEqual(t.Last)) return;
            t.Last = rgb; u.Send(rgb);
        }
        // How much of its red, green and blue this light should show, to match the others.
        private static void Tune(Target t, double[] rgb)
        {
            if (t.Vivid != 100)
                for (int i = 0; i + 2 < rgb.Length; i += 3)
                {
                    double grey = .299 * rgb[i] + .587 * rgb[i + 1] + .114 * rgb[i + 2];
                    for (int k = i; k < i + 3; k++) rgb[k] = Math.Max(0, Math.Min(255, grey + (rgb[k] - grey) * t.Vivid / 100.0));
                }
            if (t.Gain != null) for (int i = 0; i < rgb.Length; i++) rgb[i] *= t.Gain[i % 3];
        }
        private static int White(int kelvin)
        {
            double k = kelvin / 100.0, r = k <= 66 ? 255 : 329.7 * Math.Pow(k - 60, -.1332), g = k <= 66 ? 99.47 * Math.Log(k) - 161.1 : 288.1 * Math.Pow(k - 60, -.0755), b = k >= 66 ? 255 : k <= 19 ? 0 : 138.5 * Math.Log(k - 10) - 305;
            int F(double v) => (int)Math.Max(0, Math.Min(255, v));
            return F(r) << 16 | F(g) << 8 | F(b);
        }

        private static void Picture(Target t, Config cfg, IScreen screen, double inset, int n, double[] outRgb, bool tune)
        {
            var one = new byte[3];
            double wide = 1 - 2 * inset, depth = cfg.SamplingDepth;
            for (int i = 0; i < n; i++)
            {
                double a = (double)(t.Flip ? n - 1 - i : i) / n, b = a + 1.0 / n;
                double x0 = a, x1 = b, y0 = 0, y1 = 1;
                // An effect fills the whole picture: a colour per segment comes from its middle, or the height would mix them into one.
                if (!tune && n > 1 && t.Area == "all") { y0 = .4; y1 = .6; }
                if (t.Area == "left" || t.Area == "right") { y0 = a; y1 = b; x0 = t.Area == "left" ? 0 : 1 - depth; x1 = x0 + depth; }
                else if (t.Area == "top") y1 = depth;
                else if (t.Area == "bottom") y0 = 1 - depth;
                if (t.Place != null)
                {
                    var p = t.Place; bool lying = p[2] >= p[3];
                    x0 = p[0] + (lying ? a * p[2] : 0); x1 = lying ? x0 + p[2] / n : p[0] + p[2]; y0 = p[1] + (lying ? 0 : a * p[3]); y1 = lying ? p[1] + p[3] : y0 + p[3] / n;
                }
                screen.AverageRegion(inset + x0 * wide, y0, inset + x1 * wide, y1, one, 0, tune ? cfg.Dominance : 0, true);
                if (!tune) { outRgb[i * 3] = one[0]; outRgb[i * 3 + 1] = one[1]; outRgb[i * 3 + 2] = one[2]; continue; }
                ColorFidelity.Transform(one[0], one[1], one[2], cfg.BlackThreshold, out var r, out var g, out var bl, cfg.GreenChroma, cfg.BlueChroma);
                outRgb[i * 3] = r; outRgb[i * 3 + 1] = g; outRgb[i * 3 + 2] = bl;
            }
        }

        private static void Effect(Target t, double[] spots, double time, double[] outRgb)
        {
            int n = spots.Length;
            var p = t.Look.Palette;
            if (p == null || p.Count == 0) p = t.Look.Effect == "candle" ? new List<string> { "#FF8A2B" } : new List<string> { "#FF3B30", "#FFB000", "#34C759", "#25B7EF", "#AA89EF" };
            double pace = 0.03 + t.Look.Speed / 100.0 * 0.6; // colours per second
            double at = time * pace;
            for (int i = 0; i < n; i++)
            {
                double level = 1, where = at;
                switch (t.Look.Effect)
                {
                    case "wave": where = at + spots[i] * Math.Max(1, p.Count - 1); break;
                    case "breathe": where = Math.Floor(at); level = .08 + .92 * Math.Pow(Math.Sin(Math.PI * (at - where)), 2); break;
                    case "candle":
                        if (i == 0)
                        {
                            if (Math.Abs(t.FlameTo - t.Flame) < .03) t.FlameTo = .45 + .55 * t.Dice.NextDouble();
                            t.Flame += (t.FlameTo - t.Flame) * Math.Min(1, .08 + t.Look.Speed / 250.0);
                        }
                        level = t.Flame; where = 0; break;
                }
                int k = (int)Math.Floor(where);
                double mix = where - k;
                int a = Rgb(p[k % p.Count]), b = Rgb(p[(k + 1) % p.Count]);
                if (t.Look.Effect == "breathe" || t.Look.Effect == "candle") mix = 0;
                for (int c = 0; c < 3; c++) { int s = 16 - 8 * c; outRgb[i * 3 + c] = ((a >> s & 255) * (1 - mix) + (b >> s & 255) * mix) * level; }
            }
        }
        private static int Rgb(string hex) => Convert.ToInt32(hex.Substring(1), 16);

        public void Dispose()
        {
            Thread w;
            lock (_gate) { _stop = true; w = _worker; foreach (var t in _targets.Values) try { if (t.Usb == null) t.Client.Dispose(); else Leave(t); } catch { } _targets.Clear(); } // a lamp keeps the last colours, and goes on from there when Luma has updated itself
            w?.Join(1000);
        }
    }

    // Stands in for the screen in --hub tests: left half red, right half blue.
    internal sealed class TestScreen : IScreen
    {
        private readonly string _grey; // while this file exists the screen has no colours
        public TestScreen(string grey = null) { _grey = grey; }
        public void Capture() { }
        public double HorizontalInset(int mode) => 0;
        public void AverageRegion(double x0, double y0, double x1, double y1, byte[] rgb, int off, double dominance = 0, bool adaptive = false)
        { if (_grey != null && System.IO.File.Exists(_grey)) { rgb[off] = 92; rgb[off + 1] = 90; rgb[off + 2] = 95; return; }
          bool left = (x0 + x1) / 2 < .5; rgb[off] = (byte)(left ? 255 : 0); rgb[off + 1] = 0; rgb[off + 2] = (byte)(left ? 0 : 255); }
        public void Dispose() { }
    }
}

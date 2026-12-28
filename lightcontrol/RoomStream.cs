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

    // Moving light for every Govee light except the one TrayApp already streams to: DreamView (the
    // light follows its part of the screen) and effects made here from a few colours.
    // Lights that take DreamView packets get one colour per segment. For the rest the same picture is
    // averaged to one colour and sent with the documented colorwc command, a few times a second.
    internal sealed class RoomStream : IDisposable
    {
        public static readonly string[] Effects = { "breathe", "cycle", "wave", "candle" };
        public static readonly string[] Areas = { "all", "left", "right", "top", "bottom" };
        private const int Segments = 10, PlainEveryMs = 120;

        private sealed class Target
        {
            public GoveeClient Client;
            public string Ip, Area;
            public bool Split, Flip;
            public LightLook Look;
            public int Sent = -1;            // brightness last sent
            public long Started, LastPlain = -1000;
            public int Armed;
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
        private Thread _worker;
        private bool _stop;

        public RoomStream(Func<Config> cfg, Func<Config, IScreen> open, int port = 4003) { _cfg = cfg; _open = open; _port = port; }

        public bool Has(string id) { lock (_gate) return _targets.ContainsKey(id); }

        public void Set(LightDevice d, LightLook look)
        {
            lock (_gate)
            {
                if (_targets.TryGetValue(d.Id, out var t) && (t.Ip != d.Ip || t.Split != d.Split)) { Leave(t); _targets.Remove(d.Id); t = null; }
                if (t == null) _targets[d.Id] = t = new Target { Ip = d.Ip, Client = new GoveeClient(d.Ip, false, _port), Started = _clock.ElapsedMilliseconds };
                t.Area = d.Area; t.Split = d.Split; t.Flip = d.Flip; t.Look = look;
                if (_worker == null) { _worker = new Thread(Run) { IsBackground = true, Name = "room-stream" }; _worker.Start(); }
            }
        }

        public void Remove(string id)
        {
            lock (_gate) if (_targets.TryGetValue(id, out var t)) { _targets.Remove(id); Leave(t); }
        }

        private static void Leave(Target t) { if (t.Split) t.Client.Deactivate(); t.Client.Dispose(); }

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
                    bool follow;
                    lock (_gate)
                    {
                        if (_stop || _targets.Count == 0) { _worker = null; return; }
                        follow = _targets.Values.Any(t => t.Look.Ambient);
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
                            catch (Exception ex) { if (start - t.Started < 5000) Log.Write("Light stream: " + ex.Message); }
                    int wait = Math.Max(1000 / Math.Max(1, Math.Min(cfg.Fps, 40)) - (int)(_clock.ElapsedMilliseconds - start), 1);
                    Thread.Sleep(wait);
                }
            }
            finally { screen?.Dispose(); }
        }

        private void Frame(Target t, Config cfg, IScreen screen, double inset, long now)
        {
            long age = now - t.Started;
            // Commands sent while a light is still switching on get lost, so say it again shortly after.
            if (t.Armed < 3 && age >= t.Armed * 1500)
            {
                t.Client.Power(true);
                t.Client.SetBrightness(t.Look.Brightness);
                if (t.Split) t.Client.EnterStream();
                t.Sent = t.Look.Brightness; t.Armed++; t.Last = null;
            }
            if (t.Sent != t.Look.Brightness) { t.Client.SetBrightness(t.Look.Brightness); t.Sent = t.Look.Brightness; }
            if (!t.Split && now - t.LastPlain < PlainEveryMs) return;

            int n = t.Split ? Segments : 1;
            var want = new double[n * 3];
            if (!t.Look.Ambient) Effect(t, n, now / 1000.0, want);
            else if (screen == null) return;
            else Picture(t, cfg, screen, inset, n, want);

            if (t.Now == null || t.Now.Length != want.Length) t.Now = want;
            else
            {
                double keep = t.Look.Ambient ? cfg.Smoothing * (t.Split ? 1 : .5) : 0;
                for (int i = 0; i < want.Length; i++) t.Now[i] = t.Now[i] * keep + want[i] * (1 - keep);
            }
            var rgb = t.Now.Select(v => (byte)Math.Max(0, Math.Min(255, v))).ToArray();
            if (t.Split) { t.Client.SendColors(rgb, n); return; }
            if (t.Last != null && Math.Abs(t.Last[0] - rgb[0]) + Math.Abs(t.Last[1] - rgb[1]) + Math.Abs(t.Last[2] - rgb[2]) < 4) return;
            t.Client.SetColor(rgb[0], rgb[1], rgb[2]);
            t.Last = rgb; t.LastPlain = now;
        }

        private static void Picture(Target t, Config cfg, IScreen screen, double inset, int n, double[] outRgb)
        {
            var one = new byte[3];
            double wide = 1 - 2 * inset, depth = cfg.SamplingDepth;
            for (int i = 0; i < n; i++)
            {
                double a = (double)(t.Flip ? n - 1 - i : i) / n, b = a + 1.0 / n;
                double x0 = a, x1 = b, y0 = 0, y1 = 1;
                if (t.Area == "left" || t.Area == "right") { y0 = a; y1 = b; x0 = t.Area == "left" ? 0 : 1 - depth; x1 = x0 + depth; }
                else if (t.Area == "top") y1 = depth;
                else if (t.Area == "bottom") y0 = 1 - depth;
                screen.AverageRegion(inset + x0 * wide, y0, inset + x1 * wide, y1, one, 0, cfg.Dominance, true);
                ColorFidelity.Transform(one[0], one[1], one[2], cfg.BlackThreshold, out var r, out var g, out var bl, cfg.GreenChroma, cfg.BlueChroma);
                outRgb[i * 3] = r; outRgb[i * 3 + 1] = g; outRgb[i * 3 + 2] = bl;
            }
        }

        private static void Effect(Target t, int n, double time, double[] outRgb)
        {
            var p = t.Look.Palette;
            if (p == null || p.Count == 0) p = t.Look.Effect == "candle" ? new List<string> { "#FF8A2B" } : new List<string> { "#FF3B30", "#FFB000", "#34C759", "#25B7EF", "#AA89EF" };
            double pace = 0.03 + t.Look.Speed / 100.0 * 0.6; // colours per second
            double at = time * pace;
            for (int i = 0; i < n; i++)
            {
                double level = 1, where = at;
                switch (t.Look.Effect)
                {
                    case "wave": where = at + (double)(t.Flip ? n - 1 - i : i) / n * Math.Max(1, p.Count - 1); break;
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
            lock (_gate) { _stop = true; w = _worker; foreach (var t in _targets.Values) try { Leave(t); } catch { } _targets.Clear(); }
            w?.Join(1000);
        }
    }

    // Stands in for the screen in --hub tests: left half red, right half blue.
    internal sealed class TestScreen : IScreen
    {
        public void Capture() { }
        public double HorizontalInset(int mode) => 0;
        public void AverageRegion(double x0, double y0, double x1, double y1, byte[] rgb, int off, double dominance = 0, bool adaptive = false)
        { bool left = (x0 + x1) / 2 < .5; rgb[off] = (byte)(left ? 255 : 0); rgb[off + 1] = 0; rgb[off + 2] = (byte)(left ? 0 : 255); }
        public void Dispose() { }
    }
}

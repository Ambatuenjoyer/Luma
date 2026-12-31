using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;

namespace GoveeDreamView
{
    // A GIF turned into pictures for the keyboard's screen: 128x40 dots, each on or off. A byte is eight dots
    // below each other, lowest bit on top; 128 of them make a row, five rows the screen.
    internal sealed class OledGif
    {
        public const int W = 128, H = 40;
        private const int MaxFrames = 1000;
        public readonly List<byte[]> Frames = new List<byte[]>();
        public readonly List<int> Ends = new List<int>(); // when each picture ends, in ms from the start
        public int Length => Ends[Ends.Count - 1];

        // Greys become a fixed pattern of dots, so what stands still in the GIF does not flicker.
        private static readonly int[] Pattern = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

        // fill: the GIF covers the screen and loses its edges. Otherwise all of it shows, with black beside it.
        public OledGif(Stream file, bool fill)
        {
            using (var gif = Image.FromStream(file))
            using (var small = new Bitmap(W, H, PixelFormat.Format32bppArgb))
            using (var g = Graphics.FromImage(small))
            using (var edge = new ImageAttributes())
            {
                int count = 1; byte[] delays = null;
                if (gif.FrameDimensionsList.Contains(FrameDimension.Time.Guid))
                {
                    count = Math.Min(MaxFrames, gif.GetFrameCount(FrameDimension.Time));
                    if (count > 1 && gif.PropertyIdList.Contains(0x5100)) delays = gif.GetPropertyItem(0x5100).Value;
                }
                double across = (double)W / gif.Width, down = (double)H / gif.Height;
                double scale = fill ? Math.Max(across, down) : Math.Min(across, down);
                int w = Math.Max(1, (int)Math.Round(gif.Width * scale)), h = Math.Max(1, (int)Math.Round(gif.Height * scale));
                var place = new Rectangle((W - w) / 2, (H - h) / 2, w, h);
                // A GIF made for this screen keeps its exact dots.
                g.InterpolationMode = scale == 1 ? InterpolationMode.NearestNeighbor : InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.Half;
                edge.SetWrapMode(WrapMode.TileFlipXY); // or the outermost dots would fade to black
                int at = 0;
                for (int i = 0; i < count; i++)
                {
                    if (count > 1) gif.SelectActiveFrame(FrameDimension.Time, i);
                    g.Clear(Color.Black);
                    g.DrawImage(gif, place, 0, 0, gif.Width, gif.Height, GraphicsUnit.Pixel, edge);
                    Frames.Add(Pack(small));
                    int ms = delays != null && delays.Length >= i * 4 + 4 ? BitConverter.ToInt32(delays, i * 4) * 10 : 100;
                    at += ms < 20 ? 100 : Math.Min(ms, 60000); // no time given means 100 ms, as in browsers
                    Ends.Add(at);
                }
            }
        }

        private static byte[] Pack(Bitmap picture)
        {
            var data = picture.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var dots = new byte[W * H * 4];
            try { for (int y = 0; y < H; y++) Marshal.Copy(data.Scan0 + y * data.Stride, dots, y * W * 4, W * 4); }
            finally { picture.UnlockBits(data); }
            var r = new byte[W * H / 8];
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                {
                    int p = (y * W + x) * 4, light = (dots[p] * 29 + dots[p + 1] * 150 + dots[p + 2] * 77) >> 8;
                    if (light > Pattern[y % 4 * 4 + x % 4] * 16 + 7) r[y / 8 * W + x] |= (byte)(1 << y % 8);
                }
            return r;
        }

        public int At(long ms)
        {
            int i = Ends.BinarySearch((int)(ms % Length));
            return i < 0 ? ~i : i + 1; // a picture ends just before the next one starts
        }
    }

    // Plays a GIF on the screen of a SteelSeries Apex Pro TKL, third generation, by cable. The keyboard keeps its
    // lighting: that goes through UsbLights. When it is unplugged, the GIF goes on once it is back.
    internal sealed class OledScreen : IDisposable
    {
        private const int Shortest = 50;           // ms between two pictures; a faster GIF leaves some out
        public const string Keyboard = "usb:apex"; // the light this screen belongs to, see UsbLights
        public static string OwnGif => Path.Combine(Config.DataDirectory, "oled.gif");

        // The GIF is only offered in nightly builds. A copy built by hand has no version.json and offers it too.
        public static readonly bool Offered = !Channel("main");
        private static bool Channel(string name)
        {
            try
            {
                var file = Path.Combine(AppContext.BaseDirectory, "..", "version.json");
                return File.Exists(file) && new System.Web.Script.Serialization.JavaScriptSerializer().Deserialize<Dictionary<string, object>>(File.ReadAllText(file).TrimStart('\uFEFF')).TryGetValue("channel", out var c) && c as string == name;
            }
            catch (Exception ex) { Log.Write("version.json: " + ex.Message); return false; }
        }

        private readonly object _gate = new object();
        private readonly AutoResetEvent _wake = new AutoResetEvent(false);
        private Thread _worker;
        private OledGif _gif;
        private bool _asleep, _stop;
        private volatile string _status = "off";
        public string Status => _status;

        // The chosen GIF, or the one that comes with Luma while there is none.
        public static OledGif Load(bool fill)
        {
            if (File.Exists(OwnGif))
                try { using (var f = File.OpenRead(OwnGif)) return new OledGif(f, fill); }
                catch (Exception ex) { Log.Write("Keyboard screen: " + OwnGif + ": " + ex.Message); }
            using (var f = typeof(OledScreen).Assembly.GetManifestResourceStream("oled.gif")) return new OledGif(f, fill);
        }

        public void Play(OledGif gif)
        {
            lock (_gate)
            {
                _gif = gif;
                if (_worker == null && gif != null) { _worker = new Thread(Run) { IsBackground = true, Name = "oled" }; _worker.Start(); }
            }
            _wake.Set();
        }

        // Dark while the monitors are, which also spares the screen.
        public void Sleep(bool on) { lock (_gate) _asleep = on; _wake.Set(); }

        private void Run()
        {
            Hid dev = null; OledGif playing = null; int shown = -1; long sent = 0, retry = 0;
            var clock = Stopwatch.StartNew(); long start = 0;
            while (true)
            {
                OledGif gif; bool stop;
                lock (_gate) { gif = _asleep || _stop ? null : _gif; stop = _stop; }
                int wait = 3000;
                try
                {
                    if (gif != playing) { playing = gif; shown = -1; start = clock.ElapsedMilliseconds; retry = 0; }
                    if (gif == null)
                    {
                        if (dev != null) { Write(dev, new byte[OledGif.W * OledGif.H / 8]); dev.Dispose(); dev = null; }
                        _status = "off";
                        if (stop) return;
                        wait = Timeout.Infinite;
                    }
                    else if (dev != null || clock.ElapsedMilliseconds >= retry)
                    {
                        if (dev == null)
                        {
                            var path = Hid.Find(0x1038, 0x1642, 1);
                            dev = path == null ? null : Hid.Open(path);
                            shown = -1;
                            if (dev == null) { _status = path == null ? "keyboard not found" : "keyboard cannot be opened"; retry = clock.ElapsedMilliseconds + 3000; }
                        }
                        if (dev != null)
                        {
                            long now = clock.ElapsedMilliseconds - start;
                            int i = gif.At(now);
                            // A picture that stays is repeated now and then, so a keyboard that lost it catches up.
                            if (i != shown || clock.ElapsedMilliseconds - sent >= 2000)
                            {
                                if (!Write(dev, gif.Frames[i])) throw new IOException("write refused, error " + Marshal.GetLastWin32Error());
                                if (_status != "playing") Log.Write("Keyboard screen: playing");
                                _status = "playing"; shown = i; sent = clock.ElapsedMilliseconds;
                            }
                            wait = Math.Max(Shortest, Math.Min(2000, (int)(gif.Ends[i] - now % gif.Length)));
                        }
                    }
                    else wait = (int)Math.Max(1, retry - clock.ElapsedMilliseconds);
                }
                catch (Exception ex)
                {
                    Log.Write("Keyboard screen: " + ex.Message);
                    _status = "keyboard not found";
                    dev?.Dispose(); dev = null; retry = clock.ElapsedMilliseconds + 3000;
                    if (stop) return;
                }
                _wake.WaitOne(wait);
            }
        }

        // Report 0x38 0x83, two zeros, then the picture. Learned from the settings and behaviour of OmniLED, which drove
        // this keyboard before. None of its code is used here.
        private static bool Write(Hid dev, byte[] picture)
        {
            var r = new byte[5 + picture.Length];
            r[1] = 0x38; r[2] = 0x83;
            Buffer.BlockCopy(picture, 0, r, 5, picture.Length);
            return dev.Feature(r, r.Length);
        }

        public void Dispose() { lock (_gate) _stop = true; _wake.Set(); _worker?.Join(1500); }

        // For tests: --oled GIF OUT [fill] writes the end times on one line, then every picture's bytes in hex on its own.
        public static void Dump(string gif, string to, bool fill)
        {
            OledGif g;
            if (gif == "-") g = Load(fill); else using (var f = File.OpenRead(gif)) g = new OledGif(f, fill);
            File.WriteAllLines(to, new[] { string.Join(" ", g.Ends) }.Concat(g.Frames.Select(b => BitConverter.ToString(b).Replace("-", ""))));
        }
    }
}

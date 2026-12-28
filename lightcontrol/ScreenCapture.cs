using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace GoveeDreamView
{
    // DXGI Desktop Duplication capture; no GDI fallback.
    internal sealed class ScreenCapture : IScreen
    {
        private readonly int _w, _h;
        private readonly byte[] _bits;
        private readonly DxgiCapture _dxgi;
        private readonly double _aspect;
        private readonly System.Diagnostics.Stopwatch _clock = System.Diagnostics.Stopwatch.StartNew();
        private int _lastMode = -1;
        private PillarboxDetector _activeDetector = new PillarboxDetector();
        // Windows lets a program duplicate a display once, so everything that follows the screen shares one capture.
        private static readonly object OpenGate = new object();
        private static readonly System.Collections.Generic.Dictionary<string, ScreenCapture> Shared = new System.Collections.Generic.Dictionary<string, ScreenCapture>();
        private readonly object _sync = new object();
        private string _key;
        private int _users;
        private long _last = -100;
        public static ScreenCapture Open(int monitorIndex, double hdrWhiteNits)
        {
            lock (OpenGate)
            {
                var key = MonitorBounds(monitorIndex) + "|" + hdrWhiteNits;
                if (!Shared.TryGetValue(key, out var c)) Shared[key] = c = new ScreenCapture(monitorIndex, hdrWhiteNits: hdrWhiteNits) { _key = key };
                c._users++;
                return c;
            }
        }
        public double HorizontalInset(int mode)
        {
            lock (_sync) return Inset(mode);
        }
        private double Inset(int mode)
        {
            if (mode != _lastMode) { _activeDetector = new PillarboxDetector(); _lastMode = mode; }
            if (mode == 0) return _activeDetector.Update(_bits, _w, _h, _clock.ElapsedMilliseconds);
            if (mode == 32) return 0;
            return Math.Max(0, (1 - (mode / 9.0) / _aspect) / 2);
        }
        private ScreenCapture(int monitorIndex, int gridW = 0, int gridH = 36, double hdrWhiteNits = 203)
        {
            var bounds = MonitorBounds(monitorIndex);
            _aspect = (double)bounds.Width / bounds.Height;
            _h = gridH;
            _w = gridW > 0 ? gridW : Clamp((int)Math.Round(gridH * (double)bounds.Width / bounds.Height), 16, 256);
            _bits = new byte[_w * _h * 4];
            _dxgi = new DxgiCapture(bounds, hdrWhiteNits);
        }
        public void Capture()
        {
            lock (_sync)
            {
                if (_clock.ElapsedMilliseconds - _last < 8) return; // The other user just did.
                _dxgi.Capture(_bits, _w, _h);
                _last = _clock.ElapsedMilliseconds;
            }
        }

        // Averages the grid cells inside the normalised rectangle [x0,y0)-(x1,y1) (0..1)
        // and writes R,G,B into rgb[off..off+2].
        public void AverageRegion(double x0, double y0, double x1, double y1, byte[] rgb, int off, double dominance = 0, bool adaptive = false)
        {
            int gx0 = Clamp((int)(x0 * _w), 0, _w - 1);
            int gy0 = Clamp((int)(y0 * _h), 0, _h - 1);
            int gx1 = Clamp((int)Math.Ceiling(x1 * _w), gx0 + 1, _w);
            int gy1 = Clamp((int)Math.Ceiling(y1 * _h), gy0 + 1, _h);

            long r = 0, g = 0, b = 0;
            int count = 0;
            var weights = new double[13];
            var rr = new double[13]; var gg = new double[13]; var bb = new double[13];
            for (int gy = gy0; gy < gy1; gy++)
            {
                for (int gx = gx0; gx < gx1; gx++)
                {
                    int i = (gy * _w + gx) * 4;
                    b += _bits[i];
                    g += _bits[i + 1];
                    r += _bits[i + 2];
                    count++;
                    if (dominance > 0)
                    {
                        double R = _bits[i + 2], G = _bits[i + 1], B = _bits[i];
                        double max = Math.Max(R, Math.Max(G, B)), min = Math.Min(R, Math.Min(G, B));
                        double delta = max - min;
                        int bin = 12;
                        if (delta > 12 && delta / Math.Max(1, max) > 0.15)
                        {
                            double hue = max == R ? (G - B) / delta : max == G ? 2 + (B - R) / delta : 4 + (R - G) / delta;
                            bin = ((int)Math.Floor((hue + 6) * 2)) % 12;
                        }
                        double w = adaptive ? 1.0 : 0.1 + max / 255.0 + delta / 255.0;
                        weights[bin] += w; rr[bin] += R*w; gg[bin] += G*w; bb[bin] += B*w;
                    }
                }
            }
            int best = 0;
            for (int j = 1; j < weights.Length; j++) if (weights[j] > weights[best]) best = j;
            double mix = weights[best] > 0 ? dominance : 0;
            if (adaptive) mix *= Math.Max(0, Math.Min(1, (weights[best]/count - 0.25)/0.55));
            double wbest = Math.Max(0.0001, weights[best]);
            double red = (1-mix)*r/count + mix*rr[best]/wbest;
            double green = (1-mix)*g/count + mix*gg[best]/wbest;
            double blue = (1-mix)*b/count + mix*bb[best]/wbest;
            if (adaptive) {
                double target = (0.2126*r + 0.7152*g + 0.0722*b)/count;
                double actual = 0.2126*red + 0.7152*green + 0.0722*blue;
                double scale = actual > 0 ? Math.Min(1, target/actual) : 1;
                red *= scale; green *= scale; blue *= scale;
            }
            rgb[off] = (byte)red; rgb[off+1] = (byte)green; rgb[off+2] = (byte)blue;
        }

        private static int Clamp(int v, int lo, int hi) => v < lo ? lo : (v > hi ? hi : v);

        private static Rectangle MonitorBounds(int index)
        {
            var screens = Screen.AllScreens;
            if (index < 0 || index >= screens.Length) return Screen.PrimaryScreen.Bounds;
            return screens[index].Bounds;
        }

        public void Dispose()
        {
            lock (OpenGate)
            {
                if (--_users > 0) return;
                if (_key != null) Shared.Remove(_key);
                lock (_sync) _dxgi.Dispose();
            }
        }
    }
}

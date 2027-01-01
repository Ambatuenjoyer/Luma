using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace GoveeDreamView
{
    // One light this PC drives itself over USB. X and Y say where each LED sits on the device, 0 to 1.
    // The report layouts are facts about the hardware, learned from rivalcfg (Rival 5) and from the
    // descriptions in OpenRGB (Apex, Aura). No code of either is used here.
    internal abstract class UsbLight : IDisposable
    {
        public string Id, Name, Icon;
        public double[] X, Y;
        public double[] Place = { 0, 0, 1, 1 };   // default spot on the room picture: x, y, width, height
        public virtual bool Present => _present;
        public string Busy { get; internal set; } // another program that drives the same LEDs, or null

        private readonly object _gate = new object();
        private readonly AutoResetEvent _wake = new AutoResetEvent(false);
        private Thread _worker;
        private byte[] _next;
        private bool _stop, _leave;
        protected volatile bool _present;
        private volatile bool _reset, _again;
        internal byte[] Last;                      // what was sent last, for the tests

        // Latest frame wins. A stalled device only holds up its own thread.
        public void Send(byte[] rgb)
        {
            lock (_gate)
            {
                if (_stop) return;
                _next = rgb; _leave = false;
                if (_worker == null) { _worker = new Thread(Run) { IsBackground = true, Name = "usb-" + Id }; _worker.Start(); }
            }
            _wake.Set();
        }
        public void Release() { lock (_gate) { _next = null; _leave = true; } _wake.Set(); }
        public void Reset() { _reset = true; _wake.Set(); } // after sleep the device has forgotten everything

        protected void Again() { _again = true; _wake.Set(); } // the same colours once more, now

        private void Run()
        {
            bool open = false; long retry = 0; byte[] frame = null;
            var clock = Stopwatch.StartNew(); long sent = -10000;
            while (true)
            {
                _wake.WaitOne(1000);
                bool leave;
                lock (_gate) { if (_next != null) { frame = _next; _next = null; sent = -10000; } leave = _leave; if (_stop) leave = true; }
                try
                {
                    if (_reset) { _reset = false; if (open) Close(); open = false; retry = 0; sent = -10000; }
                    if (leave) { if (open && Busy == null) GiveBack(); if (open) Close(); open = false; frame = null; lock (_gate) { if (_stop) return; } continue; }
                    if (Busy != null) { if (open) Close(); open = false; sent = -10000; continue; }
                    if (frame == null) continue;
                    if (!open)
                    {
                        if (clock.ElapsedMilliseconds < retry) continue;
                        open = Open();
                        if (!open) { retry = clock.ElapsedMilliseconds + 3000; continue; }
                        sent = -10000;
                    }
                    if (_again) { _again = false; sent = -10000; }
                    // A still picture is repeated now and then, so a device that lost it catches up.
                    if (clock.ElapsedMilliseconds - sent < 2000) continue;
                    if (!Write(frame)) throw new InvalidOperationException("write refused, error " + Marshal.GetLastWin32Error());
                    Last = frame; sent = clock.ElapsedMilliseconds;
                }
                catch (Exception ex)
                {
                    Log.Write(Name + ": " + ex.Message);
                    try { Close(); } catch { }
                    open = false; retry = clock.ElapsedMilliseconds + 3000;
                }
            }
        }
        internal abstract bool Look();             // is it plugged in? Sends nothing.
        internal void Refresh() => _present = Look();
        protected abstract bool Open();
        protected abstract bool Write(byte[] rgb);
        protected abstract void GiveBack();        // the device's own lighting returns
        protected abstract void Close();
        public void Dispose() { lock (_gate) _stop = true; _wake.Set(); _worker?.Join(1500); }

        protected static double[] Even(int n) => Enumerable.Range(0, n).Select(i => (i + .5) / n).ToArray();
        protected static double[] Same(int n, double v) => Enumerable.Repeat(v, n).ToArray();
    }

    internal abstract class HidLight : UsbLight
    {
        protected Hid Dev;
        protected ushort Vid, Pid; protected int Interface;
        internal override bool Look() => Hid.Find(Vid, Pid, Interface) != null;
        protected override bool Open()
        {
            var path = Hid.Find(Vid, Pid, Interface);
            _present = path != null;
            if (path == null) return false;
            Dev = Hid.Open(path);
            if (Dev == null) { Log.Write(Name + ": cannot be opened, error " + Marshal.GetLastWin32Error()); return false; }
            Start();
            return true;
        }
        protected virtual void Start() { }
        protected override void Close() { Dev?.Dispose(); Dev = null; }
    }

    // SteelSeries Apex Pro TKL, third generation, by cable. One feature report carries every key as
    // (HID key code, r, g, b).
    internal sealed class ApexPro : HidLight
    {
        private static readonly byte[] Keys; private static readonly double[] Xs, Ys;
        static ApexPro()
        {
            var keys = new List<byte>(); var x = new List<double>(); var y = new List<double>();
            const double wide = 18.25;             // key widths across a tenkeyless board
            void Row(int row, double at, params int[] items) // key code, width in quarters; code 0 = gap
            {
                for (int i = 0; i < items.Length; i += 2)
                {
                    double w = items[i + 1] / 4.0;
                    if (items[i] != 0) { keys.Add((byte)items[i]); x.Add((at + w / 2) / wide); y.Add((row + .5) / 6); }
                    at += w;
                }
            }
            Row(0, 0, 0x29, 4, 0, 4, 0x3A, 4, 0x3B, 4, 0x3C, 4, 0x3D, 4, 0, 2, 0x3E, 4, 0x3F, 4, 0x40, 4, 0x41, 4, 0, 2, 0x42, 4, 0x43, 4, 0x44, 4, 0x45, 4, 0, 1, 0x46, 4, 0x47, 4, 0x48, 4);
            Row(1, 0, 0x35, 4, 0x1E, 4, 0x1F, 4, 0x20, 4, 0x21, 4, 0x22, 4, 0x23, 4, 0x24, 4, 0x25, 4, 0x26, 4, 0x27, 4, 0x2D, 4, 0x2E, 4, 0x2A, 8, 0, 1, 0x49, 4, 0x4A, 4, 0x4B, 4);
            Row(2, 0, 0x2B, 6, 0x14, 4, 0x1A, 4, 0x08, 4, 0x15, 4, 0x17, 4, 0x1C, 4, 0x18, 4, 0x0C, 4, 0x12, 4, 0x13, 4, 0x2F, 4, 0x30, 4, 0x31, 6, 0, 1, 0x4C, 4, 0x4D, 4, 0x4E, 4);
            Row(3, 0, 0x39, 7, 0x04, 4, 0x16, 4, 0x07, 4, 0x09, 4, 0x0A, 4, 0x0B, 4, 0x0D, 4, 0x0E, 4, 0x0F, 4, 0x33, 4, 0x34, 4, 0x32, 4, 0x28, 5);
            Row(4, 0, 0xE1, 5, 0x64, 4, 0x1D, 4, 0x1B, 4, 0x06, 4, 0x19, 4, 0x05, 4, 0x11, 4, 0x10, 4, 0x36, 4, 0x37, 4, 0x38, 4, 0xE5, 11, 0, 5, 0x52, 4);
            Row(5, 0, 0xE0, 5, 0xE3, 5, 0xE2, 5, 0x2C, 25, 0xE6, 5, 0xE7, 5, 0xF0, 5, 0xE4, 5, 0, 1, 0x50, 4, 0x51, 4, 0x4F, 4);
            Keys = keys.ToArray(); Xs = x.ToArray(); Ys = y.ToArray();
        }
        public ApexPro()
        {
            Id = "usb:apex"; Name = "Apex Pro TKL"; Icon = "desk"; Vid = 0x1038; Pid = 0x1642; Interface = 1;
            X = Xs; Y = Ys; Place = new[] { .3, .72, .34, .22 };
        }
        protected override void Start() { if (!Dev.Feature(new byte[] { 0, 0x4B }, 65)) Log.Write(Name + ": first report refused, error " + Marshal.GetLastWin32Error()); }
        protected override bool Write(byte[] rgb)
        {
            var r = new byte[643];
            r[1] = 0x40; r[2] = (byte)Keys.Length;
            for (int i = 0; i < Keys.Length; i++) { r[3 + i * 4] = Keys[i]; Buffer.BlockCopy(rgb, i * 3, r, 4 + i * 4, 3); }
            return Dev.Feature(r, r.Length);
        }
        protected override void GiveBack() => Dev.Output(new byte[] { 0, 0x41 });
    }

    // SteelSeries Rival 5: ten LEDs. Report 0x21, a bit per LED, then their colours.
    internal sealed class Rival5 : HidLight
    {
        public const string Key = "usb:rival5";
        public Rival5()
        {
            Id = Key; Name = "Rival 5"; Icon = "bulb"; Vid = 0x1038; Pid = 0x183C; Interface = 0;
            // Wheel, then the strips in pairs from the front to the back, then the logo.
            X = new[] { .5, .1, .9, .08, .92, .1, .9, .2, .8, .5 };
            Y = new[] { .15, .25, .25, .45, .45, .65, .65, .85, .85, .8 };
            Place = new[] { .68, .74, .07, .18 };
        }
        protected override bool Write(byte[] rgb)
        {
            var r = new byte[34]; r[1] = 0x21; r[2] = 0xFF; r[3] = 0x03;
            Buffer.BlockCopy(rgb, 0, r, 4, 30);
            return Dev.Output(r);
        }
        protected override void GiveBack() => Dev.Output(new byte[] { 0, 0x22, 0xFF, 0x03 }); // its own rainbow
    }

    // ASUS Aura USB controller on the mainboard: the board's own LEDs, then the addressable headers.
    // How many LEDs hang on a header cannot be asked: the person can say it, and a usual fan is assumed until then.
    internal sealed class AuraBoard : HidLight
    {
        public const string Key = "usb:aura";
        public const int MaxHeaders = 3, MaxLeds = 120, MaxFan = 60, UsualFan = 16;
        private const int MaxBoard = 16;
        private int _board; private volatile int _headers;
        private volatile int[] _send = new int[MaxHeaders];
        public int Headers => _headers;            // 0 until the controller has described itself
        public AuraBoard()
        {
            Id = Key; Name = "Mainboard"; Icon = "strip"; Vid = 0x0B05; Pid = 0x1939; Interface = 2;
            Fit(new int[0]);
            Place = new[] { 0.0, 0, 1, 1 };        // a fan has few LEDs: on a corner of the picture they would all look the same
        }
        // What hangs on each header: the LEDs of one fan, or those of a strip as a negative number.
        // Every fan is a ring that shows the whole picture, so it does not matter how many are chained.
        public void Fit(int[] what)
        {
            var x = Same(MaxBoard, .5).ToList(); var y = Even(MaxBoard).ToList(); var send = new int[MaxHeaders];
            for (int h = 0; h < MaxHeaders; h++)
            {
                int n = h < what.Length && what[h] != 0 ? what[h] : UsualFan, one = Math.Min(MaxLeds, Math.Abs(n));
                send[h] = n < 0 ? one : Math.Min(MaxLeds, Math.Max(80, one * 4)); // more than four fans on a header is rare, and every report takes time
                for (int i = 0; i < MaxLeds; i++)
                {
                    double turn = 2 * Math.PI * (i % one) / one;
                    x.Add(n < 0 ? Math.Min(1, (i + .5) / one) : .5 + .45 * Math.Sin(turn));
                    y.Add(n < 0 ? (h + .5) / MaxHeaders : .5 - .45 * Math.Cos(turn));
                }
            }
            X = x.ToArray(); Y = y.ToArray(); _send = send; _what = what;
        }
        private volatile int[] _what; private long _count; private readonly Stopwatch _clock = Stopwatch.StartNew();

        // For a minute the counted LEDs are blue, the last of them red and all others dark. Nobody can see on a
        // ring which LED is the last one, but dark LEDs or a missing red one are plain to see.
        public bool Count()
        {
            if (_headers == 0) return false;       // Luma does not light it now
            Interlocked.Exchange(ref _count, _clock.ElapsedMilliseconds + 60000); Again();
            return true;
        }
        internal static byte[] Counted(byte[] rgb, int[] what)
        {
            rgb = (byte[])rgb.Clone();
            for (int h = 0; h < MaxHeaders; h++)
                for (int i = 0, n = Math.Abs(h < what.Length && what[h] != 0 ? what[h] : UsualFan); i < MaxLeds; i++)
                {
                    int at = (MaxBoard + h * MaxLeds + i) * 3;
                    rgb[at] = (byte)(i == n - 1 ? 255 : 0); rgb[at + 1] = 0; rgb[at + 2] = (byte)(i < n - 1 ? 90 : 0);
                }
            return rgb;
        }
        protected override void Start()
        {
            Dev.Output(new byte[] { 0xEC, 0xB0 });
            var t = Dev.Input(500, r => r[1] == 0x30);
            if (t == null) throw new InvalidOperationException("the controller did not describe itself");
            _headers = Math.Min(MaxHeaders, (int)t[4 + 0x02]); _board = Math.Min(MaxBoard, (int)t[4 + 0x1B]);
            Log.Write(Name + ": " + _board + " LEDs on the board, " + _headers + " addressable headers");
            Dev.Output(new byte[] { 0xEC, 0x52, 0x53, 0x00, 0x01 });
            Thread.Sleep(50);
            int channels = _headers + (_board > 0 ? 1 : 0);
            for (byte c = 0; c < channels; c++) Dev.Output(new byte[] { 0xEC, 0x35, c, 0, 0, 0xFF });
        }
        protected override bool Write(byte[] rgb)
        {
            if (_clock.ElapsedMilliseconds < Interlocked.Read(ref _count)) rgb = Counted(rgb, _what);
            bool ok = _board == 0 || Direct(4, rgb, 0, _board);
            for (int h = 0; h < _headers; h++) ok &= Direct((byte)h, rgb, MaxBoard + h * MaxLeds, _send[h]);
            return ok;
        }
        private bool Direct(byte channel, byte[] rgb, int first, int count)
        {
            for (int at = 0; at < count; at += 20)
            {
                int n = Math.Min(20, count - at);
                var r = new byte[65];
                r[0] = 0xEC; r[1] = 0x40; r[2] = (byte)(channel | (at + n >= count ? 0x80 : 0)); r[3] = (byte)at; r[4] = (byte)n;
                Buffer.BlockCopy(rgb, (first + at) * 3, r, 5, n * 3);
                if (!Dev.Output(r)) return false;
            }
            return true;
        }
        protected override void GiveBack()
        {
            int channels = _headers + (_board > 0 ? 1 : 0);
            for (byte c = 0; c < channels; c++) Dev.Output(new byte[] { 0xEC, 0x35, c, 0, 0, 0x05 }); // its own rainbow
        }
    }

    // Stands in for a keyboard in --hub tests.
    internal sealed class TestUsb : UsbLight
    {
        public TestUsb() { Id = "usb:test"; Name = "Test keys"; Icon = "desk"; X = new[] { .1, .5, .9 }; Y = new[] { .5, .5, .5 }; }
        internal override bool Look() => true;
        protected override bool Open() => true;
        protected override bool Write(byte[] rgb) => true;
        protected override void GiveBack() => Last = null;
        protected override void Close() { }
    }

    internal sealed class UsbLights : IDisposable
    {
        // Two programs writing to one device make it flicker, so Luma steps aside while one of these runs.
        private static readonly string[] SignalRgb = { "SignalRgb" }, Others = { "OpenRGB" };
        public readonly UsbLight[] All;
        private readonly Timer _watch;
        public UsbLights(params UsbLight[] all)
        {
            All = all;
            Watch();
            _watch = new Timer(_ => Watch(), null, 3000, 3000);
        }
        private int _in;
        private void Watch()
        {
            if (Interlocked.Exchange(ref _in, 1) == 1) return;
            try
            {
                string busy = All.All(l => l is TestUsb) ? null : Running(SignalRgb) ? "SignalRGB" : Running(Others) ? "OpenRGB" : null;
                foreach (var l in All)
                {
                    if (l.Busy != busy) { Log.Write(l.Name + (busy == null ? ": free" : ": left to " + busy)); l.Busy = busy; if (busy == null) l.Reset(); }
                    l.Refresh();
                }
            }
            catch (Exception ex) { Log.Write("USB lights: " + ex.Message); }
            finally { Volatile.Write(ref _in, 0); }
        }
        public static bool SignalRgbRuns() => Running(SignalRgb);
        private static bool Running(string[] names)
        {
            foreach (var n in names) { var p = Process.GetProcessesByName(n); foreach (var x in p) x.Dispose(); if (p.Length > 0) return true; }
            return false;
        }
        public UsbLight Find(string id) => All.FirstOrDefault(l => l.Id == id);
        public void Reset() { foreach (var l in All) l.Reset(); }
        public void Dispose() { _watch.Dispose(); foreach (var l in All) l.Dispose(); }
    }

    // The few calls needed to talk to a vendor HID interface.
    internal sealed class Hid : IDisposable
    {
        private readonly SafeFileHandle _h; private readonly int _out, _in, _feature;
        private Hid(SafeFileHandle h, Caps c) { _h = h; _out = c.Output; _in = c.Input; _feature = c.Feature; }

        public static string Find(ushort vid, ushort pid, int face)
        {
            HidD_GetHidGuid(out var guid);
            string part = string.Format("vid_{0:x4}&pid_{1:x4}&mi_{2:x2}", vid, pid, face);
            var set = SetupDiGetClassDevsW(ref guid, null, IntPtr.Zero, 0x12); // present, device interfaces
            if (set == new IntPtr(-1)) return null;
            try
            {
                var item = new Iface { Size = Marshal.SizeOf(typeof(Iface)) };
                for (int i = 0; SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref item); i++)
                {
                    SetupDiGetDeviceInterfaceDetailW(set, ref item, IntPtr.Zero, 0, out int need, IntPtr.Zero);
                    if (need <= 0) continue;
                    var mem = Marshal.AllocHGlobal(need);
                    try
                    {
                        Marshal.WriteInt32(mem, IntPtr.Size == 8 ? 8 : 6);
                        if (!SetupDiGetDeviceInterfaceDetailW(set, ref item, mem, need, out _, IntPtr.Zero)) continue;
                        var path = Marshal.PtrToStringUni(mem + 4);
                        if (path.IndexOf(part, StringComparison.OrdinalIgnoreCase) >= 0) return path;
                    }
                    finally { Marshal.FreeHGlobal(mem); }
                }
            }
            finally { SetupDiDestroyDeviceInfoList(set); }
            return null;
        }

        public static Hid Open(string path)
        {
            var h = CreateFileW(path, 0xC0000000, 3, IntPtr.Zero, 3, 0x40000000, IntPtr.Zero); // overlapped, so nothing waits for ever
            if (h.IsInvalid) return null;
            if (!HidD_GetPreparsedData(h, out var data)) { h.Dispose(); return null; }
            HidP_GetCaps(data, out var caps);
            HidD_FreePreparsedData(data);
            return new Hid(h, caps);
        }

        public bool Feature(byte[] report, int length)
        {
            var r = new byte[Math.Max(length, _feature)];
            Buffer.BlockCopy(report, 0, r, 0, report.Length);
            return HidD_SetFeature(_h, r, r.Length);
        }
        public bool Output(byte[] report)
        {
            var r = new byte[Math.Max(report.Length, _out)];
            Buffer.BlockCopy(report, 0, r, 0, report.Length);
            return Transfer(r, true, 500) > 0 || HidD_SetOutputReport(_h, r, r.Length);
        }
        public byte[] Input(int ms, Func<byte[], bool> wanted)
        {
            var clock = Stopwatch.StartNew();
            while (clock.ElapsedMilliseconds < ms)
            {
                var r = new byte[Math.Max(_in, 65)];
                if (Transfer(r, false, ms - (int)clock.ElapsedMilliseconds) > 0 && wanted(r)) return r;
            }
            return null;
        }
        private int Transfer(byte[] buffer, bool write, int ms)
        {
            using (var done = new ManualResetEvent(false))
            {
                var pin = GCHandle.Alloc(buffer, GCHandleType.Pinned);
                var ov = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(NativeOverlapped)));
                try
                {
                    Marshal.StructureToPtr(new NativeOverlapped { EventHandle = done.SafeWaitHandle.DangerousGetHandle() }, ov, false);
                    bool ok = write ? WriteFile(_h, pin.AddrOfPinnedObject(), buffer.Length, IntPtr.Zero, ov) : ReadFile(_h, pin.AddrOfPinnedObject(), buffer.Length, IntPtr.Zero, ov);
                    if (!ok && Marshal.GetLastWin32Error() != 997) return 0;
                    if (!done.WaitOne(Math.Max(1, ms))) CancelIoEx(_h, ov);
                    return GetOverlappedResult(_h, ov, out int n, true) ? n : 0; // waits, so the buffer is never freed too early
                }
                finally { pin.Free(); Marshal.FreeHGlobal(ov); }
            }
        }
        public void Dispose() => _h.Dispose();

        [StructLayout(LayoutKind.Sequential)] private struct Iface { public int Size; public Guid Class; public int Flags; public IntPtr Reserved; }
        [StructLayout(LayoutKind.Sequential)] private struct Caps
        { public ushort Usage, Page, Input, Output, Feature; [MarshalAs(UnmanagedType.ByValArray, SizeConst = 27)] public ushort[] Rest; }
        [DllImport("hid.dll")] private static extern void HidD_GetHidGuid(out Guid g);
        [DllImport("hid.dll")] private static extern bool HidD_GetPreparsedData(SafeFileHandle h, out IntPtr d);
        [DllImport("hid.dll")] private static extern bool HidD_FreePreparsedData(IntPtr d);
        [DllImport("hid.dll")] private static extern int HidP_GetCaps(IntPtr d, out Caps c);
        [DllImport("hid.dll", SetLastError = true)] private static extern bool HidD_SetFeature(SafeFileHandle h, byte[] b, int n);
        [DllImport("hid.dll", SetLastError = true)] private static extern bool HidD_SetOutputReport(SafeFileHandle h, byte[] b, int n);
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode)] private static extern IntPtr SetupDiGetClassDevsW(ref Guid g, string e, IntPtr w, int flags);
        [DllImport("setupapi.dll")] private static extern bool SetupDiEnumDeviceInterfaces(IntPtr s, IntPtr d, ref Guid g, int i, ref Iface f);
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode)] private static extern bool SetupDiGetDeviceInterfaceDetailW(IntPtr s, ref Iface f, IntPtr detail, int size, out int need, IntPtr info);
        [DllImport("setupapi.dll")] private static extern bool SetupDiDestroyDeviceInfoList(IntPtr s);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern SafeFileHandle CreateFileW(string p, uint access, int share, IntPtr sec, int how, int flags, IntPtr t);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, IntPtr w, IntPtr ov);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, IntPtr r, IntPtr ov);
        [DllImport("kernel32.dll")] private static extern bool CancelIoEx(SafeFileHandle h, IntPtr ov);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetOverlappedResult(SafeFileHandle h, IntPtr ov, out int n, bool wait);
    }
}

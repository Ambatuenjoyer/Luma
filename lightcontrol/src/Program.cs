using System;
using System.Drawing;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

namespace GoveeDreamView
{
    internal static class Program
    {
        [STAThread]
        private static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            if (args.Length > 0 && args[0] == "--calibrate") { CliCalibrate(); return; }
            if (args.Length > 0 && args[0] == "--firewall") { Environment.ExitCode = AllowFirewall(); return; }
            if (args.Length > 2 && args[0] == "--oled") { OledScreen.Dump(args[1], args[2], args.Length > 3 ? int.Parse(args[3]) : 0); return; }

            // Light control without the tray, the stream or the real config. For tests:
            //   --hub PIPE FILE CONTROLPORT REPLYPORT IP...
            if (args.Length > 5 && args[0] == "--hub")
            {
                var ips = new string[args.Length - 5];
                Array.Copy(args, 5, ips, 0, ips.Length);
                var plain = new Config();
                var home = System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(args[2]));
                using (var usb = Environment.GetEnvironmentVariable("LIGHTCONTROL_TEST_USB") == null ? new UsbLights() : new UsbLights(new TestUsb()))
                using (var scripts = new ScriptHost(home, new string[0], () => new TestScreen(), int.Parse(args[3]) + 100))
                using (var stream = new RoomStream(() => plain, _ => new TestScreen(), int.Parse(args[3]), usb, scripts))
                using (var hub = new LightHub(args[2], null, int.Parse(args[3]), int.Parse(args[4]), ips, stream, usb, scripts))
                using (new GameWatch(hub.Game, args[2] + ".game"))
                using (new LumaPipe(hub, args[1])) { hub.Settings = new LightSettings(new TestSettingsHost(plain), true); hub.Resume(); Thread.Sleep(Timeout.Infinite); }
                return;
            }

            // Single instance: bail if another copy already holds the mutex.
            using var mutex = new System.Threading.Mutex(true, "GoveeDreamView_SingleInstance", out bool created);
            if (!created) return;

#if LUMA_AGENT
            try { Application.Run(new TrayApp()); }
            catch (Exception ex) { Log.Write("Agent startup: " + ex); Environment.ExitCode = 1; }
#else
            try { Application.Run(new TrayApp()); } catch (Exception ex) { Log.Write("Fatal startup: " + ex); MessageBox.Show(ex.Message, "Light Control startup error"); }
#endif
        }

        // Headless calibration (run with the tray instance stopped). Saves the CCM and exits.
        private static void CliCalibrate()
        {
            var cfg = Config.Load();
            if (string.IsNullOrWhiteSpace(cfg.DeviceIp)) { Log.Write("CliCalibrate: set DeviceIp in config.ini"); return; }
            try
            {
                cfg.Ccm = RunWebCalibration(cfg, 10, Log.Write, _ => { }, () => false);
                cfg.Save();
                Log.Write("CliCalibrate done: Ccm=" + string.Join(",", Array.ConvertAll(cfg.Ccm, x => x.ToString("0.###"))));
                Thread.Sleep(ReportStays); // the phone still shows the result
            }
            catch (Exception ex) { Log.Write("CliCalibrate failed: " + ex); }
        }

        private const int ReportStays = 60000;
        private static CameraServer _page; // the last one, still showing its result

        // Hosts the phone-camera page, waits for the phone, runs the sweep, returns the CCM. `address` gets the page to
        // open on the phone, which from then on tells the person what to do.
        internal static double[] RunWebCalibration(Config cfg, int segments, Action<string> say, Action<string> address, Func<bool> cancelled)
        {
            void Pump() { Application.DoEvents(); if (cancelled()) throw new OperationCanceledException("Calibration stopped"); }
            _page?.Dispose();
            var server = _page = new CameraServer();
            try
            {
                int port = server.Start(cfg.CalibPort);
                string url = "https://" + CameraServer.LocalIp() + ":" + port + "/";
                address(url);
                say("Accept the security warning there and allow the camera. Turn the phone sideways.");
                Log.Write("Calibration page: " + url);
                server.SetStatus("Connected. One moment...");
                if (!server.WaitForPhone(300000, Pump)) throw new Exception("no phone connected");
                say("Phone connected. It shows what to do next.");

                CalibResult res;
                using (var client = new GoveeClient(cfg.DeviceIp, cfg.StretchToFit))
                {
                    client.Activate(cfg.Brightness);
                    try
                    {
                        var cal = new Calibrator(client,
                            m => { say(m); server.SetStatus(m); Pump(); },
                            () => server.LatestFrame(),
                            () => server.Lock(),
                            png => server.SetMask(png));
                        res = cal.Run(cfg.MonitorIndex, segments);
                    }
                    finally { try { client.Deactivate(); } catch (Exception ex) { Log.Write("calib deactivate: " + ex.Message); } }
                }

                Log.Write(res.Report);
                server.SetStatus(res.Report);
                try { File.WriteAllText(System.IO.Path.Combine(Config.DataDirectory, "calibration-report.txt"), res.Report); }
                catch (Exception ex) { Log.Write("report write: " + ex.Message); }
                System.Threading.Tasks.Task.Delay(ReportStays).ContinueWith(_ => server.Dispose());
                return res.Ccm;
            }
            catch { server.Dispose(); throw; }
        }

        // The lights answer on UDP 4002 as new packets, so Windows Firewall drops them unless the exe has an inbound rule.
        // A cancelled first-run firewall prompt leaves Block rules, which win over Allow, so every rule for this exe goes
        // first. The Allow covers all inbound: the phone calibration page needs its HTTPS port too. Run as administrator:
        // Luma's panel starts this program once more for it, with --firewall.
        private static int AllowFirewall()
        {
            var program = " program=\"" + Application.ExecutablePath + "\"";
            Netsh("delete rule name=all" + program); // fails when there is none
            return Netsh("add rule name=\"Luma lights\" dir=in action=allow profile=any" + program);
        }
        private static int Netsh(string args)
        {
            using (var p = Process.Start(new ProcessStartInfo(System.IO.Path.Combine(Environment.SystemDirectory, "netsh.exe"), "advfirewall firewall " + args) { UseShellExecute = false, CreateNoWindow = true }))
            {
                p.WaitForExit();
                return p.ExitCode;
            }
        }
    }

    internal static class Log
    {
        private static readonly string Path = System.IO.Path.Combine(Config.DataDirectory, "govee.log");
        private static readonly object Gate = new object();

        public static void Write(string msg)
        {
            try
            {
                lock (Gate)
                    File.AppendAllText(Path, DateTime.Now.ToString("HH:mm:ss") + "  " + msg + Environment.NewLine);
            }
            catch { /* logging must never take the app down */ }
        }
    }

    internal sealed class TrayApp : ApplicationContext, IAmbient, ISettingsHost
    {
        [DllImport("winmm.dll")] private static extern uint timeBeginPeriod(uint ms);
        [DllImport("winmm.dll")] private static extern uint timeEndPeriod(uint ms);

#if !LUMA_AGENT
        private readonly NotifyIcon _tray; // only to close it: everything else is in Luma's lighting panel
#endif

        private readonly OledScreen _oled = new OledScreen();
        private Config _cfg;
        private SteelSeriesService _steel;
        private System.Windows.Forms.Timer _startupTimer;
        private GoveeClient _client;
        private ScreenCapture _capture;
        private Thread _worker;
        private volatile bool _running;
        private bool _pausedByLock;    // true when a session lock stopped streaming, so unlock can resume
        private bool _pausedBySleep;   // true when sleep stopped streaming, so wake can resume
        private bool _pausedByDisplay; // true when display-off stopped streaming, so display-on can resume
        private bool _locked;          // session is locked: display-on must not resume onto the lock screen
        private DisplayState _display;
        private System.Windows.Forms.Timer _retryTimer;   // StartWithRetry() attempts after wake/unlock
        private string _lastIp;        // last resolved device IP, so we can power it off after Stop() disposes the client
        private volatile bool _tuningDirty;   // set by the Settings menu so the loop rebuilds gamma/saturation live

        private readonly SynchronizationContext _ui;
        private readonly LightHub _hub;
        private readonly RoomStream _stream;
        private readonly LumaPipe _pipe;
        private readonly UsbLights _usb;
        private readonly ScriptHost _scripts;
        private readonly GameWatch _games;
#if LUMA_AGENT
        private readonly SessionAgent _agent;
#endif
        private readonly System.Threading.Timer _rearm;

        // --- IAmbient: called from the pipe thread. Streaming state belongs to the UI thread. ---
        string IAmbient.ActiveIp => _running ? _lastIp : null;
        bool IAmbient.Pending => _retryTimer != null;
        bool IAmbient.Supports(string ip, string sku) => _cfg.DeviceIp == ip || (string.IsNullOrEmpty(_cfg.DeviceIp) && sku == "H6047");
        void IAmbient.Start(string ip) => _ui.Post(_ => { CancelRetry(); Start(); }, null);
        void IAmbient.Stop() => _ui.Send(_ => { CancelRetry(); Stop(); }, null);
        void IAmbient.Brightness(int value) => _ui.Post(_ =>
        {
            _cfg.Brightness = value; SaveCfg();
            try { _client?.SetBrightness(value); } catch (Exception ex) { Log.Write("SetBrightness: " + ex.Message); }
        }, null);

        // --- ISettingsHost: Luma's lighting panel, from the pipe thread as well ---
        private readonly object _saving = new object();
        private volatile string _state = "Stopped", _note = "", _url = "";
        private volatile string _busy;             // a test or the calibration has the bars; nothing else may stream to them
        private volatile bool _cancel;
        private int _notedAt;
        Config ISettingsHost.Cfg => _cfg;
        void ISettingsHost.Save() => SaveCfg();
        string ISettingsHost.Note => _busy != null || unchecked(Environment.TickCount - _notedAt) < 120000 ? _note : "";
        private void Note(string text) { _note = (text ?? "").Split('\r', '\n')[0]; _notedAt = Environment.TickCount; }
        string ISettingsHost.Info(string what) => what == "screen" ? _oled.Status : what == "steel" ? _steel.Status : what == "calibration" ? _url : _busy ?? _state;
        void ISettingsHost.Changed(string what)
        {
            Note("");
            _ui.Post(_ =>
            {
                switch (what)
                {
                    case "gif": case "fit": PlayOled(); break;
                    case "steel": _steel.SetEnabled(_cfg.SteelSeriesProtection); break;
                    case "monitor": case "swap": case "left": case "right": if (_running) { Stop(); Start(); } break;
                    case "brightness": try { _client?.SetBrightness(_cfg.Brightness); } catch (Exception ex) { Log.Write("SetBrightness: " + ex.Message); } break;
                    case "govee": if (_cfg.StreamEvenIfGoveeDesktop && !_running) Start(); break; // opted in -> start now
                    default: _tuningDirty = true; break;
                }
            }, null);
        }
        void ISettingsHost.Do(string action, string path)
        {
            if (action == "cancel") { _cancel = true; return; }
            if (action == "choose") { ChooseOled(path); return; }
            if (_busy != null) return;
            Note("");
            _ui.Post(_ =>
            {
                if (_busy != null) return;
                CancelRetry();
                switch (action)
                {
                    case "find": Rediscover(); break;
                    case "configure": ConfigureBars(); break;
                    case "test": TestBars(); break;
                    case "calibrate": Calibrate(); break;
                    case "kill": KillGoveeDesktop(); Note("Govee Desktop is closed"); if (!_running) Start(); break;
                    case "edit": OpenConfig(); break;
                    case "reload": ReloadConfig(); break;
                }
            }, null);
        }

        public TrayApp()
        {
            _cfg = Config.Load();
            _steel = new SteelSeriesService();

#if !LUMA_AGENT
            _tray = new NotifyIcon { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath), Text = "Light Control", Visible = true, ContextMenuStrip = new ContextMenuStrip() };
            _tray.ContextMenuStrip.Items.Add("Exit", null, (s, e) => ExitApp());
#endif
            _ui = SynchronizationContext.Current ?? new WindowsFormsSynchronizationContext();
            _usb = new UsbLights(new ApexPro(), new Rival5(), new AuraBoard());
            _scripts = new ScriptHost(Config.DataDirectory, new[] { System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "WhirlwindFX", "Effects") },
                () => ScreenCapture.Open(_cfg.MonitorIndex, _cfg.HdrWhiteNits), EventServer.Port);
            _stream = new RoomStream(() => _cfg, c => ScreenCapture.Open(c.MonitorIndex, c.HdrWhiteNits), usb: _usb, scripts: _scripts);
            _rearm = new System.Threading.Timer(_ => _stream.Rearm());
            _hub = new LightHub(System.IO.Path.Combine(Config.DataDirectory, "lights.json"), this, stream: _stream, usb: _usb, scripts: _scripts);
            _hub.Settings = new LightSettings(this, OledScreen.Offered);
            _pipe = new LumaPipe(_hub);
#if LUMA_AGENT
            _agent = new SessionAgent(_hub, _ui);
            _games = new GameWatch(name => {
                _agent.Activity.GameChanged(name, _games.GamePid);
                _hub.Game(name);
            });
#else
            _games = new GameWatch(_hub.Game);
#endif

            SystemEvents.SessionSwitch += OnSessionSwitch;
            SystemEvents.PowerModeChanged += OnPowerModeChanged;
            _display = new DisplayState();
            _display.Changed += OnDisplayChanged;

            _steel.SetEnabled(_cfg.SteelSeriesProtection);
            _startupTimer = new System.Windows.Forms.Timer { Interval = 1500 };
            _startupTimer.Tick += (s,e) => { _startupTimer.Stop(); PlayOled(); if (!_hub.Resume()) StartWithRetry(); };
            _startupTimer.Start();
        }

        // Lock -> always stop capturing and power the strip off. Streaming while locked is pointless
        // (the secure desktop can't be captured) and continuously reading the display DC keeps the
        // monitor from ever sleeping. Unlock -> power on + resume, if the lock is what stopped us.
        private void OnSessionSwitch(object sender, SessionSwitchEventArgs e)
        {
            if (e.Reason == SessionSwitchReason.SessionLock)
            {
                _locked = true;
                Log.Write("SessionLock" + (_running ? " -> stop + power off" : " (not running)"));
                CancelRetry();
                if (_running)
                {
                    _pausedByLock = true;
                    Stop();        // halts the worker first, so no colour frame re-lights the strip after power-off
                    PowerOff();
                }
            }
            else if (e.Reason == SessionSwitchReason.SessionUnlock)
            {
                _locked = false;
                Log.Write("SessionUnlock" + (_pausedByLock ? " -> power on + resume" : " (nothing to resume)"));
                if (_pausedByLock)
                {
                    _pausedByLock = false;
                    Start(auto: true, quiet: true);   // Activate() powers the device back on
                    if (!_running) StartWithRetry();
                }
            }
        }

        // Sleep -> stop + power the strip off. Wake -> rediscover + restart, like the tray item. After
        // wake the strip can sit on its own scene and ignore our frames until re-armed. Retries wait
        // for Wi-Fi to reconnect. A PC usually locks before it sleeps: then the lock stopped us, and
        // unlock re-locates the strip.
        private void OnPowerModeChanged(object sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode == PowerModes.Suspend)
            {
                Log.Write("Suspend" + (_running ? " -> stop + power off" : " (not running)"));
                CancelRetry();
                if (!_running) return;
                _pausedBySleep = true;
                Stop();
                PowerOff();
                return;
            }
            if (e.Mode != PowerModes.Resume) return;
            _usb.Reset();
            _stream.Rearm(); _rearm.Change(15000, Timeout.Infinite); // again once the network is back
            if (!_running && (_pausedByLock || _pausedByDisplay))
            {
                Log.Write("Resume while paused -> rediscover on unlock/display-on");
                _cfg.DeviceIp = "";
                SaveCfg();
                return;
            }
            bool resume = _running || _pausedBySleep;
            _pausedBySleep = false;
            Log.Write("Resume" + (resume ? " -> rediscover, retry every 5 s" : " (not running)"));
            if (!resume) return;
            Stop();
            _cfg.DeviceIp = "";
            SaveCfg();
            StartWithRetry();
        }

        // Display off (idle timeout) -> stop + power off, like lock. Display on -> resume, unless the
        // session is locked: then the pause passes to the lock, and unlock resumes.
        private void OnDisplayChanged(bool on)
        {
            _oled.Sleep(!on);
            if (!on)
            {
                if (!_running || !_cfg.PauseOnDisplayOff) return;
                Log.Write("Display off -> stop + power off");
                CancelRetry();
                _pausedByDisplay = true;
                Stop();
                PowerOff();
                return;
            }
            if (!_pausedByDisplay) return;
            _pausedByDisplay = false;
            if (_locked) { _pausedByLock = true; Log.Write("Display on while locked -> resume on unlock"); return; }
            Log.Write("Display on -> resume");
            Start(auto: true, quiet: true);
            if (!_running) StartWithRetry();
        }

        // After wake, Wi-Fi can take a while: the LAN scan then fails with "host unreachable".
        // Retry quietly every 5 s for up to 2 min. Only the last failure shows a balloon.
        private void StartWithRetry()
        {
            CancelRetry();
            int attempt = 0;
            var timer = new System.Windows.Forms.Timer { Interval = 5000 };
            timer.Tick += (s, a) =>
            {
                bool last = ++attempt == 24;
                Start(auto: true, quiet: !last);
                if (_running || last) CancelRetry();
            };
            _retryTimer = timer;
            timer.Start();
        }

        private void CancelRetry()
        {
            _retryTimer?.Dispose();
            _retryTimer = null;
        }

        // Powers the strip off via a one-off client (Stop() has already disposed the streaming client).
        // Power-off has no ack, so ask the strip and send again while it still reports on (about 3 s
        // at most). A strip whose answers do not arrive (firewall) gets the one command.
        private void PowerOff()
        {
            if (string.IsNullOrEmpty(_lastIp)) return;
            try
            {
                using (var c = new GoveeClient(_lastIp, _cfg.StretchToFit))
                    for (int i = 0; i < 6; i++)
                    {
                        c.Power(false);
                        Thread.Sleep(200);   // the strip reports the new state a moment after the command
                        if (c.IsOn(300) != true) break;
                        Log.Write("Strip still on -> power off again");
                    }
            }
            catch (Exception ex) { Log.Write("PowerOff: " + ex.Message); }
        }

        private void SaveCfg()
        {
            lock (_saving) try { _cfg.Save(); } catch (Exception ex) { Log.Write("SaveCfg: " + ex.Message); }
        }

        private static bool GoveeDesktopRunning() =>
            System.Diagnostics.Process.GetProcessesByName("GoveeDesktop").Length > 0;

        private static void KillGoveeDesktop()
        {
            foreach (var p in System.Diagnostics.Process.GetProcessesByName("GoveeDesktop"))
            {
                try { p.Kill(); Log.Write("Killed GoveeDesktop pid " + p.Id); }
                catch (Exception ex) { Log.Write("Kill GoveeDesktop: " + ex.Message); }
                finally { p.Dispose(); }
            }
        }

        // auto = launched/resumed automatically. A start by hand (Luma's panel) passes false and always runs.
        // quiet = log failures only (a retry follows).
        private void Start(bool auto = false, bool quiet = false)
        {
            if (_running || _busy != null) return;
            if (_hub.BlocksAmbient) { Note("The bars were removed from Luma. Restore them under Removed lights."); return; }

            if (_cfg.KillGoveeDesktop) KillGoveeDesktop();

            if (auto && !_cfg.StreamEvenIfGoveeDesktop && GoveeDesktopRunning())
            {
                Log.Write("GoveeDesktop is running -> not auto-streaming (see Other programs in Luma's light settings, or start manually)");
                SetStatus("Waiting: Govee Desktop runs");
                return;
            }

            try
            {
                string ip = ResolveDeviceIp();
                if (string.IsNullOrWhiteSpace(ip))
                {
                    Notify("No light bars found. Is LAN Control on in the Govee Home app?", !quiet);
                    return;
                }

                _lastIp = ip;
                _client = new GoveeClient(ip, _cfg.StretchToFit);
                _capture = ScreenCapture.Open(_cfg.MonitorIndex, _cfg.HdrWhiteNits);
                _client.Activate(_cfg.Brightness);

                _running = true;
                _worker = new Thread(Loop) { IsBackground = true, Name = "govee-stream" };
                _worker.Start();

                SetStatus("Following the screen");
                Log.Write("Ambient light stream started.");
            }
            catch (Exception ex)
            {
                if (!quiet) Log.Write("Start failed: " + ex);   // quiet: Notify below logs the message, no stack trace per retry
                Notify("Start failed: " + ex.Message, !quiet);
                Stop();
            }
        }

        // Resolves the strip's current IP. Priority: fixed MAC (DHCP-proof) -> last-known IP -> LAN scan.
        // Whatever works is remembered (IP always; MAC learned once) so later starts survive DHCP changes.
        private string ResolveDeviceIp()
        {
            var mac = DeviceLocator.ParseMac(_cfg.DeviceMac);
            string ip = null;

            if (mac != null)
            {
                Log.Write("Locating Govee by MAC...");
                ip = DeviceLocator.FindByMac(mac);
                Log.Write(ip != null ? "Located " + _cfg.DeviceMac + " at " + ip
                                     : "MAC " + _cfg.DeviceMac + " not on LAN yet");
            }

            if (ip == null && !string.IsNullOrWhiteSpace(_cfg.DeviceIp))
                ip = _cfg.DeviceIp.Trim();

            if (ip == null)
            {
                Log.Write("Discovering Govee device...");
                var found = _cfg.DualBars ? GoveeClient.DiscoverAll().Find(d => d.sku == "H6047") : GoveeClient.Discover().GetValueOrDefault();
                if (!string.IsNullOrEmpty(found.ip)) { ip = found.ip; Log.Write("Discovered " + ip + " sku=" + found.sku); if (found.sku == "H6047") { _cfg.DualBars = true; SaveCfg(); } }
            }

            if (ip == null) return null;

            // Remember what worked: keep the IP fresh, and learn the MAC once so future starts find it by MAC.
            bool dirty = false;
            if (_cfg.DeviceIp != ip) { _cfg.DeviceIp = ip; dirty = true; }
            if (mac == null)
            {
                var learned = DeviceLocator.MacOf(ip);
                if (learned != null) { _cfg.DeviceMac = DeviceLocator.FormatMac(learned); dirty = true; Log.Write("Learned MAC " + _cfg.DeviceMac); }
            }
            if (dirty) { SaveCfg(); }
            return ip;
        }

        private void Stop()
        {
            _running = false;
            if (_worker != null && _worker.IsAlive) _worker.Join();
            _worker = null;

            try { _client?.Deactivate(); } catch (Exception ex) { Log.Write("Deactivate: " + ex.Message); }
            _client?.Dispose();
            _capture?.Dispose();
            _client = null;
            _capture = null;

            SetStatus("Stopped");
        }

        // H6609 DreamView segment layout: device order = strip segments 1..10, each mapped to a
        // normalised screen rectangle {x0,y0,x1,y1}. Clockwise perimeter from top-left:
        //   1 2 3 4 (top L->R)  5 (right-mid)  6 7 8 9 (bottom R->L)  10 (left-mid)
        private static readonly double[][] Zones =
        {
            new[] {0.00, 0.00, 0.25, 0.34},  // 1  top-left
            new[] {0.25, 0.00, 0.50, 0.34},  // 2  top-centre-left
            new[] {0.50, 0.00, 0.75, 0.34},  // 3  top-centre-right
            new[] {0.75, 0.00, 1.00, 0.34},  // 4  top-right
            new[] {0.75, 0.34, 1.00, 0.66},  // 5  right-middle
            new[] {0.75, 0.66, 1.00, 1.00},  // 6  bottom-right
            new[] {0.50, 0.66, 0.75, 1.00},  // 7  bottom-centre-right
            new[] {0.25, 0.66, 0.50, 1.00},  // 8  bottom-centre-left
            new[] {0.00, 0.66, 0.25, 1.00},  // 9  bottom-left
            new[] {0.00, 0.34, 0.25, 0.66},  // 10 left-middle
        };

        private double[][] BarZones()
        {
            int n = _cfg.BarSegments;
            var zones = new double[n * 2][];
            for (int side = 0; side < 2; side++)
                for (int i = 0; i < n; i++)
                {
                    int physicalSide = _cfg.SwapBars ? 1 - side : side;
                    bool reverse = physicalSide == 0 ? _cfg.ReverseLeft : _cfg.ReverseRight;
                    int j = reverse ? n - 1 - i : i;
                    zones[side*n+i] = new[] { physicalSide == 0 ? 0.0 : 0.85, (double)j/n, physicalSide == 0 ? 0.15 : 1.0, (double)(j+1)/n };
                }
            return zones;
        }

        private void ConfigureBars()
        {
            Stop();
            try
            {
                var found = GoveeClient.DiscoverAll().FindAll(d => d.sku == "H6047");
                if (found.Count != 1) { Notify("Expected one H6047 controller, found " + found.Count + ".", true); return; }
                _cfg.DeviceIp = found[0].ip; _cfg.DeviceMac = ""; _cfg.DualBars = true;
                SaveCfg();
                Notify("Controller found. The test shows the order of the bars.", true);
                Start();
            }
            catch (Exception ex) { Notify(ex.Message, true); }
        }

        // First left red and right blue, then every segment green, one after the other. On a thread of its own: it takes
        // half a minute.
        private void TestBars()
        {
            if (!_cfg.DualBars) { Note("Set up the H6047 controller first."); return; }
            bool resume = _running;
            Stop();
            _busy = "Testing";
            Note("Left should be red and right blue, then green walks along the segments.");
            new Thread(() =>
            {
                try
                {
                    string ip = ResolveDeviceIp();
                    if (string.IsNullOrEmpty(ip)) throw new InvalidOperationException("No light bars found.");
                    using (var client = new GoveeClient(ip, _cfg.StretchToFit))
                    {
                        client.Activate(50); Thread.Sleep(1500); client.Activate(50);
                        try
                        {
                            int n = _cfg.BarSegments * 2;
                            var rgb = new byte[n * 3];
                            for (int i = 0; i < n; i++) rgb[i * 3 + (i < n / 2 ? 0 : 2)] = 255;
                            for (int k = 0; k < 20; k++) { client.SendColors(rgb, n); Thread.Sleep(100); }
                            for (int i = 0; i < n; i++)
                            {
                                Array.Clear(rgb, 0, rgb.Length); rgb[i * 3 + 1] = 255;
                                Note("Segment " + (i + 1) + " of " + n);
                                for (int k = 0; k < 10; k++) { client.SendColors(rgb, n); Thread.Sleep(100); }
                            }
                        }
                        finally { client.Deactivate(); }
                    }
                    Note("Test done");
                }
                catch (Exception ex) { Notify(ex.Message, true); }
                _busy = null;
                if (resume) _ui.Post(_ => Start(), null);
            }) { IsBackground = true, Name = "bar-test" }.Start();
        }

        private void Loop()
        {
            var zones = _cfg.DualBars ? BarZones() : Zones;
            int n = zones.Length;
            var cur = new byte[n * 3];
            var outRgb = new byte[n * 3];
            var ema = new double[n * 3];
            bool primed = false;
            int previousSpatial = _cfg.SpatialMode;
            var gridRgb = new byte[60];
            int previousRows = _cfg.VerticalZones;
            double previousInset = -1;

            var m = _cfg.Ccm;   // 3x3 colour correction, applied after gamma
            int frameMs = Math.Max(1, 1000 / _cfg.Fps);

            // Saturation + perceptual gamma LUT (linear 0-255 -> gamma-corrected). Rebuilt live when
            // Luma's panel changes gamma/saturation, so tuning takes effect without a restart.
            double sat = _cfg.Saturation;
            var lut = new byte[256];
            void RebuildTuning()
            {
                sat = _cfg.Saturation;
                double g = _cfg.Gamma;
                for (int i = 0; i < 256; i++)
                {
                    double x = Math.Max(0, (i - _cfg.BlackThreshold) / (255.0 - _cfg.BlackThreshold));
                    if (_cfg.HdrCompensation) x = x / (0.65 + 0.35*x);
                    x = Math.Min(1, x * _cfg.Exposure);
                    lut[i] = (byte)Math.Round(255.0 * Math.Pow(x, g));
                }
            }
            RebuildTuning();

            timeBeginPeriod(1); // sharpen Thread.Sleep so frame pacing holds
            var sw = new System.Diagnostics.Stopwatch();
            int fails = 0;
            try
            {
                // Power-on is UDP with no ack. After unlock it can get lost for good, and the strip
                // then stays dark while frames stream into it. Ask the strip and re-send until it is on.
                try
                {
                    for (int i = 0; i < 20 && _running; i++)
                    {
                        Thread.Sleep(1500);   // the strip reports "on" a moment after turn:1
                        if (!_running) break;   // Stop() during the wait: no client, strip must stay off
                        var on = _client.IsOn();
                        if (on == true) break;
                        if (on == null)
                        {
                            Notify("The bars' answers are blocked. Allow the lights in Windows Firewall below.", true);
                            break;
                        }
                        Log.Write("Strip not on -> power on again");
                        _client.Activate(_cfg.Brightness);
                    }
                    // A stream-on sent while the strip still boots is dropped: the strip reports
                    // onOff:1 but stays dark. Arm stream mode again, now that the strip is up.
                    if (_running) { _client.Activate(_cfg.Brightness); }
                }
                catch (Exception ex) { Log.Write("Power check: " + ex.Message); }
                while (_running)
                {
                    sw.Restart();
                    if (_tuningDirty) { RebuildTuning(); _tuningDirty = false; }
                    try
                    {
                        _capture.Capture();
                        double inset = _capture.HorizontalInset(_cfg.AspectMode);
                        double activeWidth = 1 - 2*inset;
                        if (Math.Abs(inset - previousInset) > 0.00001)
                        {
                            Log.Write("Active horizontal image: " + inset.ToString("P1") + " to " + (1-inset).ToString("P1"));
                            previousInset = inset;
                        }
                        int spatial = _cfg.SpatialMode;
                        int rows = _cfg.VerticalZones;
                        double depth = _cfg.SamplingDepth;
                        if (previousSpatial != spatial || previousRows != rows) { primed = false; previousSpatial = spatial; previousRows = rows; }
                        if (_cfg.DualBars && spatial < 2)
                        {
                            // Normalized coordinates on a stretched 16:9 canvas: no extra resampling needed.
                            for (int col = 0; col < 2; col++)
                            for (int row = 0; row < rows; row++)
                                _capture.AverageRegion(inset + activeWidth*(col == 0 ? 0 : 1-depth), row/(double)rows,
                                    inset + activeWidth*(col == 0 ? depth : 1), (row+1)/(double)rows, gridRgb, (col*rows+row)*3,
                                    _cfg.Dominance, _cfg.AdaptiveColor);
                            int count = n/2;
                            for (int side = 0; side < 2; side++)
                            for (int i = 0; i < count; i++)
                            {
                                int physical = _cfg.SwapBars ? 1-side : side;
                                bool reverse = physical == 0 ? _cfg.ReverseLeft : _cfg.ReverseRight;
                                int j = reverse ? count-1-i : i;
                                double y = (j+0.5)/count;
                                int row = Math.Min(rows-1, (int)(y*rows));
                                int baseOffset = physical*rows*3;
                                int dst = (side*count+i)*3;
                                if (spatial == 0) Array.Copy(gridRgb, baseOffset+row*3, cur, dst, 3);
                                else SpatialBlend.Interpolate(gridRgb, baseOffset, rows, y, cur, dst);
                            }
                        }
                        else if (_cfg.DualBars && spatial == 2)
                        {
                            int count = n/2;
                            for (int side = 0; side < 2; side++)
                            for (int i = 0; i < count; i++)
                            {
                                int physical = _cfg.SwapBars ? 1-side : side;
                                bool reverse = physical == 0 ? _cfg.ReverseLeft : _cfg.ReverseRight;
                                int j = reverse ? count-1-i : i;
                                double y = (j+0.5)/count;
                                double radius = Math.Max(0.10, 1.0/count);
                                double x0 = physical == 0 ? 0 : 1-depth;
                                double x1 = physical == 0 ? depth : 1;
                                _capture.AverageRegion(inset+activeWidth*x0, Math.Max(0,y-radius),
                                    inset+activeWidth*x1, Math.Min(1,y+radius), cur, (side*count+i)*3,
                                    _cfg.Dominance, _cfg.AdaptiveColor);
                            }
                        }
                        else for (int z = 0; z < n; z++)
                        {
                            var q = zones[z];
                            _capture.AverageRegion(inset + q[0]*activeWidth, q[1], inset + q[2]*activeWidth, q[3], cur, z * 3, _cfg.Dominance, _cfg.AdaptiveColor);
                        }

                        for (int z = 0; z < n; z++)
                        {
                            int o = z*3;
                            double s = _cfg.Smoothing;
                            if (_cfg.AdaptiveSmoothing)
                            {
                                double delta = Math.Max(Math.Abs(cur[o]-ema[o]), Math.Max(Math.Abs(cur[o+1]-ema[o+1]), Math.Abs(cur[o+2]-ema[o+2])));
                                s *= 1 - 0.8 * Math.Min(1, delta/100.0);
                            }
                            for (int k = o; k < o+3; k++) ema[k] = primed ? ema[k]*s + cur[k]*(1-s) : cur[k];
                        }
                        primed = true;

                        for (int z = 0; z < n; z++)
                        {
                            int o = z * 3;
                            double r = ema[o], g = ema[o + 1], b = ema[o + 2];
                            if (!_cfg.AdaptiveColor && sat != 1.0)
                            {
                                double gray = 0.299 * r + 0.587 * g + 0.114 * b;
                                r = gray + (r - gray) * sat;
                                g = gray + (g - gray) * sat;
                                b = gray + (b - gray) * sat;
                            }
                            double pr, pg, pb;
                            if (_cfg.AdaptiveColor) ColorFidelity.Transform(r, g, b, _cfg.BlackThreshold, out pr, out pg, out pb, _cfg.GreenChroma, _cfg.BlueChroma);
                            else { pr = lut[Clamp(r)]; pg = lut[Clamp(g)]; pb = lut[Clamp(b)]; }
                            outRgb[o] = Clamp(m[0] * pr + m[1] * pg + m[2] * pb);
                            outRgb[o + 1] = Clamp(m[3] * pr + m[4] * pg + m[5] * pb);
                            outRgb[o + 2] = Clamp(m[6] * pr + m[7] * pg + m[8] * pb);
                        }

                        long ar = 0, ag = 0, ab = 0;
                        for (int z = 0; z < n; z++) { ar += outRgb[z * 3]; ag += outRgb[z * 3 + 1]; ab += outRgb[z * 3 + 2]; }

                        _client.SendColors(outRgb, n);
                        fails = 0;
                    }
                    catch (Exception ex)
                    {
                        if (++fails == 1 || fails % 200 == 0) Log.Write("Frame error: " + ex.Message);
                    }

                    int wait = frameMs - (int)sw.ElapsedMilliseconds;
                    if (wait > 0) Thread.Sleep(wait);
                }
            }
            finally
            {
                timeEndPeriod(1);
            }
        }

        private static byte Clamp(double v) => v <= 0 ? (byte)0 : (v >= 255 ? (byte)255 : (byte)v);

        private void Calibrate()
        {
            if (string.IsNullOrWhiteSpace(_cfg.DeviceIp)) { Note("No light bars known yet. Find them first."); return; }
            bool was = _running;
            Stop();
            _cancel = false; _busy = "Calibrating";
            try
            {
                _cfg.Ccm = Program.RunWebCalibration(_cfg, Zones.Length, Note, url => _url = url, () => _cancel);
                SaveCfg();
                Note("Calibration done. The report is on the phone.");
            }
            catch (OperationCanceledException ex) { Note(ex.Message); }
            catch (Exception ex)
            {
                Log.Write("Calibrate: " + ex);
                Note("Calibration failed: " + ex.Message);
            }
            _url = ""; _busy = null;
            if (was) Start();
        }

        private void ReloadConfig()
        {
            bool was = _running;
            if (was) Stop();
            _cfg = Config.Load();
            _steel.SetEnabled(_cfg.SteelSeriesProtection);
            PlayOled();
            if (was) Start();
            Note("Read again");
        }

        private void OpenConfig()
        {
            try { Process.Start(new ProcessStartInfo(Config.FilePath) { UseShellExecute = true }); }
            catch (Exception ex) { Notify("Cannot open config.ini: " + ex.Message, true); }
        }

        private void Rediscover()
        {
            Stop();
            _cfg.DeviceIp = "";
            SaveCfg();
            Start();
            if (_running) Note("Found. The bars follow the screen now.");
        }

        private void SetStatus(string text) => _state = text;

        // tell: worth showing in Luma's panel, not only in the log.
        private void Notify(string msg, bool tell)
        {
            Log.Write(msg);
            if (tell) Note(msg);
        }

        private void PlayOled()
        {
            try { _oled.Play(_cfg.OledGif && OledScreen.Offered ? OledScreen.Load(_cfg.OledFit) : null); }
            catch (Exception ex) { Log.Write("Keyboard screen: " + ex.Message); }
        }

        // Keeps a copy, so the GIF still plays when the file is moved or deleted.
        private void ChooseOled(string file)
        {
            try
            {
                if (new FileInfo(file).Length > 64 << 20) throw new InvalidDataException("it is larger than 64 MB");
                var bytes = File.ReadAllBytes(file);
                var gif = new OledGif(new MemoryStream(bytes), _cfg.OledFit); // stops here if it is not a picture
                File.WriteAllBytes(OledScreen.OwnGif, bytes);
                _cfg.OledGif = true; SaveCfg();
                _oled.Play(gif);
                Note(_oled.Status == "keyboard not found" ? "Saved. The keyboard is not connected." : "It plays on the keyboard now.");
            }
            catch (Exception ex) { Notify("This GIF cannot be used: " + ex.Message, true); }
        }

        private void ExitApp()
        {
            SystemEvents.SessionSwitch -= OnSessionSwitch;
            SystemEvents.PowerModeChanged -= OnPowerModeChanged;
            _startupTimer?.Dispose();
            _pipe.Dispose();
            _rearm.Dispose();
            _games.Dispose();
#if LUMA_AGENT
            _agent.Dispose();
#endif
            _hub.Dispose();
            _stream.Dispose();
            _scripts.Dispose();
            _usb.Dispose();
            _steel?.Dispose();
            _display.Dispose();
            _oled.Dispose();

            CancelRetry();
            Stop();
#if !LUMA_AGENT
            _tray.Visible = false;
            _tray.Dispose();
#endif
            ExitThread();
        }
    }
}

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
            if (args.Length > 2 && args[0] == "--oled") { OledScreen.Dump(args[1], args[2], args.Length > 3); return; }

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
                using (new LumaPipe(hub, args[1])) { hub.Resume(); Thread.Sleep(Timeout.Infinite); }
                return;
            }

            // Single instance: bail if another copy already holds the mutex.
            using var mutex = new System.Threading.Mutex(true, "GoveeDreamView_SingleInstance", out bool created);
            using var showWindow = new EventWaitHandle(false, EventResetMode.AutoReset, "LightControl_ShowWindow");
            if (!created) { if (Array.IndexOf(args, "--background") < 0) showWindow.Set(); return; }

#if LUMA_AGENT
            try { Application.Run(new TrayApp(showWindow, true)); }
            catch (Exception ex) { Log.Write("Agent startup: " + ex); Environment.ExitCode = 1; }
#else
            try { Application.Run(new TrayApp(showWindow, Array.IndexOf(args, "--background") >= 0)); } catch (Exception ex) { Log.Write("Fatal startup: " + ex); MessageBox.Show(ex.Message, "Light Control startup error"); }
#endif
        }

        // Headless calibration (run with the tray instance stopped). Saves the CCM and exits.
        private static void CliCalibrate()
        {
            var cfg = Config.Load();
            if (string.IsNullOrWhiteSpace(cfg.DeviceIp)) { Log.Write("CliCalibrate: set DeviceIp in config.ini"); return; }
            try
            {
                cfg.Ccm = RunWebCalibration(cfg, 10, Log.Write);
                cfg.Save();
                Log.Write("CliCalibrate done: Ccm=" + string.Join(",", Array.ConvertAll(cfg.Ccm, x => x.ToString("0.###"))));
            }
            catch (Exception ex) { Log.Write("CliCalibrate failed: " + ex); }
        }

        // Hosts the phone-camera page, waits for the phone, runs the sweep, returns the CCM.
        internal static double[] RunWebCalibration(Config cfg, int segments, Action<string> say)
        {
            using (var server = new CameraServer())
            {
                int port = server.Start(cfg.CalibPort);
                string url = "https://" + CameraServer.LocalIp() + ":" + port + "/";
                using (var status = new CalibStatusForm(url))
                {
                    status.Show();
                    Application.DoEvents();
                    say("Open on your phone: " + url);
                    server.SetStatus("Waiting for phone... open " + url);
                    if (!server.WaitForPhone(300000, Application.DoEvents))
                        throw new Exception("no phone connected (open " + url + " on your phone)");
                    say("Phone connected - starting colour sweep");

                    CalibResult res;
                    using (var client = new GoveeClient(cfg.DeviceIp, cfg.StretchToFit))
                    {
                        client.Activate(cfg.Brightness);
                        try
                        {
                            var cal = new Calibrator(client,
                                m => { say(m); server.SetStatus(m); status.SetStatus(m); Application.DoEvents(); },
                                () => server.LatestFrame(),
                                () => server.Lock(),
                                png => server.SetMask(png));
                            res = cal.Run(cfg.MonitorIndex, segments);
                        }
                        finally { try { client.Deactivate(); } catch (Exception ex) { Log.Write("calib deactivate: " + ex.Message); } }
                    }

                    // Surface the report: phone page, PC status window, and a file next to the exe.
                    say(res.Report);
                    server.SetStatus(res.Report);
                    status.SetStatus(res.Report);
                    try { File.WriteAllText(System.IO.Path.Combine(Config.DataDirectory, "calibration-report.txt"), res.Report); }
                    catch (Exception ex) { Log.Write("report write: " + ex.Message); }

                    // Hold the page open ~60s so the result stays readable on the phone before we exit/restart.
                    int hold = Environment.TickCount + 60000;
                    while (Environment.TickCount < hold && !status.IsDisposed) { Application.DoEvents(); Thread.Sleep(50); }
                    return res.Ccm;
                }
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

    internal sealed class TrayApp : ApplicationContext, IAmbient
    {
        [DllImport("winmm.dll")] private static extern uint timeBeginPeriod(uint ms);
        [DllImport("winmm.dll")] private static extern uint timeEndPeriod(uint ms);

        private readonly NotifyIcon _tray;
        private readonly ToolStripMenuItem _toggleItem;
        private readonly ToolStripMenuItem _statusItem;
        private readonly Icon _trayLogo;

        private readonly OledScreen _oled = new OledScreen();
        private Form _controlWindow;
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

        private readonly System.Windows.Forms.Timer _launcherTimer;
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

        public TrayApp(EventWaitHandle showWindow, bool background = false)
        {
            _cfg = Config.Load();
            _steel = new SteelSeriesService();

            _statusItem = new ToolStripMenuItem("Ambient lights stopped") { Enabled = false };
            _toggleItem = new ToolStripMenuItem("Start ambient lights", null, (s, e) => Toggle());
            var menu = new ContextMenuStrip();
            menu.Items.Add("Open Light Control", null, (s, e) => ShowControlWindow());
            menu.Items.Add(_statusItem);
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add(_toggleItem);
            menu.Items.Add(BuildSettingsMenu());
            menu.Items.Add(BuildMonitorMenu());
            var oled = new ToolStripMenuItem("Keyboard OLED");
            var oledStatus = new ToolStripMenuItem { Enabled = false };
            oled.DropDownItems.Add(oledStatus);
            var oledOn = Tickbox("Play a GIF", _cfg.OledGif, on => { _cfg.OledGif = on; SaveCfg(); PlayOled(); });
            oled.DropDownItems.Add(oledOn);
            oled.DropDownItems.Add("Choose GIF...", null, (s, e) => ChooseOled());
            oled.DropDownItems.Add(Tickbox("Fill the screen, cut off the edges", _cfg.OledFill, on => { _cfg.OledFill = on; SaveCfg(); PlayOled(); }));
            oled.DropDownOpening += (s, e) => { oledStatus.Text = "Screen: " + _oled.Status; oledOn.Checked = _cfg.OledGif; };
            menu.Items.Add(oled);
            var steelStatus = new ToolStripMenuItem("SteelSeries: starting") { Enabled = false };
            menu.Items.Add(steelStatus);
            menu.Opening += (s,e) => steelStatus.Text = "SteelSeries: " + _steel.Status;
            menu.Items.Add(Tickbox("SteelSeries RGB Conflict Protection", _cfg.SteelSeriesProtection, on => { _cfg.SteelSeriesProtection = on; SaveCfg(); _steel.SetEnabled(on); }));
            menu.Items.Add("Reload config", null, (s, e) => ReloadConfig());
            menu.Items.Add("Edit config", null, (s, e) => OpenConfig());
            menu.Items.Add("Configure H6047 controller", null, (s, e) => ConfigureBars());
            menu.Items.Add("Test bar segments", null, (s, e) => TestBars());
            menu.Items.Add("Rediscover device", null, (s, e) => Rediscover());
            menu.Items.Add("Kill Govee Desktop", null, (s, e) => { KillGoveeDesktop(); if (!_running) Start(); });
            menu.Items.Add("Calibrate colours", null, (s, e) => Calibrate());
            menu.Items.Add(new ToolStripSeparator());
#if !LUMA_AGENT
            menu.Items.Add("Exit", null, (s, e) => ExitApp());
#endif

            _trayLogo = Icon.ExtractAssociatedIcon(Application.ExecutablePath);

            _tray = new NotifyIcon
            {
                Icon = _trayLogo,
                Text = "Light Control",
#if LUMA_AGENT
                Visible = false,
#else
                Visible = true,
#endif
                ContextMenuStrip = menu,
            };
            _tray.DoubleClick += (s, e) => ShowControlWindow();
            _launcherTimer = new System.Windows.Forms.Timer { Interval = 200 };
            _launcherTimer.Tick += (s, e) => { if (showWindow.WaitOne(0)) ShowControlWindow(); };
            _launcherTimer.Start();
            _ui = SynchronizationContext.Current ?? new WindowsFormsSynchronizationContext();
            _usb = new UsbLights(new ApexPro(), new Rival5(), new AuraBoard());
            _scripts = new ScriptHost(Config.DataDirectory, new[] { System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "WhirlwindFX", "Effects") },
                () => ScreenCapture.Open(_cfg.MonitorIndex, _cfg.HdrWhiteNits), EventServer.Port);
            _stream = new RoomStream(() => _cfg, c => ScreenCapture.Open(c.MonitorIndex, c.HdrWhiteNits), usb: _usb, scripts: _scripts);
            _rearm = new System.Threading.Timer(_ => _stream.Rearm());
            _hub = new LightHub(System.IO.Path.Combine(Config.DataDirectory, "lights.json"), this, stream: _stream, usb: _usb, scripts: _scripts);
            _pipe = new LumaPipe(_hub);
#if LUMA_AGENT
            _agent = new SessionAgent(_hub, _ui, ShowControlWindow);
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
            if (!background) ShowControlWindow();
        }

        private void Toggle()
        {
            CancelRetry();
            if (_running) Stop();
            else Start();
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
                _cfg.Save();
                return;
            }
            bool resume = _running || _pausedBySleep;
            _pausedBySleep = false;
            Log.Write("Resume" + (resume ? " -> rediscover, retry every 5 s" : " (not running)"));
            if (!resume) return;
            Stop();
            _cfg.DeviceIp = "";
            _cfg.Save();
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

        // Live colour tuning. Brightness re-sends to the device; gamma/saturation flag the loop to
        // rebuild its LUT (no device round-trip, so no flicker). All three persist to config.ini.
        private ToolStripMenuItem BuildMonitorMenu()
        {
            var menu = new ToolStripMenuItem("Capture monitor");
            menu.DropDownOpening += (s, e) => {
                menu.DropDownItems.Clear();
                var screens = Screen.AllScreens;
                for (int i = 0; i < screens.Length; i++) {
                    int index = i;
                    var screen = screens[i];
                    var item = new ToolStripMenuItem($"{screen.DeviceName} ({screen.Bounds.Width} x {screen.Bounds.Height})" + (screen.Primary ? " - Primary" : ""));
                    item.Checked = _cfg.MonitorIndex == index;
                    item.Click += (sender, args) => {
                        bool was = _running;
                        if (was) Stop();
                        _cfg.MonitorIndex = index;
                        SaveCfg();
                        if (was) Start();
                    };
                    menu.DropDownItems.Add(item);
                }
            };
            return menu;
        }

        private ToolStripMenuItem BuildSettingsMenu()
        {
            var settings = new ToolStripMenuItem("Settings");
            settings.DropDownItems.Add(PresetMenu("Active image width", new[] { 0.0, 32, 21, 16 },
                v => v == 0 ? "Auto (pillarboxes)" : v == 32 ? "Full width (32:9)" : v + ":9",
                _cfg.AspectMode, v => { _cfg.AspectMode = (int)v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("H6047 spatial mode", new[] { 0.0, 1, 2, 3 },
                v => new[] { "DreamView Grid", "DreamView Gradient", "Continuous overlapping", "Legacy edges" }[(int)v],
                _cfg.SpatialMode, v => { _cfg.SpatialMode = (int)v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Vertical zones per bar", new[] { 3.0, 5, 10 }, v => v.ToString(), _cfg.VerticalZones, v => { _cfg.VerticalZones = (int)v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Horizontal sampling depth", new[] { .15, .25, 1.0/3, .5 }, v => v.ToString("P0"), _cfg.SamplingDepth, v => { _cfg.SamplingDepth = v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Green chroma (adaptive)", new[] { .7, .85, 1.0, 1.15, 1.3 }, v => v.ToString("P0"), _cfg.GreenChroma, v => { _cfg.GreenChroma = v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Blue chroma (adaptive)", new[] { .7, .85, 1.0, 1.15, 1.3 }, v => v.ToString("P0"), _cfg.BlueChroma, v => { _cfg.BlueChroma = v; SaveCfg(); }));
            settings.DropDownItems.Add(Tickbox("Adaptive colour fidelity", _cfg.AdaptiveColor, v => { _cfg.AdaptiveColor = v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Brightness",
                new[] { 25.0, 50, 75, 100 }, v => v + "%", _cfg.Brightness,
                v => { _cfg.Brightness = (int)v; SaveCfg(); try { _client?.SetBrightness(_cfg.Brightness); } catch (Exception ex) { Log.Write("SetBrightness: " + ex.Message); } }));
            settings.DropDownItems.Add(PresetMenu("Gamma (legacy colour)",
                new[] { 0.5, 0.65, 0.8, 1.0, 1.4, 1.8, 2.2, 2.6, 3.2 }, v => v.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture), _cfg.Gamma,
                v => { _cfg.Gamma = v; SaveCfg(); _tuningDirty = true; }));
            settings.DropDownItems.Add(PresetMenu("Saturation (legacy colour)",
                new[] { 1.0, 1.25, 1.5, 1.75 }, v => v.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture), _cfg.Saturation,
                v => { _cfg.Saturation = v; SaveCfg(); _tuningDirty = true; }));

            settings.DropDownItems.Add(PresetMenu("Dominant colour", new[] { 0.0, 0.3, 0.55, 0.8 }, v => v.ToString("P0"), _cfg.Dominance, v => { _cfg.Dominance = v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Black threshold", new[] { 0.0, 4, 8, 16, 32 }, v => v.ToString(), _cfg.BlackThreshold, v => { _cfg.BlackThreshold = v; SaveCfg(); _tuningDirty = true; }));
            settings.DropDownItems.Add(PresetMenu("Exposure (legacy colour)", new[] { 1.0, 1.15, 1.35, 1.6, 2.0 }, v => v.ToString("0.00"), _cfg.Exposure, v => { _cfg.Exposure = v; SaveCfg(); _tuningDirty = true; }));
            settings.DropDownItems.Add(Tickbox("HDR compensation (legacy colour)", _cfg.HdrCompensation, v => { _cfg.HdrCompensation = v; SaveCfg(); _tuningDirty = true; }));
            settings.DropDownItems.Add(Tickbox("Adaptive smoothing", _cfg.AdaptiveSmoothing, v => { _cfg.AdaptiveSmoothing = v; SaveCfg(); }));
            settings.DropDownItems.Add(PresetMenu("Smoothing", new[] { 0.0, 0.25, 0.45, 0.7, 0.85 }, v => v.ToString("0.00"), _cfg.Smoothing, v => { _cfg.Smoothing = v; SaveCfg(); }));

            settings.DropDownItems.Add(Tickbox("Stream even if Govee Desktop runs", _cfg.StreamEvenIfGoveeDesktop, on =>
            {
                _cfg.StreamEvenIfGoveeDesktop = on;
                SaveCfg();
                if (on && !_running) Start(); // opted in -> start now
            }));
            settings.DropDownItems.Add(Tickbox("Kill Govee Desktop on start", _cfg.KillGoveeDesktop,
                on => { _cfg.KillGoveeDesktop = on; SaveCfg(); }));
            settings.DropDownItems.Add(Tickbox("Turn off with display", _cfg.PauseOnDisplayOff,
                on => { _cfg.PauseOnDisplayOff = on; SaveCfg(); }));
            
            settings.DropDownItems.Add("Allow in Windows Firewall", null, (s, e) => AllowFirewall());
            return settings;
        }

        private static ToolStripMenuItem Tickbox(string text, bool value, Action<bool> set)
        {
            var item = new ToolStripMenuItem(text) { Checked = value, CheckOnClick = true };
            item.CheckedChanged += (s, e) => set(item.Checked);
            return item;
        }

        // Radio-style preset list: the value matching current is ticked; picking one unticks the siblings.
        private static ToolStripMenuItem PresetMenu(string title, double[] values, Func<double, string> label, double current, Action<double> apply)
        {
            var parent = new ToolStripMenuItem(title);
            foreach (var value in values)
            {
                double v = value;
                var item = new ToolStripMenuItem(label(v)) { Checked = Math.Abs(v - current) < 1e-6 };
                item.Click += (s, e) =>
                {
                    foreach (ToolStripMenuItem sib in parent.DropDownItems) sib.Checked = false;
                    item.Checked = true;
                    apply(v);
                };
                parent.DropDownItems.Add(item);
            }
            return parent;
        }

        private void SaveCfg()
        {
            try { _cfg.Save(); } catch (Exception ex) { Log.Write("SaveCfg: " + ex.Message); }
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

        // auto = launched/resumed automatically. Manual start (tray toggle) passes false and always runs.
        // quiet = log failures only, no balloon (a retry follows).
        private void Start(bool auto = false, bool quiet = false)
        {
            if (_running || _hub.BlocksAmbient) return;

            if (_cfg.KillGoveeDesktop) KillGoveeDesktop();

            if (auto && !_cfg.StreamEvenIfGoveeDesktop && GoveeDesktopRunning())
            {
                Log.Write("GoveeDesktop is running -> not auto-streaming (tray Settings -> 'Stream anyway', or start manually)");
                SetStatus("Idle - Govee Desktop running");
                return;
            }

            try
            {
                string ip = ResolveDeviceIp();
                if (string.IsNullOrWhiteSpace(ip))
                {
                    Notify("No Govee device found. Set DeviceIp/DeviceMac in config.ini and check LAN Control is on.", quiet ? ToolTipIcon.Info : ToolTipIcon.Error);
                    return;
                }

                _lastIp = ip;
                _client = new GoveeClient(ip, _cfg.StretchToFit);
                _capture = ScreenCapture.Open(_cfg.MonitorIndex, _cfg.HdrWhiteNits);
                _client.Activate(_cfg.Brightness);

                _running = true;
                _worker = new Thread(Loop) { IsBackground = true, Name = "govee-stream" };
                _worker.Start();

                SetStatus("Streaming -> " + ip);
                Log.Write("Ambient light stream started.");
            }
            catch (Exception ex)
            {
                if (!quiet) Log.Write("Start failed: " + ex);   // quiet: Notify below logs the message, no stack trace per retry
                Notify("Start failed: " + ex.Message, quiet ? ToolTipIcon.Info : ToolTipIcon.Error);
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
                Notify("Locating Govee by MAC...", ToolTipIcon.Info);
                ip = DeviceLocator.FindByMac(mac);
                Log.Write(ip != null ? "Located " + _cfg.DeviceMac + " at " + ip
                                     : "MAC " + _cfg.DeviceMac + " not on LAN yet");
            }

            if (ip == null && !string.IsNullOrWhiteSpace(_cfg.DeviceIp))
                ip = _cfg.DeviceIp.Trim();

            if (ip == null)
            {
                Notify("Discovering Govee device...", ToolTipIcon.Info);
                var found = _cfg.DualBars ? GoveeClient.DiscoverAll().Find(d => d.sku == "H6047") : GoveeClient.Discover().GetValueOrDefault();
                if (!string.IsNullOrEmpty(found.ip)) { ip = found.ip; Log.Write("Discovered " + ip + " sku=" + found.sku); if (found.sku == "H6047") { _cfg.DualBars = true; _cfg.Save(); } }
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
            if (dirty) { try { _cfg.Save(); } catch { } }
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
            try {
                var found = GoveeClient.DiscoverAll().FindAll(d => d.sku == "H6047");
                if (found.Count != 1) { MessageBox.Show("Expected one H6047 controller; found " + found.Count + ". Set DeviceIp and DualBars=True in config.ini manually if needed."); return; }
                _cfg.DeviceIp = found[0].ip; _cfg.DeviceMac = ""; _cfg.DualBars = true;
                _cfg.Save();
                MessageBox.Show("Controller: " + _cfg.DeviceIp + ". Test bar segments to identify the physical order.");
                Start();
            } catch (Exception ex) { MessageBox.Show(ex.Message); }
        }

        private void TestBars()
        {
            if (!_cfg.DualBars) { MessageBox.Show("Configure H6047 controller first."); return; }
            bool resume = _running;
            Stop();
            try {
                string ip = ResolveDeviceIp();
                if (string.IsNullOrEmpty(ip)) throw new InvalidOperationException("No controller found.");
                using (var client = new GoveeClient(ip, _cfg.StretchToFit)) {
                    client.Activate(50); Thread.Sleep(1500); client.Activate(50);
                    try {
                        int n = _cfg.BarSegments * 2;
                        var rgb = new byte[n*3];
                        for (int i = 0; i < n; i++) rgb[i*3 + (i < n/2 ? 0 : 2)] = 255;
                        for (int k = 0; k < 20; k++) { client.SendColors(rgb,n); Thread.Sleep(100); }
                        for (int i = 0; i < n; i++) {
                            Array.Clear(rgb,0,rgb.Length); rgb[i*3 + 1] = 255;
                            Log.Write("Testing H6047 packet segment " + (i+1) + "/" + n);
                            for (int k = 0; k < 10; k++) { client.SendColors(rgb,n); Thread.Sleep(100); }
                        }
                    } finally { client.Deactivate(); }
                }
            } catch (Exception ex) { MessageBox.Show(ex.Message); }
            if (resume) Start();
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
            // the tray Settings menu changes gamma/saturation, so tuning takes effect without a restart.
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
                            Notify("Strip answers are blocked. Tray -> Settings -> Allow in Windows Firewall.", ToolTipIcon.Warning);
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
            if (string.IsNullOrWhiteSpace(_cfg.DeviceIp))
            {
                Notify("Set DeviceIp in config.ini before calibrating.", ToolTipIcon.Error);
                return;
            }
            bool was = _running;
            Stop();
            try
            {
                _cfg.Ccm = Program.RunWebCalibration(_cfg, Zones.Length, m => { Log.Write(m); SetStatus(m); });
                _cfg.Save();
                Notify("Calibration done - colour matrix saved.", ToolTipIcon.Info);
            }
            catch (Exception ex)
            {
                Log.Write("Calibrate: " + ex);
                Notify("Calibration failed: " + ex.Message, ToolTipIcon.Error);
            }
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
            Notify("Config reloaded", ToolTipIcon.Info);
        }

        private void OpenConfig()
        {
            try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Config.FilePath) { UseShellExecute = true }); }
            catch (Exception ex) { Notify("Cannot open config: " + ex.Message, ToolTipIcon.Error); }
        }

        private void Rediscover()
        {
            Stop();
            _cfg.DeviceIp = "";
            _cfg.Save();
            Start();
        }

        private void SetStatus(string text)
        {
            void Apply()
            {
                _statusItem.Text = text;
                _toggleItem.Text = _running ? "Stop ambient lights" : "Start ambient lights";
                _tray.Text = ("Light Control - " + text).Substring(0, Math.Min(63, ("Light Control - " + text).Length));
            }
            if (_tray.ContextMenuStrip.InvokeRequired) _tray.ContextMenuStrip.BeginInvoke((Action)Apply);
            else Apply();
        }

        // The strip answers status and scan on UDP 4002 as new packets, so Windows Firewall drops
        // them unless the exe has an inbound rule. A cancelled first-run firewall prompt leaves Block
        // rules, which win over Allow, so delete every rule for this exe first. The Allow covers all
        // inbound: the phone calibration page needs its HTTPS port too. One UAC prompt.
        private void AllowFirewall()
        {
            const string netsh = "netsh advfirewall firewall ";
            var prog = " program=\"" + Application.ExecutablePath + "\"";
            var args = "/c " + netsh + "delete rule name=all" + prog + " & " + netsh +
                "add rule name=GoveeDreamView dir=in action=allow profile=any" + prog;
            try
            {
                var p = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("cmd.exe", args)
                    { Verb = "runas", UseShellExecute = true, WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden });
                p.WaitForExit();
                Notify(p.ExitCode == 0 ? "Firewall rule added." : "Firewall rule failed, exit " + p.ExitCode,
                       p.ExitCode == 0 ? ToolTipIcon.Warning : ToolTipIcon.Error);
            }
            catch (System.ComponentModel.Win32Exception) { Log.Write("Firewall: admin prompt cancelled"); }
        }

        private void Notify(string msg, ToolTipIcon icon)
        {
            Log.Write(msg);
            if (icon == ToolTipIcon.Info || icon == ToolTipIcon.None) return;   // only surface warnings/errors as balloons
            _tray.BalloonTipTitle = "Light Control";
            _tray.BalloonTipText = msg;
            _tray.BalloonTipIcon = icon;
            _tray.ShowBalloonTip(2500);
        }

        private void ShowControlWindow()
        {
            if (_controlWindow == null)
            {
                _controlWindow = new Form
                {
                    Text = "Light Control",
                    Icon = _trayLogo,
                    StartPosition = FormStartPosition.CenterScreen,
                    ClientSize = new Size(365, 190),
                    FormBorderStyle = FormBorderStyle.FixedDialog,
                    MaximizeBox = false
                };
                var layout = new FlowLayoutPanel
                {
                    Dock = DockStyle.Fill,
                    Padding = new Padding(12),
                    FlowDirection = FlowDirection.TopDown,
                    WrapContents = false
                };
                var ambient = new Button { Width = 330, Height = 34 };
                var oled = new Button { Text = "Choose a GIF for the keyboard's screen", Width = 330, Height = 34 };
                var hide = new Button { Text = "Hide to tray", Width = 330, Height = 34 };
                var quit = new Button { Text = "Exit Light Control", Width = 330, Height = 34 };
                var refresh = new System.Windows.Forms.Timer { Interval = 500 };
                Action update = () => ambient.Text = _running ? "Stop ambient lights" : "Start ambient lights";
                ambient.Click += (s, e) => { Toggle(); update(); };
                oled.Click += (s, e) => ChooseOled();
#if LUMA_AGENT
                _controlWindow.Text = "Luma Lighting";
                hide.Text = "Advanced settings and calibration";
                hide.Click += (s, e) => _tray.ContextMenuStrip.Show(hide, 0, hide.Height);
                quit.Text = "Close settings";
                quit.Click += (s, e) => _controlWindow.Close();
#else
                hide.Click += (s, e) => _controlWindow.Close();
                quit.Click += (s, e) => ExitApp();
#endif
                refresh.Tick += (s, e) => update();
                _controlWindow.FormClosed += (s, e) => { refresh.Dispose(); _controlWindow = null; };
                layout.Controls.AddRange(new Control[] { ambient, oled, hide, quit });
                _controlWindow.Controls.Add(layout);
                update();
                refresh.Start();
            }
            _controlWindow.Show();
            _controlWindow.WindowState = FormWindowState.Normal;
            _controlWindow.Activate();
        }

        private void PlayOled()
        {
            try { _oled.Play(_cfg.OledGif ? OledScreen.Load(_cfg.OledFill) : null); }
            catch (Exception ex) { Log.Write("Keyboard screen: " + ex.Message); }
        }

        // Keeps a copy, so the GIF still plays when the file is moved or deleted.
        private void ChooseOled()
        {
            using (var pick = new OpenFileDialog { Title = "GIF for the keyboard's screen (128 x 40 fits exactly)", Filter = "GIF|*.gif" })
            {
                if (pick.ShowDialog() != DialogResult.OK) return;
                try
                {
                    var bytes = System.IO.File.ReadAllBytes(pick.FileName);
                    var gif = new OledGif(new System.IO.MemoryStream(bytes), _cfg.OledFill); // stops here if it is not a picture
                    System.IO.File.WriteAllBytes(OledScreen.OwnGif, bytes);
                    _cfg.OledGif = true; SaveCfg();
                    _oled.Play(gif);
                }
                catch (Exception ex) { MessageBox.Show("This GIF cannot be used: " + ex.Message, "Keyboard OLED"); }
            }
        }

        private void ExitApp()
        {
            SystemEvents.SessionSwitch -= OnSessionSwitch;
            SystemEvents.PowerModeChanged -= OnPowerModeChanged;
            _startupTimer?.Dispose();
            _launcherTimer.Dispose();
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
            _controlWindow?.Close();
            _tray.Visible = false;
            _tray.Dispose();
            _trayLogo?.Dispose();
            ExitThread();
        }
    }
}

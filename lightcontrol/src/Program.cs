using System;
using System.Collections.Generic;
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
                using (var scripts = new ScriptHost(home, new string[0], () => new TestScreen(args[2] + ".grey"), int.Parse(args[3]) + 100))
                using (var stream = new RoomStream(() => plain, _ => new TestScreen(), int.Parse(args[3]), usb, scripts))
                using (var hub = new LightHub(args[2], int.Parse(args[3]), int.Parse(args[4]), ips, stream, usb, scripts))
                using (new GameWatch(hub.Game, args[2] + ".game"))
                using (new LumaPipe(hub, args[1])) { hub.Shared = Environment.GetEnvironmentVariable("LIGHTCONTROL_TEST_SHARED") != null; hub.Settings = new LightSettings(new TestSettingsHost(plain), true); Thread.Sleep(1500); hub.Resume(); Thread.Sleep(Timeout.Infinite); }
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

        // The lights answer on UDP 4002 as new packets, so Windows Firewall drops them unless the exe has an inbound rule.
        // A cancelled first-run firewall prompt leaves Block rules, which win over Allow, so every rule for this exe goes
        // first. Run as administrator: Luma's panel starts this program once more for it, with --firewall.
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

    // A virus scanner or a backup may hold a file for a moment. That must not cost anybody their settings.
    internal static class Files
    {
        public static T Try<T>(Func<T> work, int ms = 3000)
        {
            for (var clock = System.Diagnostics.Stopwatch.StartNew(); ; Thread.Sleep(100))
                try { return work(); }
                catch (Exception ex) when ((ex is IOException || ex is UnauthorizedAccessException) && clock.ElapsedMilliseconds < ms) { }
        }
        public static string Read(string file) => Try(() => File.ReadAllText(file));
        public static void Write(string file, string text, int ms) => Try(() =>
        {
            File.WriteAllText(file + ".tmp", text);
            if (File.Exists(file)) File.Replace(file + ".tmp", file, null); else File.Move(file + ".tmp", file);
            return 0;
        }, ms);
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

    internal sealed class TrayApp : ApplicationContext, ISettingsHost
    {
#if !LUMA_AGENT
        private readonly NotifyIcon _tray; // only to close it: everything else is in Luma's lighting panel
#endif

        private readonly OledScreen _oled = new OledScreen();
        private Config _cfg;
        private readonly SteelSeriesService _steel = new SteelSeriesService();
        private bool _guarding;
        private readonly System.Windows.Forms.Timer _startupTimer;
        private readonly DisplayState _display;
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

        // --- ISettingsHost: Luma's lighting panel, from the pipe thread ---
        private readonly object _saving = new object();
        private volatile string _note = "";
        private int _notedAt;
        Config ISettingsHost.Cfg => _cfg;
        void ISettingsHost.Save() => SaveCfg();
        string ISettingsHost.Note => unchecked(Environment.TickCount - _notedAt) < 120000 ? _note : "";
        private void Note(string text) { _note = (text ?? "").Split('\r', '\n')[0]; _notedAt = Environment.TickCount; }
        string ISettingsHost.Info(string what) => what == "headers" ? ((_usb.Find(AuraBoard.Key) as AuraBoard)?.Headers ?? 0).ToString() : what == "screen" ? _oled.Status : _guarding || !_cfg.SteelSeriesProtection ? _steel.Status : "Not needed now";
        bool ISettingsHost.Has(string what) => what == "keyboard" ? _cfg.OledGif || _usb.Find(OledScreen.Keyboard)?.Present == true
            : what == "board" ? _usb.Find(AuraBoard.Key)?.Present == true
            : _usb.Find(Rival5.Key)?.Present == true || _hub.Owns(Rival5.Key);
        IEnumerable<(string Id, string Name, int Count)> ISettingsHost.Lamps => _hub.Long();
        private volatile bool _counted;
        void ISettingsHost.Segments(string id, int n) => _counted = _hub.Count(id, n);
        void ISettingsHost.Changed(string what)
        {
            Note("");
            if (what.StartsWith("lamp:")) { Note(_counted ? "Fits: all lit, one red at the end. Dark or old colors: too few. No red: too many." : "Saved. Show an effect on this light to see whether it fits."); return; }
            if (what.StartsWith("leds") || what.StartsWith("kind")) { FitFans(); CountFans(); return; }
            _ui.Post(_ =>
            {
                if (what == "gif" || what == "fit") PlayOled();
                else if (what == "steel") GuardMouse();
            }, null);
        }
        void ISettingsHost.Do(string action, string path)
        {
            if (action == "choose") { ChooseOled(path); return; }
            if (action == "count") { CountFans(); return; }
            Note("");
            _ui.Post(_ => { if (action == "edit") OpenConfig(); else if (action == "reload") ReloadConfig(); }, null);
        }

        public TrayApp()
        {
            _cfg = Config.Load();

#if !LUMA_AGENT
            _tray = new NotifyIcon { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath), Text = "Light Control", Visible = true, ContextMenuStrip = new ContextMenuStrip() };
            _tray.ContextMenuStrip.Items.Add("Exit", null, (s, e) => ExitApp());
#endif
            _ui = SynchronizationContext.Current ?? new WindowsFormsSynchronizationContext();
            _usb = new UsbLights(new ApexPro(), new Rival5(), new AuraBoard());
            FitFans();
            _scripts = new ScriptHost(Config.DataDirectory, new[] { System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "WhirlwindFX", "Effects") },
                () => ScreenCapture.Open(_cfg.HdrWhiteNits), EventServer.Port);
            _stream = new RoomStream(() => _cfg, c => ScreenCapture.Open(c.HdrWhiteNits), usb: _usb, scripts: _scripts);
            _rearm = new System.Threading.Timer(_ => _stream.Rearm(all: false));
            _hub = new LightHub(System.IO.Path.Combine(Config.DataDirectory, "lights.json"), stream: _stream, usb: _usb, scripts: _scripts);
            _hub.Owned = () => _ui.Post(_ => GuardMouse(), null);
            _hub.Settings = new LightSettings(this, OledScreen.Offered);
            _pipe = new LumaPipe(_hub);
#if LUMA_AGENT
            _hub.Shared = true;
            _agent = new SessionAgent(_hub, _ui);
            _games = new GameWatch(name => {
                _agent.Activity.GameChanged(name, _games.GamePid);
                _hub.Game(name);
            });
#else
            _games = new GameWatch(_hub.Game);
#endif

            SystemEvents.PowerModeChanged += OnPowerModeChanged;
            _display = new DisplayState();
            _display.Changed += on => _oled.Sleep(!on);
#if LUMA_AGENT
            _display.Changed += _agent.Activity.Screens;
#endif

            GuardMouse();
            _startupTimer = new System.Windows.Forms.Timer { Interval = 1500 };
            _startupTimer.Tick += (s, e) => { _startupTimer.Stop(); PlayOled(); _hub.Resume(); };
            _startupTimer.Start();
        }

        // After sleep a lamp has left the stream mode, without saying so.
        private void OnPowerModeChanged(object sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode != PowerModes.StatusChange) _hub.Away();
            if (e.Mode != PowerModes.Resume) return;
            _usb.Reset();
            _stream.Rearm(); _rearm.Change(15000, Timeout.Infinite); // again once the network is back
        }

        // The helper only keeps SteelSeries Engine from writing to the mouse, so it runs only while Luma lights the mouse.
        private void GuardMouse()
        {
            bool on = _cfg.SteelSeriesProtection && _hub.Owns(Rival5.Key);
            if (on != _guarding) _steel.SetEnabled(_guarding = on);
        }

        private void SaveCfg()
        {
            lock (_saving) try { _cfg.Save(); } catch (Exception ex) { Log.Write("SaveCfg: " + ex.Message); }
        }

        private void FitFans() => (_usb.Find(AuraBoard.Key) as AuraBoard)?.Fit(_cfg.Headers);
        private void CountFans() => Note((_usb.Find(AuraBoard.Key) as AuraBoard)?.Count() == true
            ? "Fits: one fan lit, one LED red. Dark LEDs: too few. No red or a second fan lit: too many."
            : "Turn the mainboard's light on first, then the count shows on it.");

        private void ReloadConfig()
        {
            _cfg = Config.Load();
            FitFans();
            GuardMouse();
            PlayOled();
            Note("Read again");
        }

        private void OpenConfig()
        {
            try { Process.Start(new ProcessStartInfo(Config.FilePath) { UseShellExecute = true }); }
            catch (Exception ex) { Tell("Cannot open config.ini: " + ex.Message); }
        }

        private void Tell(string msg) { Log.Write(msg); Note(msg); }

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
            catch (Exception ex) { Tell("This GIF cannot be used: " + ex.Message); }
        }

        private void ExitApp()
        {
            SystemEvents.PowerModeChanged -= OnPowerModeChanged;
            _startupTimer.Dispose();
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
            _steel.Dispose();
            _display.Dispose();
            _oled.Dispose();
#if !LUMA_AGENT
            _tray.Visible = false;
            _tray.Dispose();
#endif
            ExitThread();
        }
    }
}

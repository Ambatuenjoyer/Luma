using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;

namespace GoveeDreamView
{
    internal sealed class SessionAgent : IDisposable
    {
        private readonly LightHub hub;
        private readonly LumaPipe pipe;
        private readonly DisplayPages displays;
        private readonly PairingPrompt pairing;
        internal readonly Activity Activity = new Activity();
        private readonly int session = Process.GetCurrentProcess().SessionId;
        private readonly Dictionary<string, Process> launched = new Dictionary<string, Process>();
        private readonly Stopwatch clock = Stopwatch.StartNew();
        private long checkedAt = -30000;
        private object[] running;
        private int confirming, generation;
        private void DisplaysChanged(object sender, EventArgs e) => Interlocked.Increment(ref generation);

        public SessionAgent(LightHub lights, SynchronizationContext ui)
        {
            hub = lights;
            displays = new DisplayPages(ui, () => Tell(26));
            var devices = new DevicePages();
            hub.Pages = q => (q["id"] as string).StartsWith("displays") ? displays.Ask(q) : devices.Handle(q);
            pairing = new PairingPrompt(ui);
            Microsoft.Win32.SystemEvents.DisplaySettingsChanged += DisplaysChanged;
            pipe = new LumaPipe("Luma.Agent.v1." + session, Handle);
        }

        private object[] Apps()
        {
            lock (clock)
            {
                if (clock.ElapsedMilliseconds - checkedAt < 15000) return running;
                var list = new List<object>();
                foreach (var p in Process.GetProcesses())
                using (p)
                {
                    try {
                        if (p.SessionId == session && p.MainWindowHandle != IntPtr.Zero)
                            list.Add(new { pid = p.Id, name = p.ProcessName });
                    } catch (Exception) { } // exited or inaccessible
                }
                checkedAt = clock.ElapsedMilliseconds;
                return running = list.ToArray();
            }
        }

        // Local configuration only. No path, command line or shell verb crosses the API.
        private static Dictionary<string, string> Approved()
        {
            string file = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Luma", "core", "apps.json");
            var entries = new Dictionary<string, string>();
            if (File.Exists(file))
            {
                var raw = new JavaScriptSerializer().Deserialize<Dictionary<string, string>>(File.ReadAllText(file));
                foreach (var entry in raw)
                {
                    var path = entry.Value;
                    if (path != null && path.Length > 3 && char.IsLetter(path[0]) && path[1] == ':' &&
                        path[2] == '\\' && path.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) && File.Exists(path))
                        entries[entry.Key] = Path.GetFullPath(path);
                }
            }
            return entries;
        }

        private object Handle(Dictionary<string, object> q)
        {
            try
            {
                string op = q["op"] as string;
                string id = q.TryGetValue("id", out var entry) ? entry as string : null;
                if ((op == "app.close" || op == "system.restart" || op == "system.shutdown" || op == "system.sleep")
                    && (!q.TryGetValue("confirm", out var flag) || !(flag is bool yes && yes)))
                    return new { error = "confirmation_required" };
                switch (op)
                {
                    case "outputs.sync": displays.Sync(q); return new { accepted = true };
                    case "outputs.take": return displays.Take();
                    case "outputs.done": displays.Done(q); return new { accepted = true };
                    case "snapshot":
                        var lights = hub.Handle(new Dictionary<string, object> { ["op"] = "list" });
                        string[] allowed;
                        try { allowed = Approved().Keys.ToArray(); } catch { allowed = null; }
                        return new {
                            display_generation = Volatile.Read(ref generation),
                            uptime = Activity.GetTickCount64() / 1000, apps = Apps(), allowed,
                            hotkeys = Hotkeys.Read().Select(h => new { id = h.Key, h.Value.name, h.Value.keys }).ToArray(),
                            wallpaper = DesktopPicture.Id(),
                            activity = Activity.Read(Convert.ToInt64(q["after"]), q["epoch"] as string),
                            lighting = new { scene = lights["scene"], dirty = lights["dirty"], scenes = lights["scenes"], lights = Lamps(lights) },
                            hands = hub.Hands, lamps = hub.Heard()
                        };
                    case "pairing.ask":
                        pairing.Ask(id, q["name"] as string, q["number"] as string, Convert.ToInt32(q["seconds"]));
                        return new { accepted = true };
                    case "pairing.answer": return new { answer = pairing.Answer(id) };
                    case "pairing.drop": pairing.Drop(id); return new { accepted = true };
                    case "app.icon":
                        var png = ProgramIcon.Read(Convert.ToInt32(q["pid"]));
                        return png == null ? new { error = "no_icon" } : (object)new { png };
                    case "wallpaper":
                        var background = DesktopPicture.Save();
                        return background == null ? new { error = "no_wallpaper" } : (object)new { id = background };
                    case "lighting.apply":
                        var result = hub.Handle(new Dictionary<string, object> { ["op"] = "scene.apply", ["id"] = id }, q.TryGetValue("hand", out var hand) && hand is true);
                        return new { scene = result["scene"], dirty = result["dirty"] };
                    case "lighting.set":
                        var change = new Dictionary<string, object>((Dictionary<string, object>)q["light"]) { ["id"] = id };
                        change["op"] = "set";
                        bool settings = change.TryGetValue("settings", out var values), shared = change.TryGetValue("shared", out var common) && common is true;
                        change.Remove("settings"); change.Remove("shared");
                        try
                        {
                            if (change.Count > 2) hub.Handle(change, true);
                            if (settings || shared) LampEffect.Set(hub, id, values as Dictionary<string, object>, shared);
                            return new { lights = Lamps(hub.Handle(new Dictionary<string, object> { ["op"] = "list" })) };
                        }
                        catch (ArgumentException) { return new { error = "unknown_light_or_effect" }; }
                    case "lighting.effect":
                        try { return LampEffect.Describe(hub, id); }
                        catch (ArgumentException) { return new { error = "unknown_light_or_effect" }; }
                    case "lamps.plan": return hub.Handle(q);
                    case "lamps.take": hub.Handle(q); return new { accepted = true };
                    case "lighting.again": // an automation that was in the way has ended
                        hub.Again(((System.Collections.IEnumerable)q["ids"]).Cast<string>());
                        return new { accepted = true };
                    case "lighting.effects":
                        var known = (IEnumerable<Dictionary<string, object>>)hub.Handle(new Dictionary<string, object> { ["op"] = "effects" })["effects"];
                        return new { effects = GoveeDreamView.RoomStream.Effects.Select(e => new { id = e, name = char.ToUpperInvariant(e[0]) + e.Substring(1), favorite = false })
                            .Concat(known.Select(e => new { id = GoveeDreamView.RoomStream.ScriptMark + e["id"], name = (string)e["title"], favorite = (bool)e["favorite"] })).ToList() };
                    case "lighting.settings":
                        // The settings are pages of Luma's own lighting panel, so the shell has to run.
                        if (!Tell(10)) return new { error = "shell_unavailable" };
                        return new { requested = true };
                    case "app.launch":
                        lock (launched)
                        {
                            if (!Approved().TryGetValue(id, out string path)) return new { error = "not_approved" };
                            if (launched.TryGetValue(id, out var previous))
                            {
                                if (!previous.HasExited) return new { error = "already_running" };
                                previous.Dispose(); launched.Remove(id);
                            }
                            var child = Process.Start(new ProcessStartInfo(path) {
                                WorkingDirectory = Path.GetDirectoryName(path), UseShellExecute = false });
                            // Hold the original process handle. Never terminate by name or recycled PID.
                            _ = child.Handle;
                            launched[id] = child;
                            return new { pid = child.Id };
                        }
                    case "app.close":
                        lock (launched)
                        {
                            if (!launched.TryGetValue(id, out var process) || process.HasExited)
                                return new { error = "not_owned" };
                            if (!process.CloseMainWindow()) return new { error = "close_refused" };
                            return new { requested = true };
                        }
                    case "media.toggle": case "media.next": case "media.previous":
                        byte key = (byte)(op == "media.toggle" ? 179 : op == "media.next" ? 176 : 177);
                        keybd_event(key, 0, 0, UIntPtr.Zero);
                        keybd_event(key, 0, 2, UIntPtr.Zero);
                        return new { requested = true };
                    case "display.sleep": MonitorsOff.Soon(); return new { requested = true };
                    case "hotkey.press":
                        string refused = Hotkeys.Press(id);
                        return refused == null ? new { requested = true } : (object)new { error = refused };
                    case "system.sleep": case "system.restart": case "system.shutdown":
                        if (Interlocked.Exchange(ref confirming, 1) != 0) return new { error = "busy" };
                        try
                        {
                            // Core sets this for a device that was given the right to sleep, and for nothing else.
                            bool given = op == "system.sleep" && q.TryGetValue("approved", out var may) && may is bool right && right;
                            if (!given && !Confirm(op)) return new { error = "declined" };
                            if (op == "system.sleep")
                            {
                                ThreadPool.QueueUserWorkItem(_ => Application.SetSuspendState(PowerState.Suspend, false, false));
                                return new { requested = true };
                            }
                            using var command = Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "shutdown.exe"),
                                op == "system.restart" ? "/r /t 0" : "/s /t 0") {
                                UseShellExecute = false, CreateNoWindow = true });
                            if (!command.WaitForExit(2000) || command.ExitCode != 0) return new { error = "power_failed" };
                            return new { requested = true };
                        }
                        finally { Volatile.Write(ref confirming, 0); }
                    default: return new { error = "unknown_command" };
                }
            }
            catch (Exception ex) { Log.Write("Agent: " + ex.GetType().Name); return new { error = "agent_failed" }; }
        }

        // What a tablet needs to show a lamp. `own` is false for a light on USB that nobody has given to Luma yet,
        // and `busy` names another program that drives it.
        private static object Lamps(Dictionary<string, object> hub) => ((IEnumerable<Dictionary<string, object>>)hub["devices"]).Select(d =>
        {
            var look = (Dictionary<string, object>)d["look"];
            return new { id = d["id"], name = d["name"], icon = d["icon"], online = d["online"], usb = d["usb"], own = d["own"], busy = d["busy"],
                on = look["on"], brightness = look["brightness"], color = look["color"], kelvin = look["kelvin"], ambient = look["ambient"], effect = look["effect"], effect_name = look["effectName"] };
        }).ToList();

        // Opens a page or shows a notice in the shell: WM_OPEN in shell/main.cpp.
        private static bool Tell(int what)
        {
            var shell = FindWindow("LumaHub", null);
            return shell != IntPtr.Zero && PostMessage(shell, 0x8000 + 21, (IntPtr)what, IntPtr.Zero);
        }

        private static bool Confirm(string op)
        {
            using var form = new Form { Text = "Luma power request", TopMost = true,
                StartPosition = FormStartPosition.CenterScreen, Width = 390, Height = 155, MaximizeBox = false };
            var ok = new Button { Text = "Allow", Left = 170, Top = 65, DialogResult = DialogResult.OK };
            var cancel = new Button { Text = "Cancel", Left = 260, Top = 65, DialogResult = DialogResult.Cancel };
            form.Controls.Add(new Label { Left = 15, Top = 15, Width = 350, Height = 45,
                Text = "Allow " + op + " on this PC? Unsaved work may be lost." });
            form.Controls.Add(cancel); form.Controls.Add(ok); form.CancelButton = cancel; form.AcceptButton = cancel;
            using var timeout = new System.Windows.Forms.Timer { Interval = 12000 };
            timeout.Tick += (_, __) => form.Close();
            timeout.Start();
            return form.ShowDialog() == DialogResult.OK;
        }

        [DllImport("user32.dll")] private static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr FindWindow(string cls, string title);
        [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
        public void Dispose()
        {
            Microsoft.Win32.SystemEvents.DisplaySettingsChanged -= DisplaysChanged;
            pipe.Dispose(); Activity.Dispose(); displays.Dispose(); pairing.Dispose();
            lock (launched) foreach (var p in launched.Values) p.Dispose();
        }
    }
}

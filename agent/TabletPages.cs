using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // "Tablets it manages" under "Analytics server": what Luma Server does on a tablet for this PC. Core hands it on.
    internal sealed partial class DevicePages
    {
        private static readonly (string Name, int Value)[] Lights = { ("10%", 10), ("25%", 25), ("50%", 50), ("75%", 75), ("100%", 100) };
        private static readonly (string Name, int Value)[] Sizes = { ("Smaller", 85), ("Normal", 100), ("Larger", 115), ("Very large", 130) };
        private static readonly (string Name, int Value)[] Waits = { ("1 minute", 1), ("2 minutes", 2), ("5 minutes", 5), ("10 minutes", 10), ("30 minutes", 30) };
        private const string AskedTablet = "server.tablet:", TabletApps = "server.tablet.apps:", TabletApp = "server.tablet.app:", TabletSettings = "server.tablet.settings:";

        private static string Reason(string error)
        {
            switch (error)
            {
                case "tablet_away": return "the tablet is not reachable. Open Luma on it.";
                case "busy": return "the tablet is still busy.";
                case "needed": return "the tablet needs this app.";
                case "not_an_app": return "that is not an app file.";
                case "invalid_file": return "only .apk files up to 512 MB work.";
                case "install_failed_version_downgrade": return "a newer version is there already.";
                case "install_failed_update_incompatible": return "the app there comes from somebody else. Remove it first.";
                case "install_failed_insufficient_storage": return "the tablet is full.";
                case "install_failed_no_matching_abis": return "the app is made for another processor.";
                case "install_failed_older_sdk": return "the app needs a newer Android.";
                case "install_failed_missing_split": return "this is only a part of an app.";
                default: return error.Replace('_', ' ') + ".";
            }
        }

        private static string LastOf(Row tablet)
        {
            var last = Part(tablet, "last");
            if (TextOf(tablet, "busy") != "") return TextOf(tablet, "busy") + ": in progress.";
            if (last == null) return "";
            return TextOf(last, "what") + ": " + (TextOf(last, "error") == "" ? "done." : Reason(TextOf(last, "error")));
        }

        private static string State(Row tablet) => Flag(tablet, "online") ? "connected" : "not reachable";
        private static Row[] AppsOf(Row tablet) => Rows(Part(tablet, "seen"), "apps").ToArray();
        // "tab:com.example" in the page of one app.
        private static string[] Parts(string id) => id.Substring(id.IndexOf(':') + 1).Split(new[] { ':' }, 2);

        private string TabletPage(string id, List<Row> rows)
        {
            const string title = "Tablets it manages";
            if (id == "server.tablets")
            {
                var all = Ask("GET", "server/tablets");
                if (Refused(all, rows)) return title;
                rows.AddRange(Rows(all, "items").Select(t => Item("page", AskedTablet + TextOf(t, "id"), TextOf(t, "model"), null, State(t))));
                if (rows.Count == 0) rows.Add(Item("text", "", "None yet"));
                Warning = rows.Count > 1 ? "" : "To add one, open Luma's settings on the tablet and choose Let Luma Server manage this tablet.";
                return title;
            }
            var parts = Parts(id);
            var tablet = Ask("GET", "server/tablets/" + parts[0]);
            if (TextOf(tablet, "error") == "unknown_tablet") { rows.Add(Item("text", "", "No longer managed")); return title; }
            if (Refused(tablet, rows)) return title;
            var seen = Part(tablet, "seen");
            var name = TextOf(tablet, "model");
            Warning = LastOf(tablet);
            var apps = AppsOf(tablet);

            if (id.StartsWith(TabletApps))
            {
                rows.AddRange(apps.Select(a => Item("page", TabletApp + parts[0] + ":" + TextOf(a, "id"), TextOf(a, "name"), null, Flag(a, "on") ? Flag(a, "own") ? "Installed" : "Came with the tablet" : "Switched off")));
                if (apps.Length == 0) rows.Add(Item("text", "", "The tablet", State(tablet)));
                return "Apps";
            }
            if (id.StartsWith(TabletApp))
            {
                var app = apps.FirstOrDefault(a => parts.Length > 1 && TextOf(a, "id") == parts[1]);
                if (app == null) { rows.Add(Item("text", "", "No longer there")); return "App"; }
                bool needed = Flag(app, "needed");
                rows.Add(Item("text", "", "Technical name", TextOf(app, "id")));
                if (Flag(app, "on")) rows.Add(Item("button", "open", "Open it on the tablet"));
                if (!Flag(app, "on")) rows.Add(Item("button", "enable", "Switch on"));
                else if (!needed) rows.Add(Item("button", "disable", "Switch off"));
                if (Flag(app, "own") && !needed) rows.Add(Item("button", "remove", "Remove, with its data"));
                if (needed) Warning = "The tablet needs this app, so it cannot be switched off.";
                return TextOf(app, "name");
            }
            if (id.StartsWith(TabletSettings))
            {
                if (seen == null) { rows.Add(Item("text", "", "The tablet", State(tablet))); return "Settings"; }
                void Pick(string key, string label, (string Name, int Value)[] choices)
                {
                    var now = seen.TryGetValue(key, out var v) && v != null ? Convert.ToDouble(v) : double.NaN;
                    var near = double.IsNaN(now) ? "" : choices.OrderBy(c => Math.Abs(c.Value - now)).First().Name;
                    rows.Add(Item("combobox", key, label, near, "", choices.Select(c => c.Name).ToArray()));
                }
                Pick("brightness", "Brightness", Lights);
                rows.Add(Item("boolean", "auto_brightness", "Follow the light in the room", Flag(seen, "auto_brightness")));
                Pick("timeout", "Screen off after", Waits);
                Pick("size", "Size of everything", Sizes);
                rows.Add(Item("boolean", "dark", "Dark theme", Flag(seen, "dark")));
                rows.Add(Item("boolean", "animations", "Animations", Flag(seen, "animations")));
                rows.Add(Item("boolean", "rotate", "Turn with the tablet", Flag(seen, "rotate")));
                if (seen.ContainsKey("lock")) rows.Add(Item("boolean", "lock", "Lock screen", Flag(seen, "lock")));
                return "Settings";
            }
            if (!id.StartsWith(AskedTablet)) throw new ArgumentException("Unknown page.");

            var sending = Ask("GET", "server/sending");
            if (TextOf(sending, "tablet") == parts[0])
            {
                if (Flag(sending, "busy")) Warning = TextOf(sending, "name") + ": on its way to the server.";
                else if (TextOf(sending, "error") != "") Warning = TextOf(sending, "name") + ": " + Reason(TextOf(sending, "error"));
            }
            var battery = TextOf(seen, "battery");
            rows.Add(Item("text", "", "Tablet", State(tablet) + (Flag(tablet, "online") && battery != "" ? ", " + battery + "%" : "")));
            if (!Flag(tablet, "online") && Warning == "") Warning = "Open Luma on the tablet, it then connects again.";
            rows.Add(Item("file", "apk", "Install an app file"));
            rows.Add(Item("page", TabletApps + parts[0], "Apps", null, Count(apps.Length, "app", "apps")));
            rows.Add(Item("page", TabletSettings + parts[0], "Settings", null, "Brightness, size and more"));
            rows.Add(Item("boolean", "auto", "Keep Luma up to date there", Flag(tablet, "auto")));
            rows.Add(Item("button", "screen_off", "Turn its screen off"));
            rows.Add(Item("button", "restart", "Restart it"));
            rows.Add(Item("button", "end", "Stop managing it"));
            return name;
        }

        // Said by the page itself once it is done: the tablet may need longer than this answer.
        private void Tablet(string id, object what)
        {
            var reply = Ask("POST", "server/tablets/" + id, what);
            if (reply == null) Tell("Luma Core does not answer.");
            else if (TextOf(reply, "error") != "") Tell("That did not work: " + Reason(TextOf(reply, "error")));
            else notedOn = "";
        }

        private void SetTablet(string id, Row values)
        {
            if (values == null || values.Count != 1) throw new ArgumentException("One value is needed.");
            var one = values.First();
            var tablet = Parts(id)[0];
            if (one.Value is bool on)
            {
                bool known = id.StartsWith(AskedTablet) ? one.Key == "auto" : id.StartsWith(TabletSettings) && new[] { "auto_brightness", "dark", "animations", "rotate", "lock" }.Contains(one.Key);
                if (!known) throw new ArgumentException("Unknown setting.");
                Tablet(tablet, new { op = one.Key, on });
                return;
            }
            var choices = !id.StartsWith(TabletSettings) ? null : one.Key == "brightness" ? Lights : one.Key == "size" ? Sizes : one.Key == "timeout" ? Waits : null;
            var chosen = choices?.Where(c => c.Name == one.Value as string).ToArray();
            if (chosen == null || chosen.Length == 0) throw new ArgumentException("Unknown choice.");
            Tablet(tablet, new { op = one.Key, value = chosen[0].Value });
        }

        private bool DoTablet(string id, string key, string path)
        {
            var parts = Parts(id);
            if (id.StartsWith(TabletApp) && parts.Length > 1 && new[] { "open", "enable", "disable", "remove" }.Contains(key)) Tablet(parts[0], new { op = key, app = parts[1] });
            else if (id.StartsWith(AskedTablet) && (key == "restart" || key == "screen_off")) Tablet(parts[0], new { op = key });
            else if (id.StartsWith(AskedTablet) && key == "end") Did(Ask("DELETE", "server/tablets/" + parts[0]), "Luma Server no longer manages this tablet.");
            else if (id.StartsWith(AskedTablet) && key == "apk")
            {
                var reply = Ask("POST", "server/tablets/" + parts[0] + "/app", new { path });
                var name = Path.GetFileNameWithoutExtension(path);
                Tell(reply == null ? "Luma Core does not answer." : TextOf(reply, "error") != "" ? name + ": " + Reason(TextOf(reply, "error")) : name + " is on its way to the tablet");
                return true;
            }
            else throw new ArgumentException("Unknown action.");
            return false;
        }
    }
}

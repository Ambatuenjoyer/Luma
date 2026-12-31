using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // "Games and rules" in Luma's settings: what happens by itself. Core keeps the rules and carries them out, see
    // "Automation" in docs/CORE.md. What only its API can make is kept as it is when a rule is changed here.
    internal sealed partial class DevicePages
    {
        private static readonly (string Trigger, string Name)[] Triggers = {
            ("game.started", "A game starts"), ("game.ended", "A game closes"), ("system.resume", "The PC wakes up"),
            ("time", "At a time"), ("unusual", "Something unusual happens"), ("manual", "Only when I press Run now") };
        private static readonly (string Name, int[] Days)[] DayChoices = {
            ("Every day", new int[0]), ("Monday to Friday", new[] { 1, 2, 3, 4, 5 }), ("At the weekend", new[] { 6, 7 }) };
        private static readonly (string Name, string From, string To)[] Hours = {
            ("At any time", "", ""), ("By day, 7 to 18", "07:00", "18:00"), ("Evening, 18 to 23", "18:00", "23:00"), ("Night, 23 to 7", "23:00", "07:00") };
        // The steps that have a page here, and what it is called there.
        private static readonly (string Op, string Label, string None)[] Picks = {
            ("display.apply", "Display profile", "Leave it"), ("audio.select", "Sound output", "Leave it"),
            ("lighting.apply", "Light scene", "Leave it"), ("app.launch", "Open a program", "None"), ("script.run", "Run a script", "None") };

        private Row[] gameList;
        private DateTime gamesAt;

        private static Row Rule(string id) => Rows(Ask("GET", "routines"), "items").FirstOrDefault(r => TextOf(r, "id") == id);
        private static Row Step(Row rule, string op) => Rows(rule, "steps").FirstOrDefault(s => TextOf(s, "op") == op);
        private static Row Part(Row row, string key) => row != null && row.TryGetValue(key, out var v) ? v as Row : null;
        private static bool OfGame(Row rule) => TextOf(rule, "trigger").StartsWith("game.");

        private static string RuleName(Row rule)
        {
            string game = TextOf(rule, "name");
            if (game == "") game = TextOf(rule, "game");
            switch (TextOf(rule, "trigger"))
            {
                case "game.started": return game == "" ? "Any game starts" : game;
                case "game.ended": return game == "" ? "Any game closes" : game + " closes";
                case "time": return "At " + TextOf(rule, "time");
                case var t: return Triggers.FirstOrDefault(x => x.Trigger == t).Name ?? t;
            }
        }

        private static string Shown(Row state, string op, string value)
        {
            Row found = null;
            if (op == "audio.select") found = Rows(Part(state, "audio"), "devices").FirstOrDefault(d => TextOf(d, "id") == value);
            else if (op == "lighting.apply") found = Rows(Part(state, "lighting"), "scenes").FirstOrDefault(s => TextOf(s, "id") == value);
            else return op == "display.apply" ? value : value.Replace('-', ' ').Replace('_', ' ');
            return found == null ? "Not there at the moment" : TextOf(found, "name");
        }

        private static string Does(Row state, Row rule)
        {
            var all = Rows(rule, "steps").Select(s => TextOf(s, "op") == "volume.set" ? "volume " + TextOf(s, "value") : TextOf(s, "id") == "" ? TextOf(s, "op") : Shown(state, TextOf(s, "op"), TextOf(s, "id"))).ToArray();
            return (Flag(rule, "off") ? "Off. " : "") + (all.Length == 0 ? "Does nothing yet" : string.Join(", ", all));
        }

        private string RulePage(string id, List<Row> rows)
        {
            Row reply = Ask("GET", "state"), state = Part(reply, "state");
            if (state == null) { rows.Add(Item("text", "", "Luma Core", "does not answer")); return "Games and rules"; }
            if (id == "rules")
            {
                bool on = Flag(Part(state, "settings"), "automation");
                var all = Rows(Ask("GET", "routines"), "items").ToArray();
                Warning = !on ? "All rules rest." : all.Length == 0 ? "For example: a game gets its display profile and sound output, and afterwards everything goes back." : "";
                rows.Add(Item("boolean", "automation", "Rules are on", on));
                rows.AddRange(all.Select(r => Item("page", "rules.one:" + TextOf(r, "id"), RuleName(r), null, Does(state, r))));
                rows.Add(Item("button", "game", "Add settings for a game"));
                rows.Add(Item("button", "rule", "Add another rule"));
                return "Games and rules";
            }
            var pick = id.StartsWith("rules.pick:") ? id.Substring(11).Split(new[] { ':' }, 2) : null;
            var rule = Rule(pick != null ? pick[0] : id.StartsWith("rules.one:") ? id.Substring(10) : throw new ArgumentException("Unknown page."));
            if (rule == null) { rows.Add(Item("text", "", "This rule is gone")); return "Rule"; }
            if (pick != null) return PickPage(rows, state, rule, pick[1]);

            string own = TextOf(rule, "id"), trigger = TextOf(rule, "trigger");
            string To(string what) => "rules.pick:" + own + ":" + what;
            rows.Add(Item("boolean", "on", "On", !Flag(rule, "off")));
            rows.Add(Item("page", To("trigger"), "When", null, Triggers.FirstOrDefault(t => t.Trigger == trigger).Name ?? trigger));
            if (OfGame(rule)) rows.Add(Item("page", To("game"), "Game", null, TextOf(rule, "game") == "" ? "Any" : TextOf(rule, "name") != "" ? TextOf(rule, "name") : TextOf(rule, "game")));
            if (trigger == "time")
            {
                var at = TextOf(rule, "time").Split(':');
                rows.Add(Slider("hour", "Hour", int.Parse(at[0], CultureInfo.InvariantCulture), 23, 1));
                rows.Add(Slider("minute", "Minute", int.Parse(at[1], CultureInfo.InvariantCulture), 55, 5));
            }
            if (trigger != "manual")
            {
                rows.Add(Choice("days", "Days", DaysOf(rule), DayChoices.Select(d => d.Name)));
                if (trigger != "time") rows.Add(Choice("hours", "Time", HoursOf(rule), Hours.Select(h => h.Name)));
            }
            foreach (var p in Picks) rows.Add(Item("page", To(p.Op), p.Label, null, Step(rule, p.Op) is Row s ? Shown(state, p.Op, TextOf(s, "id")) : p.None));
            var volume = Step(rule, "volume.set");
            rows.Add(Item("boolean", "loud", "Set the volume", volume != null));
            if (volume != null) rows.Add(Slider("volume", "Volume (%)", Convert.ToInt32(volume["value"]), 100, 1));
            if (trigger == "game.started")
            {
                rows.Add(Item("boolean", "back", "Put it back after the game", Flag(rule, "back")));
                if (Flag(rule, "back") && Step(rule, "display.apply") != null && TextOf(Part(state, "display"), "active") == "")
                    Warning = "Your displays are in no saved profile now. Save the usual one under Displays, or Luma cannot bring it back.";
            }
            int others = Rows(rule, "steps").Count(s => TextOf(s, "op") != "volume.set" && Picks.All(p => p.Op != TextOf(s, "op")));
            if (others > 0) rows.Add(Item("text", "", "Other steps", others.ToString(CultureInfo.InvariantCulture)));
            if (trigger == "manual") rows.Add(Item("button", "run", "Run now"));
            rows.Add(Item("button", "delete", "Delete this rule"));
            return RuleName(rule);
        }

        private static Row Slider(string key, string label, int value, int max, int step)
        {
            var row = Item("number", key, label, value);
            row["max"] = max; row["step"] = step;
            return row;
        }
        private const string Own = "As set elsewhere";
        private static Row Choice(string key, string label, string value, IEnumerable<string> values) =>
            Item("combobox", key, label, value, "", (value == Own ? values.Concat(new[] { Own }) : values).ToArray());
        private static string DaysOf(Row rule)
        {
            var days = rule.TryGetValue("days", out var v) && v is object[] all ? all.Select(Convert.ToInt32).OrderBy(d => d).ToArray() : new int[0];
            return DayChoices.FirstOrDefault(d => d.Days.SequenceEqual(days)).Name ?? Own;
        }
        private static string HoursOf(Row rule) => Hours.FirstOrDefault(h => h.From == TextOf(rule, "from") && h.To == TextOf(rule, "to")).Name ?? Own;

        // Installed ones, and those from other shops once they were played.
        private Row[] Games()
        {
            if (gameList != null && DateTime.UtcNow - gamesAt < TimeSpan.FromSeconds(30)) return gameList;
            var all = Rows(Ask("GET", "games"), "items").Select(g => new Row { ["id"] = TextOf(g, "id"), ["name"] = TextOf(g, "name") }).ToList();
            foreach (var g in Rows(Ask("GET", "activity/report?days=90"), "games"))
                if (all.All(a => !string.Equals(TextOf(a, "name"), TextOf(g, "title"), StringComparison.OrdinalIgnoreCase)))
                    all.Add(new Row { ["id"] = TextOf(g, "app"), ["name"] = TextOf(g, "title") });
            gamesAt = DateTime.UtcNow;
            return gameList = all.OrderBy(g => TextOf(g, "name"), StringComparer.CurrentCultureIgnoreCase).ToArray();
        }

        private IEnumerable<(string Value, string Name)> Offers(Row state, string what)
        {
            switch (what)
            {
                case "trigger": return Triggers;
                case "game": return new[] { ("", "Any game") }.Concat(Games().Select(g => (TextOf(g, "id"), TextOf(g, "name"))));
                case "display.apply": return Rows(Part(state, "display"), "profiles").Select(p => (TextOf(p, "name"), TextOf(p, "name")));
                case "audio.select": return Rows(Part(state, "audio"), "devices").Where(d => Flag(d, "available")).Select(d => (TextOf(d, "id"), TextOf(d, "name")));
                case "lighting.apply": return Rows(Part(state, "lighting"), "scenes").Select(s => (TextOf(s, "id"), TextOf(s, "name")));
                case "app.launch": return ReadApps().Keys.Select(k => (k, Shown(null, what, k)));
                case "script.run":
                    var all = Ask("GET", "scripts");
                    return (all != null && all.TryGetValue("items", out var v) && v is object[] names ? names : new object[0]).OfType<string>().Select(k => (k, Shown(null, what, k)));
                default: throw new ArgumentException("Unknown page.");
            }
        }

        private string PickPage(List<Row> rows, Row state, Row rule, string what)
        {
            var step = Picks.FirstOrDefault(p => p.Op == what);
            string now = step.Op == null ? TextOf(rule, what) : TextOf(Step(rule, what), "id");
            if (step.Op != null) rows.Add(Item("button", "pick:", (now == "" ? "\u2713 " : "") + step.None));
            rows.AddRange(Offers(state, what).Take(300).Select(o => Item("button", "pick:" + o.Value, (o.Value == now ? "\u2713 " : "") + o.Name)));
            if (rows.Count <= 1)
                Warning = what == "app.launch" ? "Add programs under Tablet and phone, Programs they may open." : what == "script.run" ? "Scripts are listed in scripts.json, see Luma's guide to Core." :
                    what == "display.apply" ? "Save one under Displays first." : what == "lighting.apply" ? "Save a scene in the lighting panel first." : "";
            return what == "trigger" ? "When" : what == "game" ? "Game" : step.Label;
        }

        private static void Put(Row rule, string key, object value) { if (value == null) rule.Remove(key); else rule[key] = value; }

        // The order in which steps run: first the screen and the sound output, then what belongs to them.
        private static readonly string[] Order = { "display.apply", "audio.select", "volume.set", "lighting.apply", "app.launch", "script.run" };
        private static void PutStep(Row rule, string op, Row step)
        {
            var all = Rows(rule, "steps").Where(s => TextOf(s, "op") != op).ToList();
            if (step != null) { step["op"] = op; all.Add(step); }
            int Place(Row s) => Array.IndexOf(Order, TextOf(s, "op")) is var i && i < 0 ? Order.Length : i;
            rule["steps"] = all.OrderBy(Place).ToArray();
        }

        private bool SaveRule(Row rule, string done = "") => Did(Ask("POST", "routines", rule), done);

        private void SetRule(string id, Row values)
        {
            if (values == null || values.Count != 1) throw new ArgumentException("One value is needed.");
            string key = values.First().Key; object value = values.First().Value;
            if (id == "rules" && key == "automation" && value is bool)
            {
                var settings = Part(Part(Ask("GET", "state"), "state"), "settings");
                if (settings == null) { Tell("Luma Core does not answer."); return; }
                settings["automation"] = value;
                Did(Ask("PUT", "settings", settings), "");
                return;
            }
            var rule = id.StartsWith("rules.one:") ? Rule(id.Substring(10)) : null;
            if (rule == null) throw new ArgumentException("This rule is gone.");
            int Whole(int max) => Math.Max(0, Math.Min(max, Convert.ToInt32(value, CultureInfo.InvariantCulture)));
            switch (key)
            {
                case "on" when value is bool on: rule["off"] = !on; break;
                case "back" when value is bool back: rule["back"] = back; break;
                case "loud" when value is bool loud: PutStep(rule, "volume.set", loud ? new Row { ["value"] = 40 } : null); break;
                case "volume": PutStep(rule, "volume.set", new Row { ["value"] = Whole(100) }); break;
                case "hour": rule["time"] = Whole(23).ToString("00") + ":" + TextOf(rule, "time").Substring(3); break;
                case "minute": rule["time"] = TextOf(rule, "time").Substring(0, 3) + Whole(59).ToString("00"); break;
                case "days" when value as string != Own: rule["days"] = DayChoices.First(d => d.Name == value as string).Days; break;
                case "hours" when value as string != Own:
                    var hours = Hours.First(h => h.Name == value as string);
                    Put(rule, "from", hours.From == "" ? null : hours.From); Put(rule, "to", hours.To == "" ? null : hours.To);
                    break;
                case "days": case "hours": return;
                default: throw new ArgumentException("Unknown setting.");
            }
            SaveRule(rule);
        }

        private void DoRule(string id, string key)
        {
            if (id == "rules" && (key == "game" || key == "rule"))
            {
                var taken = Rows(Ask("GET", "routines"), "items").Select(r => TextOf(r, "id")).ToArray();
                var rule = new Row { ["id"] = Key(key, taken), ["trigger"] = key == "game" ? "game.started" : "manual", ["steps"] = new Row[0] };
                if (key == "game") rule["back"] = true;
                SaveRule(rule, key == "game" ? "Added. Open it above and choose the game." : "Added. Open it above and choose when it runs.");
                return;
            }
            if (id.StartsWith("rules.one:"))
            {
                var own = id.Substring(10);
                if (key == "delete") Did(Ask("DELETE", "routines/" + Uri.EscapeDataString(own)), "Deleted.");
                else if (key == "run") Did(Ask("POST", "routines/" + Uri.EscapeDataString(own) + "/run"), "Started.");
                else throw new ArgumentException("Unknown action.");
                return;
            }
            var pick = id.StartsWith("rules.pick:") ? id.Substring(11).Split(new[] { ':' }, 2) : new string[0];
            if (pick.Length != 2 || !key.StartsWith("pick:")) throw new ArgumentException("Unknown action.");
            string what = pick[1], value = key.Substring(5);
            var changed = Rule(pick[0]) ?? throw new ArgumentException("This rule is gone.");
            var offers = Offers(Part(Ask("GET", "state"), "state"), what).ToArray();
            if ((value != "" || what == "trigger") && offers.All(o => o.Value != value)) throw new ArgumentException("Unknown choice.");
            if (what == "trigger")
            {
                changed["trigger"] = value;
                Put(changed, "time", value == "time" ? "18:00" : null);
                if (value != "game.started") changed.Remove("back");
                if (!OfGame(changed)) { changed["game"] = null; changed.Remove("name"); }
                if (value == "manual") { changed.Remove("from"); changed.Remove("to"); changed.Remove("days"); }
            }
            else if (what == "game")
            {
                changed["game"] = value == "" ? null : value;
                Put(changed, "name", value == "" ? null : offers.First(o => o.Value == value).Name);
            }
            else PutStep(changed, what, value == "" ? null : new Row { ["id"] = value });
            SaveRule(changed);
        }
    }
}

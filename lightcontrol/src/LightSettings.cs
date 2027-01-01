using System;
using System.Collections.Generic;
using System.Linq;

namespace GoveeDreamView
{
    // What the settings need from the program around them. Everything here returns at once; what takes longer reports in Note.
    internal interface ISettingsHost
    {
        Config Cfg { get; }
        void Save();
        void Changed(string what);          // a setting that needs more than being stored
        void Do(string action, string path);
        string Info(string what);
        bool Has(string what);              // "keyboard", "mouse", "board": settings are only offered for what is there
        IEnumerable<(string Id, string Name, int Count)> Lamps { get; } // with colours along their length: id, name, how many
        void Segments(string id, int n);
        string Note { get; }                // the last thing worth telling, or what is going on now
    }

    // The settings of the lighting engine as plain pages, drawn by Luma's lighting panel. Every reply describes a whole page:
    //   {"op":"setup","id":"main"}   {"op":"setup.set","id":"picture","values":{"smoothing":30}}   {"op":"setup.do","id":"keyboard","key":"choose","path":"..."}
    internal sealed class LightSettings
    {
        private sealed class Row
        {
            public string Key, Label, Type, Hint = "";  // Type: page, boolean, combobox, number, text, headline, button, file, firewall
            public object Value;
            public double Min, Max, Step;
            public string[] Values;
            public Action<object> Set;
        }

        private readonly ISettingsHost _host;
        public readonly bool Screen;                // the GIF on the keyboard is offered
        public LightSettings(ISettingsHost host, bool screen) { _host = host; Screen = screen; }

        public Dictionary<string, object> Handle(Dictionary<string, object> q)
        {
            string op = Text(q, "op"), id = Text(q, "id");
            var rows = Page(id, out var title);
            bool picked = false;
            if (op == "setup.set")
            {
                if (!(q.TryGetValue("values", out var v) && v is Dictionary<string, object> values)) throw new ArgumentException("values are needed.");
                foreach (var one in values)
                {
                    var row = rows.FirstOrDefault(r => r.Key == one.Key && r.Set != null) ?? throw new ArgumentException("Unknown setting.");
                    row.Set(one.Value);
                }
                _host.Save();
                foreach (var one in values) _host.Changed(one.Key);
            }
            else if (op == "setup.do")
            {
                var row = rows.FirstOrDefault(r => r.Key == Text(q, "key") && (r.Type == "button" || r.Type == "file")) ?? throw new ArgumentException("Unknown action.");
                picked = row.Type == "file";
                if (picked && Text(q, "path") == "") throw new ArgumentException("A file is needed.");
                _host.Do(row.Key, Text(q, "path"));
            }
            else if (op != "setup") throw new ArgumentException("Unknown op.");
            if (op != "setup") rows = Page(id, out title);
            return new Dictionary<string, object>
            {
                ["id"] = id, ["title"] = title, ["note"] = _host.Note ?? "", ["picked"] = picked, ["missing"] = new string[0],
                ["settings"] = rows.Select(r => new Dictionary<string, object>
                {
                    ["key"] = r.Key, ["label"] = r.Label, ["type"] = r.Type, ["hint"] = r.Hint, ["value"] = r.Value,
                    ["min"] = r.Min, ["max"] = r.Max, ["step"] = r.Step, ["values"] = r.Values ?? new string[0]
                }).ToList()
            };
        }

        private List<Row> Page(string id, out string title)
        {
            var c = _host.Cfg;
            switch (id)
            {
                case "main":
                    title = "Light settings";
                    var all = new List<Row>();
                    if (Screen && _host.Has("keyboard")) all.Add(Open("keyboard", "Keyboard screen", "The GIF on the Apex Pro"));
                    all.Add(Open("picture", "Screen colors", "How the lights follow the screen"));
                    if (_host.Has("board") || _host.Lamps.Any()) all.Add(Open("fans", "LEDs and segments", "How many colors each light shows"));
                    all.Add(Open("more", "More", "Rarely needed"));
                    return all;
                case "keyboard" when Screen:
                    title = "Keyboard screen";
                    return new List<Row>
                    {
                        Switch("gif", "Play a GIF", c.OledGif, v => c.OledGif = v),
                        new Row { Key = "choose", Label = "Choose a GIF", Type = "file" },
                        Choice("fit", "Size", new[] { "Stretch", "Show all of it", "Cut off the edges" }, new[] { 0, 1, 2 }, c.OledFit, v => c.OledFit = v),
                        Say("Now", _host.Info("screen"))
                    };
                case "picture":
                    title = "Screen colors";
                    return new List<Row>
                    {
                        Choice("aspect", "Picture width", new[] { "Automatic", "Full (32:9)", "21:9", "16:9" }, new[] { 0, 32, 21, 16 }, c.AspectMode, v => c.AspectMode = v),
                        Percent("smoothing", "Smoothing (%)", c.Smoothing, 0, .95, v => c.Smoothing = v)
                    };
                case "fans":
                    title = "LEDs and segments";
                    var fans = _host.Lamps.Select(l => Number("lamp:" + l.Id, l.Name + ", segments", l.Count, 1, Math.Max(30, l.Count), 1, v => _host.Segments(l.Id, (int)v))).ToList();
                    if (!_host.Has("board")) return fans;
                    int there = int.TryParse(_host.Info("headers"), out var h) && h > 0 ? h : c.Headers.Length;
                    for (int i = 0; i < there; i++)
                    {
                        int at = i; bool strip = c.Headers[i] < 0;
                        void Put(int v) { var all = (int[])c.Headers.Clone(); all[at] = v; c.Headers = all; }
                        fans.Add(Choice("kind" + (i + 1), "Connector " + (i + 1), new[] { "Fans", "A strip" }, new[] { 0, 1 }, strip ? 1 : 0, v => { int n = Math.Abs(c.Headers[at]); Put(v == 1 ? -n : Math.Min(AuraBoard.MaxFan, n)); }));
                        fans.Add(Number("leds" + (i + 1), strip ? "LEDs on the strip" : "LEDs per fan", Math.Abs(c.Headers[i]), 1, strip ? AuraBoard.MaxLeds : AuraBoard.MaxFan, 1, v => Put(c.Headers[at] < 0 ? -(int)v : (int)v)));
                    }
                    fans.Add(Button("count", "Show the count on the LEDs"));
                    return fans;
                case "color":
                    title = "Fine tuning";
                    return new List<Row>
                    {
                        Percent("depth", "How far into the picture (%)", c.SamplingDepth, .1, .5, v => c.SamplingDepth = v),
                        Percent("dominance", "Prefer the strongest color (%)", c.Dominance, 0, 1, v => c.Dominance = v),
                        Number("black", "Black below", c.BlackThreshold, 0, 64, 1, v => c.BlackThreshold = v),
                        Percent("green", "Green strength (%)", c.GreenChroma, 0, 2, v => c.GreenChroma = v),
                        Percent("blue", "Blue strength (%)", c.BlueChroma, 0, 2, v => c.BlueChroma = v)
                    };
                case "more":
                    title = "More";
                    var more = new List<Row> { Open("color", "Fine tuning", "Of the colors taken from the screen") };
                    if (_host.Has("mouse"))
                    {
                        more.Add(Switch("steel", "Keep SteelSeries off the mouse", c.SteelSeriesProtection, v => c.SteelSeriesProtection = v));
                        more.Add(Say("SteelSeries", _host.Info("steel")));
                    }
                    more.Add(new Row { Key = "firewall", Label = "Allow the lights in Windows Firewall", Type = "firewall" }); // Luma asks for the rights and starts this program with --firewall
                    more.Add(Button("edit", "Open config.ini"));
                    more.Add(Button("reload", "Read it again"));
                    return more;
                default: throw new ArgumentException("Unknown page.");
            }
        }

        private static Row Open(string id, string name, string hint) => new Row { Key = id, Label = name, Type = "page", Hint = hint };
        private static Row Button(string key, string name) => new Row { Key = key, Label = name, Type = "button" };
        private static Row Say(string name, string value) => new Row { Key = "", Label = name, Type = "text", Value = value };
        private static Row Switch(string key, string name, bool now, Action<bool> set) => new Row
            { Key = key, Label = name, Type = "boolean", Value = now, Set = v => set(v is bool b ? b : throw new ArgumentException(key + " must be true or false.")) };
        private static Row Number(string key, string name, double now, double min, double max, double step, Action<double> set) => new Row
        {
            Key = key, Label = name, Type = "number", Value = now, Min = min, Max = max, Step = step,
            Set = v => { double n = Convert.ToDouble(v); if (double.IsNaN(n)) throw new ArgumentException(key + " must be a number."); set(Math.Max(min, Math.Min(max, n))); }
        };
        // Stored as a share, shown in percent.
        private static Row Percent(string key, string name, double now, double min, double max, Action<double> set) =>
            Number(key, name, Math.Round(now * 100), min * 100, max * 100, 1, v => set(v / 100));
        private static Row Choice(string key, string name, string[] names, int[] values, int now, Action<int> set)
        {
            int at = Array.IndexOf(values, now);
            return new Row
            {
                Key = key, Label = name, Type = "combobox", Values = names, Value = at < 0 ? "" : names[at],
                Set = v => { int i = Array.IndexOf(names, v as string); if (i < 0) throw new ArgumentException("Unknown choice."); set(values[i]); }
            };
        }
        private static string Text(Dictionary<string, object> q, string k) => q.TryGetValue(k, out var v) ? v as string ?? "" : "";
    }

    // For tests: keeps everything in memory and writes down what it was asked to do.
    internal sealed class TestSettingsHost : ISettingsHost
    {
        public TestSettingsHost(Config c) { Cfg = c; }
        public Config Cfg { get; }
        public string Note { get; private set; } = "";
        public void Save() { }
        public void Changed(string what) => Note = "changed " + what;
        public void Do(string action, string path) => Note = action + (path == "" ? "" : " " + path);
        public string Info(string what) => "test " + what;
        private int _segments = 10;
        public IEnumerable<(string Id, string Name, int Count)> Lamps => Has("") ? new[] { ("a", "Shelf", _segments) } : new (string, string, int)[0];
        public void Segments(string id, int n) => _segments = n;
        public bool Has(string what) => Environment.GetEnvironmentVariable("LIGHTCONTROL_TEST_BARE") == null;
    }
}

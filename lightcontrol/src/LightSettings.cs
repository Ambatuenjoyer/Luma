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
        string Note { get; }                // the last thing worth telling, or what is going on now
    }

    // The settings of the lighting engine as plain pages, drawn by Luma's lighting panel. Every reply describes a whole page:
    //   {"op":"setup","id":"main"}   {"op":"setup.set","id":"bars","values":{"swap":true}}   {"op":"setup.do","id":"keyboard","key":"choose","path":"..."}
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
                    if (Screen) all.Add(Open("keyboard", "Keyboard screen", "The GIF on the Apex Pro"));
                    all.Add(Open("picture", "Screen colors", "What the lights take from the screen"));
                    all.Add(Open("color", "Color tone", "Strength, black and brightness"));
                    all.Add(Open("bars", "Light bars", "Find, test and turn them round"));
                    all.Add(Open("calibrate", "Camera calibration", "Match the wall to the screen"));
                    all.Add(Open("programs", "Other programs", "Govee Desktop and SteelSeries"));
                    all.Add(Open("file", "Settings file", "For everything else"));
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
                    var screens = System.Windows.Forms.Screen.AllScreens.Select((s, i) => (i + 1) + ": " + s.Bounds.Width + " x " + s.Bounds.Height).ToArray();
                    return new List<Row>
                    {
                        Choice("monitor", "Monitor", screens, Enumerable.Range(0, screens.Length).ToArray(), c.MonitorIndex, v => c.MonitorIndex = v),
                        Choice("aspect", "Picture width", new[] { "Automatic", "Full (32:9)", "21:9", "16:9" }, new[] { 0, 32, 21, 16 }, c.AspectMode, v => c.AspectMode = v),
                        Choice("spatial", "Bars: areas", new[] { "Grid", "Gradient", "Overlapping", "Edges only" }, new[] { 0, 1, 2, 3 }, c.SpatialMode, v => c.SpatialMode = v),
                        Choice("zones", "Bars: areas per bar", new[] { "3", "5", "10" }, new[] { 3, 5, 10 }, c.VerticalZones, v => c.VerticalZones = v),
                        Percent("depth", "How far into the picture (%)", c.SamplingDepth, .1, .5, v => c.SamplingDepth = v),
                        Percent("dominance", "Prefer the strongest color (%)", c.Dominance, 0, 1, v => c.Dominance = v),
                        Percent("smoothing", "Smoothing (%)", c.Smoothing, 0, .95, v => c.Smoothing = v),
                        Switch("quick", "Bars: faster when much changes", c.AdaptiveSmoothing, v => c.AdaptiveSmoothing = v)
                    };
                case "color":
                    title = "Color tone";
                    var tone = new List<Row>
                    {
                        Percent("brightness", "Brightness of the bars (%)", c.Brightness / 100.0, .01, 1, v => c.Brightness = (int)Math.Round(v * 100)),
                        Number("black", "Black below", c.BlackThreshold, 0, 64, 1, v => c.BlackThreshold = v),
                        Switch("adaptive", "Colors as on the screen", c.AdaptiveColor, v => c.AdaptiveColor = v)
                    };
                    if (c.AdaptiveColor)
                    {
                        tone.Add(Percent("green", "Green strength (%)", c.GreenChroma, 0, 2, v => c.GreenChroma = v));
                        tone.Add(Percent("blue", "Blue strength (%)", c.BlueChroma, 0, 2, v => c.BlueChroma = v));
                    }
                    else // Only the older way of making colours uses these.
                    {
                        tone.Add(Number("gamma", "Gamma", c.Gamma, .1, 5, .05, v => c.Gamma = v));
                        tone.Add(Percent("saturation", "Saturation (%)", c.Saturation, 0, 3, v => c.Saturation = v));
                        tone.Add(Number("exposure", "Exposure", c.Exposure, .5, 3, .05, v => c.Exposure = v));
                        tone.Add(Switch("hdr", "Even out HDR", c.HdrCompensation, v => c.HdrCompensation = v));
                    }
                    return tone;
                case "bars":
                    title = "Light bars";
                    return new List<Row>
                    {
                        Say("Now", _host.Info("bars")),
                        Button("find", "Find the bars again"),
                        Button("configure", "Set up an H6047 controller"),
                        Button("test", "Test: light the segments one by one"),
                        Switch("swap", "Swap left and right", c.SwapBars, v => c.SwapBars = v),
                        Switch("left", "Left bar is upside down", c.ReverseLeft, v => c.ReverseLeft = v),
                        Switch("right", "Right bar is upside down", c.ReverseRight, v => c.ReverseRight = v),
                        Switch("sleep", "Off while the monitors are off", c.PauseOnDisplayOff, v => c.PauseOnDisplayOff = v),
                        new Row { Key = "firewall", Label = "Allow the lights in Windows Firewall", Type = "firewall" } // Luma asks for the rights and starts this program with --firewall
                    };
                case "calibrate":
                    title = "Camera calibration";
                    var url = _host.Info("calibration");
                    if (url == "") return new List<Row> { Button("calibrate", "Start with my phone's camera") };
                    return new List<Row>
                    {
                        new Row { Key = "url", Label = url, Type = "headline", Hint = "Open this on your phone, in the same Wi-Fi" },
                        Button("cancel", "Stop")
                    };
                case "programs":
                    title = "Other programs";
                    return new List<Row>
                    {
                        Switch("govee", "Follow the screen beside Govee Desktop", c.StreamEvenIfGoveeDesktop, v => c.StreamEvenIfGoveeDesktop = v),
                        Switch("close", "Close Govee Desktop when starting", c.KillGoveeDesktop, v => c.KillGoveeDesktop = v),
                        Button("kill", "Close Govee Desktop now"),
                        Switch("steel", "Keep SteelSeries off the lights", c.SteelSeriesProtection, v => c.SteelSeriesProtection = v),
                        Say("SteelSeries", _host.Info("steel"))
                    };
                case "file":
                    title = "Settings file";
                    return new List<Row> { Button("edit", "Open config.ini"), Button("reload", "Read it again") };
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
                Key = key, Label = name, Type = "combobox", Values = names, Value = at < 0 ? "Not connected" : names[at],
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
        private string _url = "";
        public void Save() { }
        public void Changed(string what) => Note = "changed " + what;
        public void Do(string action, string path)
        {
            Note = action + (path == "" ? "" : " " + path);
            if (action == "calibrate") _url = "https://192.168.100.100:8443/"; else if (action == "cancel") _url = "";
        }
        public string Info(string what) => what == "calibration" ? _url : "test " + what;
    }
}

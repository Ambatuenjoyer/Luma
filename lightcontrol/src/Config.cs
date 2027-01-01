using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;

namespace GoveeDreamView
{
    // Flat key=value config saved next to the exe. Kept dependency-free (no JSON lib)
    // so the binary stays tiny and runs on a stock net48 install.
    internal sealed class Config
    {
        public int HdrWhiteNits = 203;
        public double SamplingDepth = 1.0/3;
        public double GreenChroma = 1, BlueChroma = 1;
        public int AspectMode = 0; // 0=auto, 32=full width, 21=21:9, 16=16:9
        public int Fps = 30;                // colour frames sent per second
        public double Smoothing = 0.45;     // temporal EMA 0..1 (0 = none, higher = steadier/laggier)
        public double Dominance = 0.55;
        public double BlackThreshold = 8;

        public static string DataDirectory {
            get {
                var dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "GoveeDreamView");
                Directory.CreateDirectory(dir);
                return dir;
            }
        }
        public static string FilePath => Path.Combine(DataDirectory, "config.ini");
        public bool SteelSeriesProtection = true;
        public bool OledGif = true; // the screen on the keyboard
        public int OledFit = 0;     // 0=stretched to the screen, 1=all of it with black beside, 2=edges cut off

        public int[] Headers = { AuraBoard.UsualFan, AuraBoard.UsualFan, AuraBoard.UsualFan }; // on the mainboard: LEDs of one fan, or those of a strip as a negative number

        public static Config Load()
        {
            var c = new Config();
            var legacy = Path.Combine(AppContext.BaseDirectory, "config.ini");
            if (!File.Exists(FilePath) && File.Exists(legacy)) File.Copy(legacy, FilePath);
            if (!File.Exists(FilePath))
            {
                c.Save();
                return c;
            }

            var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var raw in File.ReadAllLines(FilePath))
            {
                var line = raw.Trim();
                if (line.Length == 0 || line[0] == '#' || line[0] == ';') continue;
                int eq = line.IndexOf('=');
                if (eq <= 0) continue;
                map[line.Substring(0, eq).Trim()] = line.Substring(eq + 1).Trim();
            }

            c.SamplingDepth = ClampD(GetDouble(map, "SamplingDepth", 1.0/3), .1, .5);
            c.GreenChroma = ClampD(GetDouble(map, "GreenChroma", 1), 0, 2);
            c.BlueChroma = ClampD(GetDouble(map, "BlueChroma", 1), 0, 2);
            c.HdrWhiteNits = Clamp(GetInt(map, "HdrWhiteNits", 203), 80, 500);
            c.AspectMode = GetInt(map, "AspectMode", 0);
            if (c.AspectMode != 0 && c.AspectMode != 32 && c.AspectMode != 21 && c.AspectMode != 16) c.AspectMode = 0;
            c.Fps = Clamp(GetInt(map, "Fps", c.Fps), 1, 120);
            c.Smoothing = ClampD(GetDouble(map, "Smoothing", c.Smoothing), 0.0, 0.95);
            c.Dominance = ClampD(GetDouble(map, "Dominance", c.Dominance), 0, 1);
            c.BlackThreshold = ClampD(GetDouble(map, "BlackThreshold", c.BlackThreshold), 0, 64);
            c.SteelSeriesProtection = GetBool(map, "SteelSeriesProtection", true);
            c.OledGif = GetBool(map, "OledGif", true); c.OledFit = Clamp(GetInt(map, "OledFit", GetBool(map, "OledFill", false) ? 2 : 0), 0, 2);
            var headers = GetDoubles(map, "Headers", null, AuraBoard.MaxHeaders);
            if (headers != null) c.Headers = headers.Select(v => (int)ClampD(v, -AuraBoard.MaxLeds, AuraBoard.MaxLeds)).Select(v => v == 0 ? AuraBoard.UsualFan : v).ToArray();
            return c;
        }

        public void Save()
        {
            string N(double v) => v.ToString(CultureInfo.InvariantCulture);
            var text =
                "# Luma's lights. Edit, then press 'Read it again' under Lighting, More in Luma's settings.\n" +
                "HdrWhiteNits=" + HdrWhiteNits + "\n" +
                "SamplingDepth=" + N(SamplingDepth) + "\nGreenChroma=" + N(GreenChroma) + "\nBlueChroma=" + N(BlueChroma) + "\n" +
                "AspectMode=" + AspectMode + "\n" +
                "Fps=" + Fps + "\n" +
                "# Smoothing: 0 = instant/jittery, 0.45 = balanced, 0.8 = very smooth but laggy.\n" +
                "Smoothing=" + N(Smoothing) + "\n" +
                "Dominance=" + N(Dominance) + "\n" +
                "BlackThreshold=" + N(BlackThreshold) + "\n" +
                "SteelSeriesProtection=" + SteelSeriesProtection + "\n" +
                "# What hangs on the mainboard's connectors: LEDs of one fan, or those of a strip with a minus.\nHeaders=" + string.Join(",", Headers) + "\n" +
                "OledGif=" + OledGif + "\nOledFit=" + OledFit + "\n";
            File.WriteAllText(FilePath, text);
        }

        private static string Get(Dictionary<string, string> m, string k, string d) =>
            m.TryGetValue(k, out var v) && v.Length > 0 ? v : d;

        private static int GetInt(Dictionary<string, string> m, string k, int d) =>
            m.TryGetValue(k, out var v) && int.TryParse(v, NumberStyles.Integer, CultureInfo.InvariantCulture, out var n) ? n : d;

        private static double GetDouble(Dictionary<string, string> m, string k, double d) =>
            m.TryGetValue(k, out var v) && double.TryParse(v, NumberStyles.Float, CultureInfo.InvariantCulture, out var n) ? n : d;

        private static bool GetBool(Dictionary<string, string> m, string k, bool d) =>
            m.TryGetValue(k, out var v) ? (v == "1" || v.Equals("true", StringComparison.OrdinalIgnoreCase)) : d;

        private static string Join(double[] a)
        {
            var parts = new string[a.Length];
            for (int i = 0; i < a.Length; i++) parts[i] = a[i].ToString(CultureInfo.InvariantCulture);
            return string.Join(",", parts);
        }

        private static double[] GetDoubles(Dictionary<string, string> m, string k, double[] d, int n)
        {
            if (!m.TryGetValue(k, out var v)) return d;
            var parts = v.Split(',');
            if (parts.Length != n) return d;
            var r = new double[n];
            for (int i = 0; i < n; i++)
                if (!double.TryParse(parts[i].Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out r[i])) return d;
            return r;
        }

        private static int Clamp(int v, int lo, int hi) => v < lo ? lo : (v > hi ? hi : v);
        private static double ClampD(double v, double lo, double hi) => v < lo ? lo : (v > hi ? hi : v);
    }
}

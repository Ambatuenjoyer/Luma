using System;
using System.Collections.Generic;
using System.Linq;

namespace GoveeDreamView
{
    // What can be set about the effect that one light shows, in one form for all three kinds: an HTML effect with its own
    // settings, a built-in one with colours and speed, and DreamView with the light's place at the screen.
    internal static class LampEffect
    {
        private static Dictionary<string, object> Row(string key, string label, string type, object value, int min = 0, int max = 0, string[] values = null) =>
            new Dictionary<string, object> { ["key"] = key, ["label"] = label, ["type"] = type, ["min"] = min, ["max"] = max, ["values"] = values ?? new string[0], ["value"] = value };
        private static string Title(string s) => char.ToUpperInvariant(s[0]) + s.Substring(1);

        private static Dictionary<string, object> Light(LightHub hub, string id) =>
            ((IEnumerable<Dictionary<string, object>>)hub.Handle(new Dictionary<string, object> { ["op"] = "list" })["devices"]).FirstOrDefault(d => (string)d["id"] == id) ?? throw new ArgumentException("Unknown light.");

        public static object Describe(LightHub hub, string id)
        {
            var d = Light(hub, id); var look = (Dictionary<string, object>)d["look"]; var effect = (string)look["effect"];
            if ((bool)look["ambient"])
            {
                var rows = new List<object>();
                if (!(bool)d["usb"])
                {
                    rows.Add(Row("area", "Part of the screen", "combobox", Title((string)d["area"]), 0, 0, RoomStream.Areas.Select(Title).ToArray()));
                    rows.Add(Row("split", "Colors along the light", "boolean", d["split"]));
                }
                if ((bool)d["usb"] || (bool)d["split"]) rows.Add(Row("flip", "Mounted the other way round", "boolean", d["flip"]));
                return new { effect = "screen", name = "DreamView", own = true, error = "", missing = new string[0], settings = rows };
            }
            if (effect.StartsWith(RoomStream.ScriptMark))
            {
                var e = hub.Handle(new Dictionary<string, object> { ["op"] = "effect.info", ["id"] = effect.Substring(RoomStream.ScriptMark.Length), ["light"] = id });
                return new { effect, name = e["title"], own = e["own"], error = e["error"], missing = e["missing"], settings = e["settings"] };
            }
            if (effect == "") return new { effect, name = "", own = true, error = "", missing = new string[0], settings = new object[0] };
            return new { effect, name = Title(effect), own = true, error = "", missing = new string[0], settings = new object[] { Row("palette", "Colors", "palette", look["palette"]), Row("speed", "Speed", "number", look["speed"], 1, 100) } };
        }

        // Only for this light. `shared` gives up its own settings of an HTML effect for those all lights have in common.
        public static void Set(LightHub hub, string id, Dictionary<string, object> values, bool shared)
        {
            var look = (Dictionary<string, object>)Light(hub, id)["look"]; var effect = (string)look["effect"]; bool screen = (bool)look["ambient"];
            if (!screen && effect.StartsWith(RoomStream.ScriptMark))
            {
                var q = new Dictionary<string, object> { ["id"] = effect.Substring(RoomStream.ScriptMark.Length), ["light"] = id };
                if (shared) { q["op"] = "effect.defaults"; hub.Handle(q); }
                if (values != null) { q["op"] = "effect.set"; q["values"] = values; hub.Handle(q); }
                return;
            }
            var known = screen ? new[] { "area", "split", "flip" } : effect == "" ? new string[0] : new[] { "palette", "speed" };
            if (shared || values == null || values.Keys.Any(k => !known.Contains(k))) throw new ArgumentException("This effect has no such setting.");
            var set = new Dictionary<string, object>(values) { ["op"] = "set", ["id"] = id };
            if (values.TryGetValue("area", out var area)) set["area"] = (area as string ?? "").ToLowerInvariant();
            hub.Handle(set, true);
        }
    }
}

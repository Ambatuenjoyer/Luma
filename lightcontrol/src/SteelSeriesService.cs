using System;
using System.Diagnostics;
using System.IO;
namespace GoveeDreamView {
    internal sealed class SteelSeriesService : IDisposable {
        private Process child;
        private volatile string status = "Disabled";
        public string Status => status;
        public void SetEnabled(bool enabled) {
            Stop();
            if (!enabled) return;
            try {
                var script = Path.Combine(AppContext.BaseDirectory, "SteelSeries", "service.py");
                var python = Path.Combine(Config.DataDirectory, "steelseries-venv", "Scripts", "python.exe");
                if (!File.Exists(python)) { status = "Dependency missing; run installer"; return; }
                var p = new Process { StartInfo = new ProcessStartInfo(python, "\"" + script + "\"") { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true }, EnableRaisingEvents = true };
                p.OutputDataReceived += (s,e) => { if (e.Data == null) return; if (e.Data == "ATTACHED") status = "Active"; else if (e.Data.StartsWith("WAITING")) status = "Waiting for Engine / access"; else if (e.Data.StartsWith("ERROR")) status = "Filter error"; Log.Write("SteelSeries: " + e.Data); };
                p.ErrorDataReceived += (s,e) => { if (e.Data != null) Log.Write("SteelSeries: " + e.Data); };
                p.Exited += (s,e) => status = "Helper stopped";
                status = "Starting"; lock (LightHub.ReplyPortGate) p.Start(); child = p; // it inherits open sockets: with UDP 4002 it would swallow every answer from the lights
                p.BeginOutputReadLine(); p.BeginErrorReadLine();
            } catch (Exception ex) { status = "Start failed"; Log.Write(ex.ToString()); }
        }
        private void Stop() {
            var p = child; child = null;
            if (p != null) { try { if (!p.HasExited) { p.StandardInput.WriteLine("stop"); p.StandardInput.Close(); if (!p.WaitForExit(3000)) p.Kill(); } } catch (Exception ex) { Log.Write(ex.Message); } finally { p.Dispose(); } }
            status = "Disabled";
        }
        public void Dispose() => Stop();
    }
}

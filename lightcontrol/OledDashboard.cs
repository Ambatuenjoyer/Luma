using System;
using System.Diagnostics;
using System.IO;
using System.Management;

namespace GoveeDreamView
{
    internal sealed class OledDashboard
    {
        private readonly int session = Process.GetCurrentProcess().SessionId;
        public static string ConfigDirectory => Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "OmniLED", "config");

        private Process child;

        public static string Executable => Path.Combine(AppContext.BaseDirectory, "OLED", "omni-led.exe");

        public void Reload()
        {
            if (child == null || child.HasExited) { Start(); return; }
            child.StandardInput.WriteLine("reload");
        }

        public void Stop()
        {
            if (child == null) return;
            try
            {
                if (!child.HasExited)
                {
                    child.StandardInput.Close();
                    if (!child.WaitForExit(3000)) child.Kill();
                }
            }
            finally
            {
                child.Dispose();
                child = null;
            }
        }

        public bool IsRunning
        {
            get
            {
                foreach (var process in Process.GetProcessesByName("omni-led"))
                {
                    using (process)
                        if (process.SessionId == session) return true;
                }
                return false;
            }
        }

        public void Start()
        {
            if (!File.Exists(Executable))
                throw new FileNotFoundException("The custom OmniLED build could not be found at " + Executable);
            if (!IsRunning)
            {
                child?.Dispose();
                var start = new ProcessStartInfo(Executable)
                {
                    WorkingDirectory = Path.GetDirectoryName(Executable),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardInput = true
                };
                start.EnvironmentVariables["LIGHT_CONTROL_HEADLESS"] = "1";
                // Programs started here inherit open sockets. One that kept UDP 4002 swallowed every answer from the lights.
                lock (LightHub.ReplyPortGate) child = Process.Start(start);
                child.StandardInput.AutoFlush = true;
            }

            StartMonitor("dashboard-monitor.ps1");
        }

        private void StartMonitor(string name)
        {
            string path = Path.Combine(ConfigDirectory, name);
            if (!File.Exists(path)) return;
            using (var query = new ManagementObjectSearcher(
                "SELECT CommandLine FROM Win32_Process WHERE SessionId=" + session +
                " AND (Name='powershell.exe' OR Name='pwsh.exe')"))
            using (var results = query.Get())
            {
                foreach (ManagementObject result in results)
                {
                    using (result)
                    {
                        var command = result["CommandLine"] as string;
                        if (command != null && command.IndexOf(name, StringComparison.OrdinalIgnoreCase) >= 0)
                            return;
                    }
                }
            }

            string powershell = Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe");
            lock (LightHub.ReplyPortGate) using (Process.Start(new ProcessStartInfo(powershell, "-NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File \"" + path + "\"")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                WorkingDirectory = ConfigDirectory
            })) { }
        }
    }
}

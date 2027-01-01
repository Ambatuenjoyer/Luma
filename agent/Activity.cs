using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32;

namespace GoveeDreamView
{
    // Installed on the session's message loop. The hook only queues work.
    // Never ask for window text, command lines or user input.
    internal sealed class Activity : IDisposable
    {
        private delegate void WinEvent(IntPtr hook, uint type, IntPtr hwnd, int obj, int child, uint thread, uint time);
        [DllImport("user32.dll")] private static extern IntPtr SetWinEventHook(uint low, uint high, IntPtr dll, WinEvent callback, uint process, uint thread, uint flags);
        [DllImport("user32.dll")] private static extern bool UnhookWinEvent(IntPtr hook);
        [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
        [DllImport("kernel32.dll")] internal static extern ulong GetTickCount64();

        private readonly object gate = new object();
        private readonly WinEvent callback;
        private readonly IntPtr hook;
        private readonly Timer timer;
        private readonly Queue<object> recent = new Queue<object>();
        private readonly string epoch = Guid.NewGuid().ToString("N");
        private long sequence;
        private bool locked, suspended, disposed;
        private volatile bool dark;
        private int foreground, game;
        private string appName, gameName, detected;
        private int detectedPid;
        private static long Now => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

        public Activity()
        {
            callback = (_, __, window, obj, child, thread, time) => {
                // Debounce transient focus changes and resolve the current owner on the pool.
                lock (gate) if (!disposed) timer.Change(100, 10000);
            };
            timer = new Timer(_ => Refresh(), null, 0, 10000);
            hook = SetWinEventHook(3, 3, IntPtr.Zero, callback, 0, 0, 0);
            if (hook == IntPtr.Zero) Log.Write("Foreground hook unavailable, using periodic reconciliation.");
            SystemEvents.SessionSwitch += Session;
            SystemEvents.PowerModeChanged += Power;
        }

        [StructLayout(LayoutKind.Sequential)] private struct LastInput { public uint Size, Time; }
        [DllImport("user32.dll")] private static extern bool GetLastInputInfo(ref LastInput info);
        [DllImport("powrprof.dll")] private static extern int CallNtPowerInformation(int level, IntPtr input, int inputSize, out uint output, int outputSize);
        // So many minutes without keyboard or mouse. While something keeps the screen on, a film for example, someone is watching.
        private static bool Away(uint minutes)
        {
            var info = new LastInput { Size = 8 };
            if (!GetLastInputInfo(ref info) || unchecked((uint)Environment.TickCount - info.Time) < minutes * 60000) return false;
            const int SystemExecutionState = 16; const uint DisplayRequired = 2;
            return CallNtPowerInformation(SystemExecutionState, IntPtr.Zero, 0, out uint state, 4) != 0 || (state & DisplayRequired) == 0;
        }

        private void Record(string kind, string name, int pid)
        {
            if (recent.Count == 512) recent.Dequeue();
            recent.Enqueue(new { seq = ++sequence, at = Now, kind, name, pid });
        }

        private void Transition(int pid, string name, bool isGame)
        {
            if (isGame)
            {
                if (game == pid && gameName == name) return;
                game = pid; gameName = name;
            }
            else
            {
                if (foreground == pid && appName == name) return;
                foreground = pid; appName = name;
            }
            Record(isGame ? "game" : "foreground", name, pid);
        }

        public void GameChanged(string name, int pid)
        {
            lock (gate)
            {
                detected = name; detectedPid = pid;
                if (!locked && !suspended) Transition(pid, name, true);
            }
        }

        public void Screens(bool on) => dark = !on;

        private void Session(object sender, SessionSwitchEventArgs e)
        {
            lock (gate)
            {
                if (e.Reason == SessionSwitchReason.SessionLock || e.Reason == SessionSwitchReason.SessionLogoff ||
                    e.Reason == SessionSwitchReason.RemoteDisconnect || e.Reason == SessionSwitchReason.ConsoleDisconnect) locked = true;
                else if (e.Reason == SessionSwitchReason.SessionUnlock || e.Reason == SessionSwitchReason.ConsoleConnect ||
                    e.Reason == SessionSwitchReason.RemoteConnect) locked = false;
                else return;
                Reconcile();
            }
        }

        private void Power(object sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode == PowerModes.StatusChange) return;
            lock (gate)
            {
                suspended = e.Mode == PowerModes.Suspend;
                Record(suspended ? "sleep" : "resume", null, 0);
                Reconcile();
            }
        }

        private void Reconcile()
        {
            if (disposed) return;
            if (locked || suspended)
            {
                Transition(0, null, false);
                Transition(0, null, true);
            }
            else
            {
                Transition(detectedPid, detected, true);
                timer.Change(0, 10000);
            }
        }

        private void Refresh()
        {
            lock (gate)
            {
                if (disposed || locked || suspended) return;
                int pid = OnScreen.Owner(GetForegroundWindow());
                // Nobody there: the window in front gets no time. A game does, controllers count for nothing here.
                if (pid != game && Away(10)) { Transition(0, null, false); return; }
                try
                {
                    if (pid <= 0) Transition(0, null, false);
                    else using (var p = Process.GetProcessById(pid)) Transition(pid, p.ProcessName, false);
                }
                catch (Exception) { Transition(0, null, false); }
            }
        }

        public object Read(long after, string generation)
        {
            bool seen; lock (gate) seen = !disposed && !locked && !suspended && !dark;
            // Longer than for the one in front: who watches does not touch anything. But nobody watches all night.
            lock (gate) seen = seen && (game != 0 && foreground == game || !Away(30));
            var visible = seen ? OnScreen.Visible() : new string[0];
            lock (gate)
            {
                long first = sequence - recent.Count;
                int skip = generation == epoch ? (int)Math.Max(0, Math.Min(recent.Count, after - first)) : 0;
                return new { epoch, sequence, first, records = recent.Skip(skip).ToArray(),
                    foreground = appName, foreground_pid = foreground, game = gameName, game_pid = game, visible };
            }
        }

        public void Dispose()
        {
            lock (gate) disposed = true;
            SystemEvents.SessionSwitch -= Session;
            SystemEvents.PowerModeChanged -= Power;
            if (hook != IntPtr.Zero) UnhookWinEvent(hook);
            timer.Dispose();
            GC.KeepAlive(callback);
        }
    }
}

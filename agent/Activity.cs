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
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);
        [DllImport("kernel32.dll")] internal static extern ulong GetTickCount64();

        private readonly object gate = new object();
        private readonly WinEvent callback;
        private readonly IntPtr hook;
        private readonly Timer timer;
        private readonly Queue<object> recent = new Queue<object>();
        private readonly string epoch = Guid.NewGuid().ToString("N");
        private long sequence;
        private bool locked, suspended, disposed;
        private int foreground, game;
        private string appName, gameName, detected;
        private int detectedPid, sampled;
        private long lastCpu, sampledAt;
        private readonly Stopwatch clock = Stopwatch.StartNew();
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

        private void Record(string kind, string name, int pid, double? cpu = null, long? bytes = null)
        {
            if (recent.Count == 512) recent.Dequeue();
            recent.Enqueue(new { seq = ++sequence, at = Now, kind, name, pid, cpu, bytes });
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
                sampled = 0;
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
                GetWindowThreadProcessId(GetForegroundWindow(), out int pid);
                try
                {
                    if (pid <= 0) Transition(0, null, false);
                    else using (var p = Process.GetProcessById(pid)) Transition(pid, p.ProcessName, false);
                }
                catch (Exception) { Transition(0, null, false); }

                int target = game != 0 ? game : foreground;
                if (target == 0) { sampled = 0; return; }
                long now = clock.ElapsedMilliseconds;
                if (sampled == target && now - sampledAt < 9500) return;
                try
                {
                    using var p = Process.GetProcessById(target);
                    long total = (long)p.TotalProcessorTime.TotalMilliseconds;
                    double? cpu = null;
                    if (sampled == target && total >= lastCpu)
                        cpu = Math.Min(100, 100.0 * (total - lastCpu) / ((now - sampledAt) * Environment.ProcessorCount));
                    Record("sample", p.ProcessName, target, cpu, p.WorkingSet64);
                    lastCpu = total; sampledAt = now; sampled = target;
                }
                catch (Exception) { sampled = 0; } // protected or exited
            }
        }

        public object Read(long after, string generation)
        {
            lock (gate)
            {
                long first = sequence - recent.Count;
                int skip = generation == epoch ? (int)Math.Max(0, Math.Min(recent.Count, after - first)) : 0;
                return new { epoch, sequence, first, records = recent.Skip(skip).ToArray(),
                    foreground = appName, foreground_pid = foreground, game = gameName, game_pid = game };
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

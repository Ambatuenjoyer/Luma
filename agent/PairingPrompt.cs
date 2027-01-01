using System;
using System.Diagnostics;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;

namespace GoveeDreamView
{
    // "Allow this device?" for a tablet that wants to be paired. Core asks, this only shows the question and keeps the answer.
    internal sealed class PairingPrompt : IDisposable
    {
        private readonly SynchronizationContext ui;
        private readonly object gate = new object();
        private string id, answer;
        private Question open;

        public PairingPrompt(SynchronizationContext ui) { this.ui = ui; }

        public void Ask(string request, string name, string number, int seconds)
        {
            lock (gate) { id = request; answer = "waiting"; }
            ui.Post(_ => {
                Close();
                lock (gate) if (id != request || answer != "waiting") return;
                var form = open = new Question(name, number, Math.Max(10, Math.Min(seconds, 300)));
                form.FormClosed += (_, __) => {
                    lock (gate) if (id == request && answer == "waiting") answer = form.Allowed ? "allowed" : "declined";
                    if (open == form) open = null; // Windows Forms disposes it by itself.
                };
                form.Show();
                System.Media.SystemSounds.Asterisk.Play();
            }, null);
        }

        public string Answer(string request)
        {
            lock (gate) return id == request && request != null ? answer : "declined";
        }

        public void Drop(string request)
        {
            lock (gate) { if (id != request) return; id = null; }
            ui.Post(_ => Close(), null);
        }

        private void Close() { open?.Close(); open = null; }
        public void Dispose() { lock (gate) id = null; ui.Post(_ => Close(), null); }

        private sealed class Question : Form
        {
            public bool Allowed { get; private set; }
            private readonly Stopwatch shown = Stopwatch.StartNew();
            private readonly System.Windows.Forms.Timer timeout;

            // It appears above everything, but does not take the keyboard from a game or a text.
            protected override bool ShowWithoutActivation => true;
            protected override CreateParams CreateParams { get { var p = base.CreateParams; p.ExStyle |= 8; return p; } } // WS_EX_TOPMOST

            public Question(string name, string number, int seconds)
            {
                Text = "Luma pairing request"; AutoScaleMode = AutoScaleMode.None;
                float k; using (var g = CreateGraphics()) k = g.DpiX / 96f;
                int S(int n) => (int)Math.Round(n * k);
                FormBorderStyle = FormBorderStyle.FixedDialog; MaximizeBox = MinimizeBox = false; ShowInTaskbar = true;
                StartPosition = FormStartPosition.CenterScreen; ClientSize = new Size(S(440), S(276));
                BackColor = Color.FromArgb(17, 18, 22); ForeColor = Color.FromArgb(236, 237, 240);
                void Line(string text, float size, int top, int height, Color color)
                {
                    var l = new Label { Text = text, Left = S(24), Top = S(top), Width = S(392), Height = S(height), ForeColor = color, UseMnemonic = false,
                        AutoEllipsis = true, Font = new Font("Segoe UI", size * 96f / 72f * k, GraphicsUnit.Pixel) };
                    Controls.Add(l);
                }
                var soft = Color.FromArgb(154, 156, 165);
                Line("Allow \"" + name + "\" to control this PC?", 13, 20, 28, ForeColor);
                Line("The same number has to be on its screen:", 10, 54, 22, soft);
                Line(number.Insert(3, " "), 30, 80, 58, ForeColor);
                Line("It can then start games, control media, sound, lights and displays, put the PC to sleep, and use Luma AI, which runs commands on this PC. You can remove it in Luma's settings.", 9, 146, 56, soft);
                void Push(string text, int left, Color back, Color fore, bool allow)
                {
                    var b = new Button { Text = text, Left = S(left), Top = S(216), Width = S(190), Height = S(40), FlatStyle = FlatStyle.Flat, BackColor = back,
                        ForeColor = fore, TabStop = !allow, Font = new Font("Segoe UI", 10 * 96f / 72f * k, GraphicsUnit.Pixel) };
                    b.FlatAppearance.BorderSize = 0;
                    // A click that was meant for something else must not land here.
                    b.Click += (_, __) => { if (shown.ElapsedMilliseconds < 700) return; Allowed = allow; Close(); };
                    Controls.Add(b);
                }
                Push("Don't allow", 24, Color.FromArgb(46, 47, 54), ForeColor, false);
                Push("Allow", 226, Color.FromArgb(236, 237, 240), Color.Black, true);
                timeout = new System.Windows.Forms.Timer { Interval = seconds * 1000 };
                timeout.Tick += (_, __) => Close();
                timeout.Start();
            }

            protected override void Dispose(bool disposing) { if (disposing) timeout?.Dispose(); base.Dispose(disposing); }
        }
    }
}

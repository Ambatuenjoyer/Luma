using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace GoveeDreamView
{
    // Local control for other programs, such as the Luma desktop: one JSON request, one JSON reply.
    // Only the signed-in user on this PC can connect.
    internal sealed class LumaPipe : IDisposable
    {
        public const string DefaultName = "LightControl.v1";
        private const int MaxRequest = 16384;
        private readonly Func<Dictionary<string, object>, object> _answer;
        private readonly string _name;
        private readonly CancellationTokenSource _stop = new CancellationTokenSource();

        public LumaPipe(LightHub hub, string name = DefaultName)
        {
            _answer = q => hub.Handle(q, true); _name = name; // Luma's panel, so a person
            for (int i = 0; i < 2; i++) new Thread(Serve) { IsBackground = true, Name = "luma-pipe" }.Start();
        }

        internal LumaPipe(string name, Func<Dictionary<string, object>, object> answer)
        {
            _answer = answer; _name = name;
            for (int i = 0; i < 2; i++) new Thread(Serve) { IsBackground = true, Name = "session-ipc" }.Start();
        }

        private NamedPipeServerStream Open()
        {
            var rules = new PipeSecurity();
            var me = WindowsIdentity.GetCurrent().User;
            rules.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.NetworkSid, null), PipeAccessRights.FullControl, AccessControlType.Deny));
            rules.AddAccessRule(new PipeAccessRule(me, PipeAccessRights.ReadWrite | PipeAccessRights.CreateNewInstance, AccessControlType.Allow));
            return new NamedPipeServerStream(_name, PipeDirection.InOut, 2, PipeTransmissionMode.Message, PipeOptions.Asynchronous, MaxRequest, 65536, rules);
        }

        private void Serve()
        {
            while (!_stop.IsCancellationRequested)
            {
                try
                {
                    using (var pipe = Open())
                    {
                        pipe.WaitForConnectionAsync(_stop.Token).GetAwaiter().GetResult();
                        // A client that connects and then says nothing must not block the next one.
                        using (var limit = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token))
                        using (limit.Token.Register(() => { try { pipe.Dispose(); } catch { } }))
                        {
                            limit.CancelAfter(_name.StartsWith("Luma.Agent.") ? 20000 : 3000);
                            var reply = Encoding.UTF8.GetBytes(Answer(pipe));
                            pipe.Write(reply, 0, reply.Length);
                            pipe.WaitForPipeDrain();
                        }
                    }
                }
                catch (OperationCanceledException) { }
                catch (ObjectDisposedException) { }
                catch (IOException) { }
                catch (Exception ex) { Log.Write("Luma pipe: " + ex.Message); if (_stop.Token.WaitHandle.WaitOne(5000)) return; }
            }
        }

        private string Answer(NamedPipeServerStream pipe)
        {
            var json = new JavaScriptSerializer();
            try
            {
                var all = new MemoryStream();
                var buf = new byte[4096];
                do
                {
                    int n = pipe.Read(buf, 0, buf.Length);
                    if (n == 0) break;
                    all.Write(buf, 0, n);
                    if (all.Length > (_name.StartsWith("Luma.Agent.") ? 256 * 1024 : MaxRequest)) throw new ArgumentException("Request too large.");
                } while (!pipe.IsMessageComplete);
                return json.Serialize(_answer(json.Deserialize<Dictionary<string, object>>(Encoding.UTF8.GetString(all.ToArray())) ?? new Dictionary<string, object>()));
            }
            catch (Exception ex) when (ex is ArgumentException || ex is InvalidOperationException || ex is FormatException || ex is InvalidCastException || ex is KeyNotFoundException || ex is OverflowException)
            {
                return json.Serialize(new Dictionary<string, object> { ["error"] = ex.Message });
            }
        }
        public void Dispose() => _stop.Cancel();
    }
}

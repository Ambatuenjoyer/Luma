using System;
using System.Collections;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // One session window receives hotkeys even while Desktop is closed.
    // The form only passes typed, single-use requests back to Core.
    internal sealed class DisplayPanel : NativeWindow, IDisposable
    {
        private readonly SynchronizationContext ui;
        private readonly EventWaitHandle open = new EventWaitHandle(false, EventResetMode.AutoReset, @"Local\Luma.Agent.v1.Displays");
        private readonly RegisteredWaitHandle show;
        private readonly Dictionary<int,string> keys = new Dictionary<int,string>();
        private readonly object gate = new object();
        private string ticket, keySignature;
        private Row queued, display, sound, settings;
        private DateTime expires;
        private bool disposed;
        private Form form;
        private ComboBox profiles, outputs;
        private Label status, monitors, state, shortcut;
        private TextBox newName;
        private Button activate, delete, save, restore, release, select, bind, unbind;
        private readonly System.Windows.Forms.Timer expiry = new System.Windows.Forms.Timer { Interval=1000 };
        private string conflicts = "";
        private bool pending => ticket != null;

        public DisplayPanel(SynchronizationContext context)
        {
            ui = context;
            CreateHandle(new CreateParams { Caption="Luma display shortcuts", Parent = new IntPtr(-3) });
            show = ThreadPool.RegisterWaitForSingleObject(open, (_, __) => ui.Post(_ => ShowPanel(), null), null, Timeout.Infinite, false);
            expiry.Tick += (_, __) => {
                if (!pending || DateTime.UtcNow < expires) return;
                lock (gate) { queued = null; ticket = null; }
                expiry.Stop();
                Report("No response from Core. Check the current layout before trying again.");
                Render();
            };
        }

        private static string TextOf(Row row, string key) =>
            row != null && row.TryGetValue(key,out var v) ? Convert.ToString(v) ?? "" : "";
        private static bool Flag(Row row, string key) =>
            row != null && row.TryGetValue(key,out var v) && v is bool yes && yes;
        private static Row Child(Row row,string key) =>
            row != null && row.TryGetValue(key,out var v) ? v as Row : null;
        private static IEnumerable<Row> Rows(Row row,string key) =>
            row != null && row.TryGetValue(key,out var v) && v is IEnumerable all ?
                all.OfType<Row>() : Enumerable.Empty<Row>();

        public void Sync(Row data) => ui.Post(_ => {
            if (disposed) return;
            display = Child(data,"display"); sound = Child(data,"audio"); settings = Child(data,"settings");
            try { UpdateKeys(); Render(); }
            catch (Exception ex) { Log.Write("Display panel refresh: " + ex.Message); }
        },null);

        public object Take()
        {
            lock (gate)
            {
                if (queued == null || DateTime.UtcNow > expires) return new { };
                var request = new { ticket, command = queued };
                queued = null;
                return request;
            }
        }

        public void Done(Row data) => ui.Post(_ => {
            if (disposed || TextOf(data,"ticket") != ticket) return;
            lock (gate) { ticket = null; queued = null; }
            expiry.Stop();
            var result=Child(data,"result");
            var message=TextOf(result,"detail");
            if (message.Length==0) message=TextOf(result,"error").Replace('_',' ');
            if (TextOf(result,"status")=="ok") Report("Command completed.");
            else { ShowPanel(); Report(message.Length==0 ? "Could not complete the request." : message); }
            Render();
        },null);

        private void Report(string text)
        {
            if (form != null && !form.IsDisposed) status.Text=text;
        }

        private static bool Wake()
        {
            try {
                using var signal=EventWaitHandle.OpenExisting(@"Local\Luma.Core.v1.Displays");
                return signal.Set();
            } catch (WaitHandleCannotBeOpenedException) { return false; }
              catch (UnauthorizedAccessException) { return false; }
        }

        private void Run(string op,string id=null,bool confirm=false,string audioId=null)
        {
            if (pending) { Report("A display command is already running."); return; }
            var command = new Row { ["op"]=op, ["confirm"]=confirm };
            if (id!=null) command["id"]=id;
            if (audioId!=null) command["audio_id"]=audioId;
            lock (gate) {
                ticket=Guid.NewGuid().ToString("N"); queued=command;
                expires=DateTime.UtcNow.AddSeconds(110);
            }
            if (!Wake()) {
                lock (gate) {ticket=null;queued=null;}
                ShowPanel(); Report("Start Luma Core to manage displays."); return;
            }
            Report("Waiting for Windows…"); expiry.Start(); Render();
        }

        [DllImport("user32.dll")] private static extern bool RegisterHotKey(IntPtr hwnd,int id,uint mods,uint key);
        [DllImport("user32.dll")] private static extern bool UnregisterHotKey(IntPtr hwnd,int id);

        private void ClearKeys()
        {
            foreach (var id in keys.Keys) UnregisterHotKey(Handle,id);
            keys.Clear();
        }

        private static bool Parse(string binding,out uint mods,out uint key)
        {
            mods=0x4000; key=0; // MOD_NOREPEAT
            foreach (var part in binding.Split('+')) {
                var value=part.Trim().ToUpperInvariant();
                switch (value) {
                    case "ALT": mods|=1;break;
                    case "CTRL":case "CONTROL":case "COMMANDORCONTROL":mods|=2;break;
                    case "SHIFT":mods|=4;break;
                    case "WIN":case "SUPER":case "META":mods|=8;break;
                    default:
                        if (key!=0) return false;
                        if (value.StartsWith("DIGIT")) value=value.Substring(5);
                        if (value.StartsWith("KEY") && value.Length==4) value=value.Substring(3);
                        if (value.Length==1 && char.IsLetterOrDigit(value[0]) && value[0]<128) key=value[0];
                        else if (Enum.TryParse<Keys>(value,true,out var vk) && (int)vk>0 && (int)vk<255) key=(uint)vk;
                        else return false;
                        break;
                }
            }
            return key!=0 && mods!=0x4000;
        }

        private void UpdateKeys()
        {
            var definitions=Rows(display,"profiles").Where(p=>TextOf(p,"shortcut")!="").ToArray();
            var enabled=Flag(settings,"profile_hotkeys") && !Flag(display,"standalone") && TextOf(display,"quality")=="confirmed";
            string signature=enabled ? string.Join("\n",definitions.Select(p=>TextOf(p,"name")+"\t"+TextOf(p,"shortcut"))) : "";
            if (signature==keySignature && conflicts=="") return;
            ClearKeys(); conflicts=""; keySignature=signature;
            if (!enabled) return;
            int id=100;
            foreach (var p in definitions) {
                string binding=TextOf(p,"shortcut");
                if (Parse(binding,out var mods,out var key) && RegisterHotKey(Handle,id,mods,key))
                    keys[id++]=TextOf(p,"name");
                else conflicts+=" "+binding;
            }
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg==0x0312 && keys.TryGetValue(m.WParam.ToInt32(),out var name)) {
                Run("display.apply",name); return;
            }
            base.WndProc(ref m);
        }

        private sealed class Choice
        {
            public string Id, Caption;
            public override string ToString() => Caption;
        }
        private static string Selected(ComboBox box) => (box.SelectedItem as Choice)?.Id;
        private static void Fill(ComboBox box,IEnumerable<Choice> items,string preferred)
        {
            if (box.DroppedDown) return;
            var old=Selected(box);
            var choices=items.ToArray();
            if (box.Items.Cast<Choice>().Select(c=>(c.Id,c.Caption)).SequenceEqual(choices.Select(c=>(c.Id,c.Caption)))) return;
            box.BeginUpdate();
            try {
                box.Items.Clear(); box.Items.AddRange(choices);
                box.SelectedItem=choices.FirstOrDefault(c=>c.Id==old) ??
                    choices.FirstOrDefault(c=>c.Id==preferred) ?? choices.FirstOrDefault();
            } finally { box.EndUpdate(); }
        }

        private static string MonitorLine(Row m)
        {
            string name=TextOf(m,"name");
            if (!Flag(m,"active")) return name+"   ·   Inactive";
            var size=Child(m,"resolution");
            double.TryParse(TextOf(m,"refresh_mhz"),out double rate);
            var hdr=TextOf(m,"hdr");
            return name+"   ·   "+TextOf(size,"width")+" × "+TextOf(size,"height")+"   ·   "+
                (rate/1000).ToString("0.##")+" Hz   ·   "+TextOf(m,"rotation").Replace('_',' ')+
                (hdr=="" ? "" : Flag(m,"hdr") ? "   ·   HDR" : "   ·   SDR")+(Flag(m,"primary") ? "   ·   Primary" : "");
        }

        private void Render()
        {
            if (form==null || form.IsDisposed) return;
            var active=TextOf(display,"active");
            var requested=TextOf(display,"requested");
            if (active=="" && display!=null && display.TryGetValue("matches",out var matches) && matches is IEnumerable names)
                active=string.Join(" or ",names.OfType<string>());
            bool external=Flag(display,"standalone");
            bool live=!external && !pending && TextOf(display,"quality")=="confirmed";
            state.Text=external ? "Monarch is running. Profile changes go through its existing session.\r\nActive   "+(active=="" ? "Custom" : active) :
                display==null ? "Waiting for Core…" : TextOf(display,"quality")!="confirmed" ?
                "Display information unavailable. "+TextOf(display,"error") :
                "Active   "+(active=="" ? "Custom" : active)+"     /     Selected   "+(requested=="" ? "None" : requested);
            monitors.Text=string.Join(Environment.NewLine,Rows(display,"monitors").Select(MonitorLine));
            Fill(profiles,Rows(display,"profiles").Select(p=>new Choice { Id=TextOf(p,"name"),
                Caption=TextOf(p,"name")+(Child(p,"audio")==null ? "" : "   /   "+TextOf(Child(p,"audio"),"name"))+(TextOf(p,"shortcut")=="" ? "" : "     ·     "+TextOf(p,"shortcut")) }),active);
            string current=TextOf(Child(sound,"defaults"),"multimedia");
            Fill(outputs,Rows(sound,"devices").Where(d=>Flag(d,"available")).Select(d=>new Choice {
                Id=TextOf(d,"id"), Caption=TextOf(d,"name")+(TextOf(d,"id")==current ? "    (current)" : "") }),current);
            shortcut.Text=conflicts!="" ? "Unavailable shortcuts:"+conflicts :
                Flag(display,"recovery_pending") ? "Recovery pending. Use Restore to retry." :
                TextOf(display,"last_error")!="" ? TextOf(display,"last_error") :
                profiles.Items.Count==0 ? "Save your current Windows layout to create a profile." :
                "Release stops automatic reapplication. Restore returns to the previous layout.";
            activate.Enabled=(live || (external && !pending)) && profiles.Items.Count>0;
            delete.Enabled=live && profiles.Items.Count>0;
            save.Enabled=restore.Enabled=live;
            bind.Enabled=live && profiles.Items.Count>0 && outputs.Items.Count>0;
            unbind.Enabled=live && profiles.Items.Count>0;
            select.Enabled=!external && !pending && outputs.Items.Count>0;
            release.Enabled=!pending && requested!="";
        }

        private void ShowPanel()
        {
            if (disposed) return;
            if (form==null || form.IsDisposed) Build();
            form.Show(); form.WindowState=FormWindowState.Normal; form.Activate();
            Render();
            if (!Wake()) Report("Luma Core is unavailable.");
        }

        private void Build()
        {
            var bg=Color.FromArgb(22,24,29);
            var card=Color.FromArgb(38,41,49);
            var accent=Color.FromArgb(178,205,252);
            form=new Form { Text="Luma Displays", StartPosition=FormStartPosition.CenterScreen,
                ClientSize=new Size(650,574), Font=new Font("Segoe UI",10), BackColor=bg, ForeColor=Color.WhiteSmoke,
                FormBorderStyle=FormBorderStyle.FixedDialog, MaximizeBox=false, AutoScaleMode=AutoScaleMode.Dpi,
                AutoScaleDimensions=new SizeF(96,96), AutoScroll=true };
            Label Line(string name,int y,int h=26,bool title=false) {
                var label=new Label { Text=name, Left=24, Top=y, Width=602, Height=h, AutoEllipsis=true,
                    ForeColor=title ? accent : Color.Gainsboro, Font=title ? new Font(form.Font,FontStyle.Bold) : form.Font };
                form.Controls.Add(label);return label;
            }
            ComboBox ListAt(int y,int width) {
                var box=new ComboBox { Left=24,Top=y,Width=width,DropDownStyle=ComboBoxStyle.DropDownList,
                    BackColor=card, ForeColor=Color.WhiteSmoke,FlatStyle=FlatStyle.Flat };
                form.Controls.Add(box); return box;
            }
            Button ActionAt(string title,int x,int y,int width,Action handler) {
                var b=new Button { Left=x,Top=y,Width=width,Height=32,Text=title,FlatStyle=FlatStyle.Flat,
                    BackColor=card,ForeColor=Color.WhiteSmoke,UseVisualStyleBackColor=false };
                b.FlatAppearance.BorderSize=0; b.Click+=(_,__)=>handler(); form.Controls.Add(b);return b;
            }
            Line("DISPLAYS",20,24,true);
            state=Line("",48,40); monitors=Line("",91,65);
            Line("PROFILES",164,24,true);
            profiles=ListAt(192,381);
            activate=ActionAt("Apply",417,189,102,()=>Run("display.apply",Selected(profiles)));
            delete=ActionAt("Delete",527,189,99,()=>{
                var id=Selected(profiles);
                if (MessageBox.Show(form,"Delete “"+id+"” from Luma? The original Monarch file stays intact.",
                    "Delete profile",MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)==DialogResult.Yes)
                    Run("display.delete",id,true);
            });
            newName=new TextBox { Left=24,Top=235,Width=381,MaxLength=128,BackColor=card,ForeColor=Color.WhiteSmoke,BorderStyle=BorderStyle.FixedSingle };
            form.Controls.Add(newName);
            save=ActionAt("Save current layout",417,231,209,()=>{
                string name=newName.Text.Trim();
                if (name=="") {Report("Enter a new profile name first.");newName.Focus();return;}
                Run("display.save",name);
            });
            release=ActionAt("Release selection",24,276,184,()=>Run("display.release"));
            restore=ActionAt("Restore previous layout",217,276,218,()=>{
                if (MessageBox.Show(form,"Restore the previous monitor layout and its saved audio settings?",
                    "Restore layout",MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)==DialogResult.Yes)
                    Run("display.restore",null,true);
            });
            ActionAt("Refresh",445,276,181,()=>{Wake();Report("Reading Windows output state.");});
            shortcut=Line("",320,42);
            Line("AUDIO OUTPUT",372,24,true);
            outputs=ListAt(402,381);
            select=ActionAt("Switch output",417,399,209,()=>Run("audio.select",Selected(outputs)));
            bind=ActionAt("Use output for selected profile",24,443,292,()=>Run("display.bind_audio",Selected(profiles),false,Selected(outputs)));
            unbind=ActionAt("Remove audio binding",326,443,300,()=>Run("display.clear_audio",Selected(profiles)));
            status=Line("Changes apply to this Windows session.",495,65);
        }

        public void Dispose()
        {
            disposed=true;
            show.Unregister(null);open.Dispose();expiry.Dispose();
            ClearKeys(); form?.Dispose(); DestroyHandle();
        }
    }
}

using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
using Row = System.Collections.Generic.Dictionary<string, object>;

namespace GoveeDreamView
{
    // "Displays" in Luma's settings: monitor profiles and sound output, as pages in the same form as those of LightSettings.
    // One hidden session window receives the shortcuts of the profiles even while the shell is closed.
    // Everything only passes typed, single-use requests to Core and shows what Core last saw.
    internal sealed class DisplayPages : NativeWindow, IDisposable
    {
        private readonly SynchronizationContext ui;
        private readonly Action failed; // tells of a failure nobody is looking at
        private readonly Dictionary<int,string> keys = new Dictionary<int,string>();
        private readonly object gate = new object();
        private string ticket, keySignature;
        private Row queued, display, sound, settings;
        private DateTime expires, looked, woken, reported;
        private bool disposed, core = true, wrong;
        private string report = "", conflicts = "", unusable = "";
        private readonly System.Windows.Forms.Timer expiry = new System.Windows.Forms.Timer { Interval=1000 };
        private string draftOf = "", draft = ""; // where the screens of a profile, or those that are on, were dragged to, "id,x,y;id,x,y"
        private bool draftSending, draftSaved;
        private void Forget() { draftOf=draft=""; draftSaved=false; }
        private bool pending => ticket != null;

        public DisplayPages(SynchronizationContext context, Action failed)
        {
            ui = context; this.failed = failed;
            CreateHandle(new CreateParams { Caption="Luma display shortcuts", Parent = new IntPtr(-3) });
            ListenDark();
            expiry.Tick += (_, __) => {
                if (!pending || DateTime.UtcNow < expires) return;
                lock (gate) { queued = null; ticket = null; }
                expiry.Stop();
                Report("No response from Core. Check the current layout before trying again.", true);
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
            if (draftSaved) Forget();
            try { if (!darkFree) ListenDark(); UpdateKeys(); }
            catch (Exception ex) { Log.Write("Display pages: " + ex.Message); }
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
            bool arranging=draftSending; draftSending=false;
            if (TextOf(result,"status")=="ok") { draftSaved=arranging; Report("Done.", false); }
            else Report(message.Length==0 ? "Could not complete the request." : message, true);
        },null);

        // What went wrong stays until the next request. If no page is open, for example after a shortcut, the shell tells it.
        private void Report(string text, bool bad)
        {
            report=text; wrong=bad; reported=DateTime.UtcNow;
            if (bad && DateTime.UtcNow-looked>TimeSpan.FromSeconds(5)) failed();
        }

        private static bool Wake()
        {
            try {
                using var signal=EventWaitHandle.OpenExisting(@"Local\Luma.Core.v1.Displays");
                return signal.Set();
            } catch (WaitHandleCannotBeOpenedException) { return false; }
              catch (UnauthorizedAccessException) { return false; }
        }

        private void Run(string op,string id=null,bool confirm=false,string audioId=null,Row[] places=null)
        {
            if (pending) return; // The page says that one is running.
            var command = new Row { ["op"]=op, ["confirm"]=confirm };
            if (id!=null) command["id"]=id;
            if (audioId!=null) command["audio_id"]=audioId;
            if (places!=null) command["places"]=places;
            draftSending=places!=null;
            lock (gate) {
                ticket=Guid.NewGuid().ToString("N"); queued=command;
                expires=DateTime.UtcNow.AddSeconds(110);
            }
            report="";
            if (!(core=Wake())) {
                lock (gate) {ticket=null;queued=null;}
                Report("Luma Core is not running.", true); return;
            }
            expiry.Start();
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
                        if (value.StartsWith("ARROW")) value=value.Substring(5);
                        if (value.StartsWith("DIGIT")) value=value.Substring(5);
                        if (value.StartsWith("KEY") && value.Length==4) value=value.Substring(3);
                        if (value.Length==1 && char.IsLetterOrDigit(value[0]) && value[0]<128) key=value[0];
                        else if (Enum.TryParse<Keys>(value,true,out var vk) && (int)vk>0 && (int)vk<255) key=(uint)vk;
                        else return false;
                        break;
                }
            }
            return key!=0 && Free(mods,key);
        }

        // Alone, only keys that type nothing: a letter would be lost to every other program. Monarch's profiles use Page Up and Page Down.
        private static bool Free(uint mods,uint key) =>
            mods!=0x4000 || key==0x13 || key>=0x21 && key<=0x24 || key==0x2D || key>=0x60 && key<=0x87 || key==0x91;

        // The keys that turn the monitors off. They work without Core and whoever switches the profiles.
        private const int DarkKey=99;
        private string dark=MonitorsOff.Keys;
        private bool darkFree=true; // false: another program has them

        private bool ListenDark()
        {
            UnregisterHotKey(Handle,DarkKey);
            darkFree=dark=="" || ReadDark(dark,out var mods,out var key,out _) && RegisterHotKey(Handle,DarkKey,mods,key);
            return darkFree;
        }

        private static bool ReadDark(string text,out uint mods,out uint key,out string clean)
        {
            mods=0x4000; key=0;
            if (!Hotkeys.Parse(text,out var all,out clean) || Hotkeys.Reserved(all)) return false;
            foreach (var held in all.Take(all.Length-1))
                mods|=held==Keys.Menu ? 1u : held==Keys.ControlKey ? 2u : held==Keys.ShiftKey ? 4u : 8u;
            key=(uint)all.Last();
            return Free(mods,key);
        }

        private void SetDark(string text)
        {
            string before=dark, clean="";
            if (text!="" && !ReadDark(text,out _,out _,out clean)) { Report("Luma cannot use these keys. Write them like Ctrl+Alt+End or F13.",false); return; }
            dark=clean;
            if (!ListenDark()) { dark=before; ListenDark(); Report(clean+" is used by another program or a profile.",false); return; }
            try { MonitorsOff.Keys=dark; Report(dark=="" ? "No keys for it now." : dark+" turns the monitors off.",false); }
            catch (Exception ex) when (ex is System.IO.IOException || ex is UnauthorizedAccessException) { Report("The keys could not be saved: "+ex.Message,false); }
        }

        private void UpdateKeys()
        {
            var definitions=Rows(display,"profiles").Where(p=>TextOf(p,"shortcut")!="").ToArray();
            var enabled=Flag(settings,"profile_hotkeys") && !Flag(display,"standalone") && TextOf(display,"quality")=="confirmed";
            string signature=enabled ? string.Join("\n",definitions.Select(p=>TextOf(p,"name")+"\t"+TextOf(p,"shortcut"))) : "";
            if (signature==keySignature && conflicts=="") return;
            ClearKeys(); conflicts=""; unusable=""; keySignature=signature;
            if (!enabled) return;
            int id=100;
            foreach (var p in definitions) {
                string binding=TextOf(p,"shortcut");
                if (!Parse(binding,out var mods,out var key)) unusable+=" "+binding;
                else if (RegisterHotKey(Handle,id,mods,key)) keys[id++]=TextOf(p,"name");
                else conflicts+=" "+binding;
            }
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg==0x0312 && m.WParam.ToInt32()==DarkKey) { MonitorsOff.Soon(); return; }
            if (m.Msg==0x0312 && keys.TryGetValue(m.WParam.ToInt32(),out var name)) {
                Run("display.apply",name); return;
            }
            base.WndProc(ref m);
        }

        private static string MonitorLine(Row m)
        {
            if (!Flag(m,"active")) return "Off";
            var size=Child(m,"resolution");
            double.TryParse(TextOf(m,"refresh_mhz"),out double rate);
            var hdr=TextOf(m,"hdr");
            return TextOf(size,"width")+" × "+TextOf(size,"height")+", "+
                (rate/1000).ToString("0.##")+" Hz"+(TextOf(m,"rotation").ToLowerInvariant()=="landscape" ? "" : ", "+TextOf(m,"rotation").Replace('_',' ').ToLowerInvariant())+
                (hdr=="" ? "" : Flag(m,"hdr") ? ", HDR" : ", SDR")+(Flag(m,"primary") ? ", main" : "");
        }

        // {"op":"setup","id":"displays"} and setup.do as in LightSettings. Called by the pipe; all state belongs to the UI thread.
        public Row Ask(Row q)
        {
            Row reply = null; Exception error = null;
            ui.Send(_ => { try { reply = Answer(q); } catch (Exception ex) { error = ex; } }, null);
            if (error is ArgumentException) throw new ArgumentException(error.Message);
            if (error != null) { Log.Write("Displays: " + error.Message); throw new InvalidOperationException("Displays are not available."); }
            return reply;
        }

        private Row Answer(Row q)
        {
            string op=TextOf(q,"op"), id=TextOf(q,"id");
            looked=DateTime.UtcNow;
            // A look at the page asks Core for a fresh reading, now and then.
            if (op=="setup" && !pending && looked-woken>TimeSpan.FromSeconds(10)) { woken=looked; core=Wake(); }
            var rows=Page(id,out var title);
            if (op=="setup.do") {
                string key=TextOf(q,"key"), text=TextOf(q,"path").Trim();
                if (!rows.Any(r=>TextOf(r,"key")==key && (TextOf(r,"type")=="button" || TextOf(r,"type")=="entry" || TextOf(r,"type")=="screens"))) throw new ArgumentException("Unknown action.");
                Do(id,key,text);
                rows=Page(id,out title);
            } else if (op!="setup") throw new ArgumentException("Unknown op.");
            return new Row { ["id"]=id, ["title"]=title, ["note"]=Note(id), ["picked"]=false, ["missing"]=new string[0], ["settings"]=rows };
        }

        private static readonly string ProfilePage="displays.profile:", BindPage="displays.bind:", DeletePage="displays.delete:", ScreenPage="displays.monitor:", ArrangePage="displays.arrange:";

        private static Row[] Places(string text)
        {
            var places=text.Split(';').Select(p=>p.Split(',')).Select(p=>
                p.Length==3 && int.TryParse(p[1],out var x) && int.TryParse(p[2],out var y) ? new Row { ["id"]=p[0], ["x"]=x, ["y"]=y } : null).ToArray();
            if (places.Length>16 || places.Contains(null)) throw new ArgumentException("That is no arrangement.");
            return places;
        }

        private const string OnNow="\n"; // in place of the name of a profile, which has no line break

        // The screens that are on, in the form of those of a profile.
        private Row[] Shown() => Rows(display,"monitors").Where(m=>Known && Flag(m,"active") && Child(m,"position")!=null && Child(m,"resolution")!=null).Select(m=>new Row {
            ["id"]=TextOf(m,"id"), ["name"]=TextOf(m,"name"), ["main"]=Flag(m,"primary"),
            ["x"]=Child(m,"position")["x"], ["y"]=Child(m,"position")["y"], ["width"]=Child(m,"resolution")["width"], ["height"]=Child(m,"resolution")["height"] }).ToArray();

        // Screens as the shell draws them: "id|x|y|width|height|main|name", at the place they were dragged to.
        private string[] Screens(string of,Row[] screens)
        {
            var moved=draft!="" && draftOf==of ? Places(draft).ToDictionary(p=>TextOf(p,"id")) : null;
            if (moved!=null && (moved.Count!=screens.Length || screens.Any(s=>!moved.ContainsKey(TextOf(s,"id"))))) { Forget(); moved=null; }
            return screens.Select(s=>{
                var at=moved==null ? s : moved[TextOf(s,"id")];
                return string.Join("|",TextOf(s,"id"),TextOf(at,"x"),TextOf(at,"y"),TextOf(s,"width"),TextOf(s,"height"),Flag(s,"main") ? "1" : "0",TextOf(s,"name"));
            }).ToArray();
        }

        private void Do(string id,string key,string text)
        {
            string output=key.StartsWith("output:") ? key.Substring(7) : null;
            if (key=="save") {
                if (text.Length==0 || text.Length>128) throw new ArgumentException("A name is needed.");
                Run("display.save",text);
            }
            else if (key=="dark") MonitorsOff.Soon();
            else if (key=="dark_keys") SetDark(text);
            else if (key=="dark_none") SetDark("");
            else if (key=="release") Run("display.release");
            else if (key=="restore") Run("display.restore",null,true);
            else if (key=="move") { Places(text); draftOf=id=="displays" ? OnNow : id.Substring(ArrangePage.Length); draft=text; draftSaved=false; report=""; }
            else if (key=="forget") Forget();
            else if (key=="arrange" && id=="displays") { var used=TextOf(display,"active"); if (used!="") Run("display.arrange",used,false,null,Places(draft)); else Run("display.move",null,false,null,Places(draft)); }
            else if (key=="arrange") Run("display.arrange",id.Substring(ArrangePage.Length),false,null,Places(draft));
            else if (key=="update") Run("display.update",id.Substring(ProfilePage.Length));
            else if (key=="always") Run("display.always",id.Substring(ScreenPage.Length));
            else if (key=="not_always") Run("display.not_always",id.Substring(ScreenPage.Length));
            else if (key=="apply") Run("display.apply",id.Substring(ProfilePage.Length));
            else if (key=="delete") Run("display.delete",id.Substring(DeletePage.Length),true);
            else if (key=="unbind") Run("display.clear_audio",id.Substring(BindPage.Length));
            else if (output!=null && id=="displays.sound") Run("audio.select",output);
            else if (output!=null) Run("display.bind_audio",id.Substring(BindPage.Length),false,output);
        }

        private bool External => Flag(display,"standalone");
        private bool Known => core && TextOf(display,"quality")=="confirmed";
        private bool Live => Known && !External && !pending; // Luma may change things now
        private string Active()
        {
            var active=TextOf(display,"active");
            if (active=="" && display!=null && display.TryGetValue("matches",out var matches) && matches is IEnumerable names)
                active=string.Join(" or ",names.OfType<string>());
            return active;
        }

        private string Note(string id)
        {
            if (pending) return "Waiting for Windows. This can take a while.";
            if (report!="" && (wrong || DateTime.UtcNow-reported<TimeSpan.FromSeconds(20))) return report;
            if (id=="displays.dark") return !darkFree ? dark+" is used by another program. Choose other keys." : "The PC keeps running. A key or the mouse turns them back on.";
            if (!core) return "Luma Core is not running.";
            if (display==null) return "Waiting for Luma Core.";
            if (!Known) return "Windows does not tell about the displays right now. "+TextOf(display,"error");
            if (External) return "Monarch is running. Profiles are applied through it; close it to change them here.";
            if (id.StartsWith(ArrangePage)) return External ? "Close Monarch to arrange the screens here." : "Drag the screens to where they stand on your desk.";
            if (id.StartsWith(ScreenPage)) return "For a screen that is not always there, such as a drawing tablet: while it is connected, every profile turns it on. Otherwise the profiles leave it out. It gets the place it has now, or the nearest free one.";
            if (id=="displays.restore") return "This brings back the monitor layout from before the last change, with its sound output.";
            if (id.StartsWith(DeletePage)) return "This deletes the profile from Luma. The original Monarch file stays as it is.";
            if (id=="displays.save") return "This saves which monitors are on, where they stand, and their resolution.";
            if (id=="displays.profiles" && !Rows(display,"profiles").Any()) return "Save how your monitors are set up now to make the first profile.";
            if (id=="displays.shortcuts" && !Flag(settings,"profile_hotkeys")) return "The shortcuts are turned off in Luma Core.";
            if (id!="displays" && id!="displays.shortcuts") return "";
            return unusable!="" ? "Shortcuts that need Ctrl, Alt, Shift or Win as well:"+unusable :
                conflicts!="" ? "Shortcuts used by another program:"+conflicts :
                Flag(display,"recovery_pending") ? "The last change was not finished. Restore the previous layout under Profiles to try again." :
                id!="displays" ? "" : TextOf(display,"last_error")!="" ? TextOf(display,"last_error") :
                (Active()!="" ? Active()+" is in use." : "In none of the saved profiles.")+(Shown().Length>1 && Live ? " Drag the screens to where they stand." : "");
        }

        private static Row Item(string type,string key,string label,object value=null,string hint="") => new Row {
            ["type"]=type, ["key"]=key, ["label"]=label, ["value"]=value, ["hint"]=hint, ["values"]=new string[0], ["min"]=0, ["max"]=0, ["step"]=0 };

        private IEnumerable<Row> Outputs(string marked,string word) => Rows(sound,"devices").Where(d=>Flag(d,"available")).Select(d=>
            Item("button","output:"+TextOf(d,"id"),TextOf(d,"name")+(TextOf(d,"id")==marked ? " ("+word+")" : "")));

        private List<Row> Page(string id,out string title)
        {
            var rows=new List<Row>();
            string now=Active(), requested=TextOf(display,"requested"), current=TextOf(Child(sound,"defaults"),"multimedia");
            var profiles=Rows(display,"profiles").ToArray();
            if (id=="displays") {
                title="Displays";
                var monitors=Rows(display,"monitors").ToArray();
                // What is on right now. Dragged, it can be used at once; a profile in use then keeps it too.
                var shown=Shown();
                if (shown.Length>0) {
                    var canvas=Item("screens",Live && shown.Length>1 ? "move" : "","On now"); canvas["values"]=Screens(OnNow,shown); rows.Add(canvas);
                    if (Live && draft!="" && draftOf==OnNow) {
                        rows.Add(Item("button","arrange",TextOf(display,"active")=="" ? "Use this arrangement" : "Use it and save it in "+TextOf(display,"active")));
                        rows.Add(Item("button","forget","Put them back"));
                        return rows;
                    }
                }
                int on=monitors.Count(m=>Flag(m,"active")), shortcuts=profiles.Count(p=>TextOf(p,"shortcut")!="");
                rows.Add(Item("page","displays.profiles","Profiles",null,!Known ? "Not known now" : now!="" ? now+" in use" : profiles.Length==0 ? "None yet" : "None in use"));
                rows.Add(Item("page","displays.monitors","Monitors",null,on+" of "+monitors.Length+" on"));
                rows.Add(Item("page","displays.sound","Sound output",null,Rows(sound,"devices").Where(d=>TextOf(d,"id")==current).Select(d=>TextOf(d,"name")).FirstOrDefault() ?? "None"));
                rows.Add(Item("page","displays.shortcuts","Shortcuts",null,unusable!="" ? "Some do not work" : conflicts!="" ? "Some are taken by another program" : !Flag(settings,"profile_hotkeys") ? "Off for the profiles" : shortcuts==1 ? "For 1 profile and monitors off" : shortcuts>1 ? "For "+shortcuts+" profiles and monitors off" : "For turning the monitors off"));
                rows.Add(Item("button","dark","Turn the monitors off"));
                return rows;
            }
            if (id=="displays.profiles") {
                title="Profiles";
                foreach (var p in profiles) {
                    var parts=new[] { TextOf(p,"name")==TextOf(display,"active") ? "In use" : "", TextOf(Child(p,"audio"),"name"), TextOf(p,"shortcut") }.Where(x=>x!="").ToArray();
                    rows.Add(Item("page",ProfilePage+TextOf(p,"name"),TextOf(p,"name"),null,parts.Length==0 ? "Use, change or delete" : string.Join(", ",parts)));
                }
                if (rows.Count==0) rows.Add(Item("text","",Known ? "None yet" : "Not known now"));
                rows.Add(Item("page","displays.save","Save current layout",null,"As a new profile"));
                rows.Add(Item("page","displays.restore","Previous layout",null,"Undo the last change"));
                if (requested!="" && !pending) {
                    rows.Add(Item("text","","Applied again by itself",requested));
                    rows.Add(Item("button","release","Stop applying it again"));
                }
                return rows;
            }
            if (id=="displays.save") {
                title="Save current layout";
                rows.Add(Live ? Item("entry","save","Name of the profile") : Item("text","","Not possible now"));
                return rows;
            }
            if (id=="displays.shortcuts") {
                title="Shortcuts";
                rows.Add(Item("page","displays.dark","Turn the monitors off",null,dark=="" ? "None" : darkFree ? dark : dark+", used by another program"));
                rows.AddRange(profiles.Select(p=>Item("text","",TextOf(p,"name"),TextOf(p,"shortcut")=="" ? "None" : TextOf(p,"shortcut"))));
                if (profiles.Length==0) rows.Add(Item("text","",Known ? "No profiles yet" : "Not known now"));
                return rows;
            }
            if (id=="displays.dark") {
                title="Turn the monitors off";
                rows.Add(Item("text","","Keys",dark=="" ? "None" : dark));
                rows.Add(Item("entry","dark_keys","Other keys, such as "+MonitorsOff.Usual));
                if (dark!="") rows.Add(Item("button","dark_none","No keys for it"));
                rows.Add(Item("button","dark","Turn them off now"));
                return rows;
            }
            if (id=="displays.monitors") {
                title="Monitors";
                rows.AddRange(Rows(display,"monitors").Select(m=>Item("page",ScreenPage+TextOf(m,"id"),TextOf(m,"name"),null,MonitorLine(m)+(Flag(m,"always") ? ", with every profile" : ""))));
                if (rows.Count==0) rows.Add(Item("text","","None found"));
                return rows;
            }
            if (id=="displays.sound") {
                title="Sound output";
                if (core && !External && !pending) rows.AddRange(Outputs(current,"now"));
                if (rows.Count==0) rows.Add(Item("text","","Nothing to choose now"));
                return rows;
            }
            if (id=="displays.restore") {
                title="Previous layout";
                rows.Add(Live ? Item("button","restore","Restore it") : Item("text","","Not possible now"));
                return rows;
            }
            if (id.StartsWith(ScreenPage)) {
                var screen=Rows(display,"monitors").FirstOrDefault(m=>TextOf(m,"id")==id.Substring(ScreenPage.Length));
                title=screen==null ? "Monitor" : TextOf(screen,"name");
                if (screen==null) { rows.Add(Item("text","","Not connected now")); return rows; }
                bool always=Flag(screen,"always");
                rows.Add(Item("headline","",MonitorLine(screen),null,title));
                rows.Add(Item("text","","On with every profile",always ? "Yes" : "No"));
                if (Live && always) rows.Add(Item("button","not_always","Leave it off in all profiles"));
                else if (Live && Flag(screen,"active")) rows.Add(Item("button","always","Turn it on with every profile"));
                return rows;
            }
            string prefix=new[] { ProfilePage, BindPage, DeletePage, ArrangePage }.FirstOrDefault(id.StartsWith) ?? throw new ArgumentException("Unknown page.");
            title=id.Substring(prefix.Length);
            var name=title;
            var profile=profiles.FirstOrDefault(p=>TextOf(p,"name")==name);
            if (profile==null) { rows.Add(Item("text","",display==null ? "Not known yet" : "This profile is not there")); return rows; }
            var audio=Child(profile,"audio");
            if (prefix==ArrangePage) {
                var screens=Screens(name,Rows(profile,"screens").ToArray());
                if (screens.Length==0) { rows.Add(Item("text","","Nothing to arrange")); return rows; }
                var canvas=Item("screens",Live ? "move" : "","Screens"); canvas["values"]=screens;
                rows.Add(canvas);
                if (Live && draft!="" && draftOf==name) {
                    rows.Add(Item("button","arrange","Save in "+name));
                    rows.Add(Item("button","forget","Put them back"));
                }
                return rows;
            }
            if (prefix==ProfilePage) {
                rows.Add(Item("text","","In use",name==TextOf(display,"active") ? "Yes" : "No"));
                if ((Known || External) && !pending) rows.Add(Item("button","apply","Use this profile"));
                if (TextOf(profile,"shortcut")!="") rows.Add(Item("text","","Shortcut",TextOf(profile,"shortcut")));
                if (Rows(profile,"screens").Count()>1) rows.Add(Item("page",ArrangePage+name,"Arrange the screens",null,"Drag them to where they stand"));
                if (Live && name!=TextOf(display,"active")) rows.Add(Item("button","update","Save how the screens are now in it"));
                rows.Add(Item("page",BindPage+name,"Its sound output",null,audio==null ? "Stays as it is" : TextOf(audio,"name")));
                if (Live) rows.Add(Item("page",DeletePage+name,"Delete this profile",null,"Asks once more"));
            }
            else if (!Live) rows.Add(Item("text","","Not possible now"));
            else if (prefix==DeletePage) rows.Add(Item("button","delete","Delete "+name));
            else {
                rows.AddRange(Outputs(TextOf(audio,"id"),"chosen"));
                if (audio!=null) rows.Add(Item("button","unbind","Leave the sound as it is"));
                if (rows.Count==0) rows.Add(Item("text","","No output found"));
            }
            return rows;
        }

        public void Dispose()
        {
            disposed=true;
            expiry.Dispose(); ClearKeys(); UnregisterHotKey(Handle,DarkKey); DestroyHandle();
        }
    }
}

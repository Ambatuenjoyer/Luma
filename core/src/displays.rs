//! Single owner for the embedded Monarch manager. All native calls run on
//! blocking workers. A profile request never becomes an observed display.
use super::*;
use crate::monarch_windows::{audio, session, WindowsDisplayBackend};
use monarch::identity::{resolve, Resolution as Found};
use monarch::{AppConfig, AudioDefaults, AudioSnapshot, ConfigStore, DisplayId, FileConfigStore,
    Layout, ManagerError, MonarchDisplayManager, OutputConfig, Position, Profile};
use std::path::PathBuf;
use std::time::Instant;
use windows::core::PCWSTR;
use windows::Win32::Foundation::{CloseHandle, GetLastError, ERROR_ALREADY_EXISTS, HANDLE};
use windows::Win32::System::Threading::CreateMutexW;

type Manager = MonarchDisplayManager<WindowsDisplayBackend, LocalStore>;

pub fn directory() -> PathBuf {
    PathBuf::from(std::env::var_os("LOCALAPPDATA").expect("checked by Core at launch"))
        .join("Luma/core/displays")
}

// Never call FileConfigStore::load on the original. It can reset an
// incompatible store. Recovery data belongs only to its creating controller.
struct LocalStore(PathBuf);

fn read_config(path: &std::path::Path) -> Result<AppConfig, ManagerError> {
    if path.metadata()?.len() > 4_194_304 {
        return Err(ManagerError::Validation("Monarch settings too large".into()));
    }
    let data: AppConfig = serde_json::from_slice(&std::fs::read(path)?)?;
    if !data.is_supported() {
        return Err(ManagerError::Validation("Unsupported Monarch settings".into()));
    }
    Ok(data)
}

fn import(path: &std::path::Path) -> Result<AppConfig, ManagerError> {
    if !path.try_exists()? { return Ok(AppConfig::default()); }
    let original = read_config(path)?;
    Ok(AppConfig {
        profiles: original.profiles,
        settings: original.settings,
        display_fingerprints: original.display_fingerprints,
        ..AppConfig::default()
    })
}

/// Profiles from a copy of the setup. As with Monarch's own, recovery data stays behind.
pub fn replace(core: &Core, data: &[u8]) -> Result<()> {
    let path = directory().join("profiles.copy");
    std::fs::create_dir_all(directory())?;
    std::fs::write(&path, data)?;
    let config = import(&path);
    let _ = std::fs::remove_file(&path);
    let config = config.map_err(|e| anyhow::anyhow!("display profiles: {e}"))?;
    let mut engine = core.outputs.lock().unwrap();
    engine.release();
    engine.manager = None; // It reads the file again when it is needed.
    LocalStore(directory().join("profiles.json")).save(&config).map_err(|e| anyhow::anyhow!("display profiles: {e}"))
}

impl ConfigStore for LocalStore {
    fn load(&self) -> Result<AppConfig, ManagerError> {
        if self.0.try_exists()? { return read_config(&self.0); }
        let config = import(&FileConfigStore::default_config_path())?;
        self.save(&config)?;
        Ok(config)
    }

    fn save(&self, config: &AppConfig) -> Result<(), ManagerError> {
        FileConfigStore::new(&self.0).save(config)
    }
}

// Use the fork's exact per-SID/session single-instance guard while writing.
// Do not alter Monarch startup tasks or terminate another controller.
struct Lease(HANDLE);
impl Drop for Lease {
    fn drop(&mut self) { unsafe { let _ = CloseHandle(self.0); } }
}
fn lease() -> Result<Option<Lease>> {
    let (sid,session) = session::user_session().map_err(anyhow::Error::msg)?;
    let name: Vec<u16> = format!("Local\\Monarch-{sid}-{session}\0").encode_utf16().collect();
    unsafe {
        let handle = Lease(CreateMutexW(None, false, PCWSTR(name.as_ptr()))?);
        Ok((GetLastError() != ERROR_ALREADY_EXISTS).then_some(handle))
    }
}

// Forward only a named profile already owned by the active controller.
// Once submitted, a missing acknowledgement is never a reason to run it twice.
async fn forward(name: String) -> Result<Value> {
    use crate::monarch_windows::ipc_protocol::{
        await_response, write_frame, IpcRequest, COMPLETION_TIMEOUT, IO_TIMEOUT,
    };
    let (sid, session) = session::user_session().map_err(anyhow::Error::msg)?;
    let address = format!(r"\\.\pipe\Monarch-{sid}-{session}");
    let mut pipe = ClientOptions::new().open(&address)?;
    check_peer(&pipe)?;
    write_frame(&mut pipe, &IpcRequest::ApplyProfile { name })
        .await.map_err(anyhow::Error::msg)?;
    await_response(&mut tokio::io::BufReader::new(pipe), IO_TIMEOUT, COMPLETION_TIMEOUT)
        .await.map_err(anyhow::Error::msg)?;
    Ok(json!({"controller":"standalone","completed":true}))
}

/// Monarch ends with an error, and why decides what helps: after a switch that it
/// could neither finish nor undo it refuses every other one until it is closed.
fn refused(reason: &str) -> Value {
    let stuck=reason.contains("pending confirmation") || reason.contains("Recovery is pending");
    json!({"error":if stuck {"monarch_stuck"} else {"monarch_failed"},"detail":if stuck {
        format!("Monarch is stuck after a switch that failed. Close Monarch and try again, then Luma switches by itself. ({reason})")
    } else {format!("Monarch is running and could not switch: {reason}")}})
}

// ---- Screens that are on with every profile while they are connected

fn marks_path() -> PathBuf { directory().join("always.json") }

fn marks() -> Vec<OutputConfig> {
    std::fs::read(marks_path()).ok().and_then(|d|serde_json::from_slice(&d).ok()).unwrap_or_default()
}

fn screen_key(id: &DisplayId) -> String { format!("{}-{}",id.adapter_luid,id.target_id) }

fn same_screen(a: &DisplayId, b: &DisplayId) -> bool {
    let only=|id:&DisplayId|Layout {outputs:vec![OutputConfig {
        display_id:id.clone(),enabled:true,position:Position{x:0,y:0},
        resolution:monarch::Resolution{width:0,height:0},refresh_rate_mhz:0,primary:false,
        rotation:None,hdr_enabled:None,scale_percent:None,clone_group:None}]};
    matches!(resolve(a,&only(b)),Found::Resolved(_))
}

/// The place closest to the wanted one where the screen touches another and covers
/// none. Sideways counts less: what stood on the left should stay on the left.
fn place(layout: &Layout, screen: &mut OutputConfig) {
    type Rect=(i64,i64,i64,i64);
    let rect=|o:&OutputConfig|->Rect {(o.position.x.into(),o.position.y.into(),o.resolution.width.into(),o.resolution.height.into())};
    let others:Vec<Rect>=layout.outputs.iter().filter(|o|o.enabled && o.resolution.width>0).map(rect).collect();
    let (x,y,w,h)=rect(screen);
    if others.is_empty() || w==0 {return;}
    let beside=|a:i64,l:i64,b:i64,m:i64|a<b+m && b<a+l;
    let fits=|x:i64,y:i64|{
        !others.iter().any(|o|beside(x,w,o.0,o.2) && beside(y,h,o.1,o.3))
            && others.iter().any(|o|(x+w==o.0 || o.0+o.2==x) && beside(y,h,o.1,o.3)
                || (y+h==o.1 || o.1+o.3==y) && beside(x,w,o.0,o.2))
    };
    let spots=others.iter().flat_map(|o|{
        let (ax,ay)=(x.clamp(o.0-w+1,o.0+o.2-1),y.clamp(o.1-h+1,o.1+o.3-1));
        [(o.0-w,ay),(o.0+o.2,ay),(o.0-w,o.1),(o.0+o.2,o.1),(ax,o.1-h),(ax,o.1+o.3),(o.0,o.1-h),(o.0,o.1+o.3)]
    });
    if let Some((x,y))=std::iter::once((x,y)).chain(spots).filter(|(a,b)|fits(*a,*b))
        .min_by_key(|(a,b)|(a-x).pow(2)+(4*(b-y)).pow(2)) {
        screen.position=Position{x:x as i32,y:y as i32};
    }
}

/// Leaves an arrangement that Windows accepts as it is: all screens touch and none
/// covers another. Otherwise the ones that don't fit move to the nearest place that does.
fn settle(layout: &mut Layout) {
    let (mut rest,off):(Vec<_>,Vec<_>)=layout.outputs.drain(..).partition(|o|o.enabled);
    let main=rest.iter().position(|o|o.primary).unwrap_or(0);
    let mut done=Layout {outputs:vec![rest.remove(main)]};
    while !rest.is_empty() {
        let fits=|o:&OutputConfig|{let mut moved=o.clone(); place(&done,&mut moved); moved.position==o.position && touches(&done,o)};
        let next=rest.iter().position(fits).unwrap_or(0);
        let mut screen=rest.remove(next);
        place(&done,&mut screen);
        done.outputs.push(screen);
    }
    let (x,y)=(done.outputs[0].position.x,done.outputs[0].position.y);
    for o in &mut done.outputs {o.position.x-=x; o.position.y-=y;}
    done.outputs.extend(off);
    *layout=done;
}

fn touches(layout: &Layout, a: &OutputConfig) -> bool {
    let (w,h)=(|o:&OutputConfig|o.resolution.width as i32,|o:&OutputConfig|o.resolution.height as i32);
    layout.outputs.iter().any(|b|{
        let level=a.position.y<b.position.y+h(b) && b.position.y<a.position.y+h(a);
        let above=a.position.x<b.position.x+w(b) && b.position.x<a.position.x+w(a);
        level && (a.position.x+w(a)==b.position.x || b.position.x+w(b)==a.position.x)
            || above && (a.position.y+h(a)==b.position.y || b.position.y+h(b)==a.position.y)
    })
}

fn movable(layout: &Layout) -> bool {
    layout.outputs.iter().filter(|o|o.enabled).all(|o|o.resolution.width>0 && o.clone_group.is_none())
}

/// Puts the screens of a layout where somebody dragged them. `now` is what Windows has: a screen that is missing
/// there need not be named, and goes beside the others where the new places leave room.
fn arrange(layout: &mut Layout, places: &[commands::Spot], now: &Layout) -> Result<(),ManagerError> {
    if !movable(layout) {
        return Err(ManagerError::Validation("Screens that show the same picture cannot be moved here.".into()));
    }
    let mut moved=Vec::new();
    for (i,o) in layout.outputs.iter_mut().enumerate().filter(|(_,o)|o.enabled) {
        let named=|p:&&commands::Spot|p.id==screen_key(&o.display_id)
            || now.outputs.iter().any(|n|screen_key(&n.display_id)==p.id && same_screen(&n.display_id,&o.display_id));
        if let Some(p)=places.iter().find(named) {o.position=Position{x:p.x,y:p.y}; moved.push(i);}
        else if resolve(&o.display_id,now)!=Found::Missing {moved.clear(); break;}
    }
    if moved.is_empty() || places.len()!=moved.len() {
        return Err(ManagerError::Validation("The screens have changed meanwhile. Arrange them again.".into()));
    }
    let (mut first,rest):(Vec<_>,Vec<_>)=layout.outputs.drain(..).enumerate().partition(|(i,_)|moved.contains(i));
    first.extend(rest);
    layout.outputs=first.into_iter().map(|(_,o)|o).collect();
    settle(layout);
    Ok(())
}

/// Names the screens a profile needs when none of them is there. The manager only says that nothing was changed.
fn absent(profile: &Profile, config: &AppConfig, current: &Layout) -> Option<String> {
    let wanted:Vec<_>=profile.layout.outputs.iter().filter(|o|o.enabled).collect();
    if wanted.is_empty() || wanted.iter().any(|o|resolve(&o.display_id,current)!=Found::Missing) {return None;}
    let names:Vec<_>=wanted.iter().map(|o|config.display_fingerprints.iter()
        .find(|f|same_screen(&o.display_id,&f.display_id)).map_or("its screen",|f|f.friendly_name.as_str())).collect();
    Some(format!("{} needs {}, which the PC does not see. Is it switched on and plugged in?",profile.name,names.join(" or ")))
}

/// What is plugged in and switched on, whether it shows something or not.
fn connected(layout: &Layout) -> std::collections::BTreeSet<String> {
    layout.outputs.iter().map(|o|screen_key(&o.display_id)).collect()
}

/// Puts a screen into a profile. The profile then also works while a screen is missing.
fn include(profile: &mut Profile, screen: &OutputConfig) {
    profile.display_options.ignore_missing_displays=true;
    let outputs=&mut profile.layout.outputs;
    if outputs.iter().any(|o|o.enabled && same_screen(&screen.display_id,&o.display_id)) {return;}
    outputs.retain(|o|!same_screen(&screen.display_id,&o.display_id));
    let mut screen=OutputConfig {enabled:true,primary:false,clone_group:None,..screen.clone()};
    place(&profile.layout,&mut screen);
    profile.layout.outputs.push(screen);
}

fn exclude(profile: &mut Profile, id: &DisplayId) -> Result<(),ManagerError> {
    let main=profile.layout.outputs.iter().any(|o|o.enabled && o.primary && same_screen(id,&o.display_id));
    if main {return Err(ManagerError::Validation(format!("This is the main screen of {}.",profile.name)));}
    for o in &mut profile.layout.outputs {
        if same_screen(id,&o.display_id) {o.enabled=false; o.clone_group=None;}
    }
    Ok(())
}

/// Something that no profile of this name knows was connected and is on. Applying
/// the profile again by itself would turn it off while somebody sets it up.
fn has_stranger(profile: &Profile, current: &Layout) -> bool {
    current.outputs.iter().any(|o|o.enabled
        && !profile.layout.outputs.iter().any(|p|same_screen(&p.display_id,&o.display_id)))
}

fn arranged(profile: &Profile, current: &Layout) -> bool {
    let mut wanted=profile.layout.clone();
    if profile.display_options.ignore_missing_displays {
        wanted.outputs.retain(|o|!o.enabled || resolve(&o.display_id,current)!=Found::Missing);
        if wanted.enabled_output_count()==0 {return false;}
    }
    monarch::identity::resolve_layout(&wanted, current)
        .is_ok_and(|layout|monarch::verification::verify_applied_layout(&layout, current).is_ok())
}

fn matches(profile: &Profile, current: &Layout, sound: &AudioSnapshot) -> bool {
    arranged(profile, current)
        && profile.audio_output.as_ref().is_none_or(|a| {
            sound.unavailable_reason.is_none() && AudioDefaults::playback(&a.id).matches(&sound.defaults)
        })
}

fn bindings(cfg: &AppConfig) -> Vec<Value> {
    let mut names:Vec<_> = cfg.profiles.iter().map(|p| &p.name).collect();
    names.sort();
    names.into_iter().enumerate().map(|(i,name)| {
        let shortcut = if !cfg.settings.global_shortcuts_enabled { None }
        else if let Some(base) = cfg.settings.profile_shortcut_base.as_ref().filter(|x|!x.trim().is_empty()) {
            (i < 10).then(||format!("{}+{}",base.trim(),(i+1)%10))
        } else {cfg.settings.profile_shortcuts.get(name).cloned()};
        let p=cfg.profiles.iter().find(|p|&p.name==name).unwrap();
        let screens:Vec<_>=p.layout.outputs.iter().filter(|o|o.enabled && movable(&p.layout)).map(|o|{
            let called=cfg.display_fingerprints.iter().find(|f|same_screen(&o.display_id,&f.display_id)).map(|f|&f.friendly_name);
            json!({"id":screen_key(&o.display_id),"name":called,"x":o.position.x,"y":o.position.y,
                "width":o.resolution.width,"height":o.resolution.height,"main":o.primary})
        }).collect();
        json!({"screens":screens,"name":name,"shortcut":shortcut,"audio":p.audio_output,
               "ignore_missing":p.display_options.ignore_missing_displays})
    }).collect()
}

#[derive(Default)]
pub struct Engine {
    manager: Option<Manager>,
    desired: Option<String>,
    baseline: Option<Layout>,
    attempt: Option<Instant>,
    failure: Option<String>,
    waiting_audio: Option<String>,
}

fn perform(manager: &mut Manager, name: &str) -> Result<(),ManagerError> {
    if manager.get_layout()?.enabled_output_count()==0 {
        crate::monarch_windows::wake_any()?;
        manager.invalidate_backend_cache()?;
    }
    // The manager also compares monitors that are off, and then sends Windows
    // the layout that is already there, which it may refuse.
    if let Some(p)=manager.config().profiles.iter().find(|p|p.name==name) {
        if !manager.has_pending_confirmation() && arranged(p,&manager.get_layout()?) {
            let Some(output)=&p.audio_output else {return Ok(());};
            let sound=audio::snapshot()?;
            if AudioDefaults::playback(&output.id).matches(&sound.defaults) {return Ok(());}
            return switch_audio(&output.id);
        }
    }
    manager.apply_profile(name)?;
    // The fork automatically confirms a verified saved profile when
    // invoked from IPC or a hotkey. Pending recovery survives a crash.
    if manager.has_pending_confirmation() {manager.confirm_current_layout()?;}
    Ok(())
}

fn switch_audio(id: &str) -> Result<(),ManagerError> {
    let before=audio::snapshot()?;
    if !before.devices.iter().any(|d| d.available && d.output.id == id) {
        return Err(ManagerError::NotFound("Active audio endpoint".into()));
    }
    if let Err(e)=audio::set_defaults(&AudioDefaults::playback(id)) {
        let mut old=before.defaults;
        old.communications=None;
        if audio::set_defaults(&old).is_err() {
            return Err(ManagerError::RecoveryRequired(e.to_string()));
        }
        return Err(e);
    }
    Ok(())
}

fn endpoint_ready(sound:&AudioSnapshot,id:&str)->bool {
    sound.unavailable_reason.is_none() && sound.devices.iter().any(|d|d.available && d.output.id==id)
}

/// When the screens last went dark or came back. A monitor that sleeps can look like one that was unplugged,
/// and bringing its profile back would only wake it.
struct Rest { dark:bool, since:Option<Instant> }
static REST:std::sync::Mutex<Rest>=std::sync::Mutex::new(Rest {dark:false,since:None});

impl Rest {
    fn hear(&mut self,state:u32) {
        let dark=state==0; // 0 off, 1 on, 2 dimmed
        if self.dark!=dark {*self=Self {dark,since:Some(Instant::now())};}
    }
    /// Also for a while after waking, because monitors come back one by one.
    fn resting(&self)->bool {
        self.dark || self.since.is_some_and(|t|t.elapsed()<Duration::from_secs(20))
    }
}

fn listen_for_rest() {
    use windows_sys::{core::GUID,Win32::{System::Power::{PowerSettingRegisterNotification,DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS,POWERBROADCAST_SETTING},UI::WindowsAndMessaging::DEVICE_NOTIFY_CALLBACK}};
    const CONSOLE_DISPLAY_STATE:GUID=GUID::from_u128(0x6fe69556_704a_47a0_8f24_c28d936fda47);
    unsafe extern "system" fn heard(_:*const core::ffi::c_void,_:u32,setting:*const core::ffi::c_void)->u32 {
        // Windows calls this once at once with the state now, and then at each change.
        if let Some(s)=unsafe {(setting as *const POWERBROADCAST_SETTING).as_ref()} {
            if s.DataLength>=4 {
                let state=unsafe {std::ptr::addr_of!((*(setting as *const POWERBROADCAST_SETTING)).Data).cast::<u32>().read_unaligned()};
                REST.lock().unwrap_or_else(|e|e.into_inner()).hear(state);
            }
        }
        0
    }
    // Both live as long as the program.
    let how=Box::leak(Box::new(DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS {Callback:Some(heard),Context:std::ptr::null_mut()}));
    let mut handle=std::ptr::null_mut();
    let code=unsafe {PowerSettingRegisterNotification(&CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_CALLBACK,how as *mut _ as _,&mut handle)};
    if code!=0 {tracing::warn!(code,"no word from Windows when the screens go dark");}
}

impl Engine {
    fn retry_due(&self,layout:&Layout,sound:&AudioSnapshot)->bool {
        // Only when something was plugged in, switched on or off. What somebody changes in
        // Windows' own settings stays that way until a profile is picked.
        let changed=self.baseline.as_ref().map(connected)!=Some(connected(layout))
            || self.waiting_audio.as_ref().is_some_and(|id|endpoint_ready(sound,id));
        self.desired.is_some() && changed && self.attempt.is_some_and(|t|t.elapsed()>=Duration::from_secs(5))
    }

    fn connect(&mut self) -> Result<()> {
        if self.manager.is_none() {
            let backend = WindowsDisplayBackend::new()?;
            self.manager = Some(Manager::new(backend,LocalStore(directory().join("profiles.json")))?);
        }
        Ok(())
    }

    fn release(&mut self) {
        self.desired=None;
        self.baseline=None;
        self.failure=None;
        self.waiting_audio=None;
        self.attempt=None;
    }

    fn apply(&mut self, name:&str) -> Result<(),ManagerError> {
        let manager=self.manager.as_mut().unwrap();
        if !manager.config().profiles.iter().any(|p|p.name==name) {
            return Err(ManagerError::NotFound("Unknown display profile".into()));
        }
        self.desired=Some(name.to_owned());
        self.attempt=Some(Instant::now());
        let result=perform(manager,name);
        self.failure=result.as_ref().err().map(ToString::to_string);
        self.baseline=manager.get_layout().ok();
        self.waiting_audio=None;
        if result.is_err() {
            if let Some(output)=manager.config().profiles.iter().find(|p|p.name==name)
                .and_then(|p|p.audio_output.as_ref()) {
                if !audio::snapshot().is_ok_and(|s|endpoint_ready(&s,&output.id)) {
                    self.waiting_audio=Some(output.id.clone());
                }
            }
        }
        result
    }

    fn command(&mut self, cmd: &commands::Command) -> Result<Value> {
        use commands::Op::*;
        let id=cmd.id.as_deref().unwrap_or("");
        if cmd.op==Release { self.release(); return Ok(json!({"released":true})); }
        let Some(_guard)=lease()? else {
            self.release();
            if cmd.op==Display {
                let external=read_config(&FileConfigStore::default_config_path())?;
                ensure!(external.profiles.iter().any(|p|p.name==id), "Unknown standalone profile");
                // All engine commands run inside spawn_blocking.
                return Ok(tokio::runtime::Handle::current().block_on(forward(id.to_owned()))
                    .unwrap_or_else(|e|refused(&e.to_string())));
            }
            return Ok(json!({"error":"monarch_running","detail":"Exit standalone Monarch to edit Luma profiles or audio."}));
        };
        if cmd.op==Audio {
            switch_audio(id)?;
            return Ok(json!({"output":id}));
        }
        self.connect()?;
        let manager=self.manager.as_mut().unwrap();
        if manager.has_pending_confirmation() && cmd.op!=Restore {
            // Undoing the last switch is tried again and again by observe(). When somebody
            // picks a profile meanwhile, that is where to go, and not a dead end.
            if cmd.op!=Display || manager.confirm_current_layout().is_err() {
                return Ok(json!({"error":"recovery_pending","detail":"The last switch is still being undone."}));
            }
        }
        if cmd.op==Display {
            let config=manager.config();
            let gone=config.profiles.iter().find(|p|p.name==id).zip(manager.get_layout().ok()).and_then(|(p,now)|absent(p,config,&now));
            if let Some(detail)=gone {return Ok(json!({"error":"screen_missing","detail":detail}));}
        }
        match cmd.op {
            Display => self.apply(id)?,
            Save | Update => {
                // Saving over a profile keeps its shortcut and its sound output.
                let there=manager.config().profiles.iter().any(|p|p.name==id);
                if cmd.op==Update && !there {
                    return Err(ManagerError::NotFound("Unknown display profile".into()).into());
                }
                if cmd.op==Save && manager.config().profiles.iter().any(|p|p.name.eq_ignore_ascii_case(id)) {
                    return Ok(json!({"error":"profile_exists"}));
                }
                manager.save_profile(id)?;
                let marked=marks();
                if !marked.is_empty() {
                    self.edit(|config|{
                        if let Some(p)=config.profiles.iter_mut().find(|p|p.name==id) {
                            for screen in &marked {include(p,screen);}
                        }
                        Ok(())
                    })?;
                }
            }
            Arrange => self.rearrange(id,cmd.places.as_deref().unwrap_or_default())?,
            Move => self.shift(cmd.places.as_deref().unwrap_or_default())?,
            Always | Sometimes => self.mark(id,cmd.op==Always)?,
            Bind | Clear => manager.set_profile_audio(id,cmd.audio_id.as_deref())?,
            Delete => {
                manager.delete_profile(id)?;
                if self.desired.as_deref()==Some(id) { self.release(); }
            }
            Restore => {
                self.release();
                let m=self.manager.as_mut().unwrap();
                if m.has_pending_confirmation() { m.rollback_pending()?; }
                else { m.restore_last_layout()?; }
            }
            _=>anyhow::bail!("unsupported display action"),
        }
        Ok(json!({"verified":true}))
    }

    /// Changes what the manager has no call for. It reads the file again afterwards.
    fn edit(&mut self, change: impl FnOnce(&mut AppConfig)->Result<(),ManagerError>) -> Result<(),ManagerError> {
        let mut config=self.manager.as_ref().unwrap().config().clone();
        change(&mut config)?;
        for p in &config.profiles {p.layout.ensure_supported()?;}
        LocalStore(directory().join("profiles.json")).save(&config)?;
        self.manager=None;
        Ok(())
    }

    /// If the profile is in use, the screens move right away. When Windows refuses, the profile stays as it was.
    fn rearrange(&mut self, name:&str, places:&[commands::Spot]) -> Result<(),ManagerError> {
        let manager=self.manager.as_ref().unwrap();
        let before=manager.config().profiles.iter().find(|p|p.name==name).cloned()
            .ok_or_else(||ManagerError::NotFound("Unknown display profile".into()))?;
        let now=manager.get_layout()?;
        let in_use=arranged(&before,&now);
        let mut after=before.clone();
        arrange(&mut after.layout,places,&now)?;
        let put=|profile:Profile|move |config:&mut AppConfig|{
            if let Some(p)=config.profiles.iter_mut().find(|p|p.name==profile.name) {*p=profile;}
            Ok(())
        };
        self.edit(put(after))?;
        if !in_use {return Ok(());}
        self.connect().map_err(|e|ManagerError::Backend(e.to_string()))?;
        let result=self.apply(name);
        if result.is_err() && !self.manager.as_ref().unwrap().has_pending_confirmation() {self.edit(put(before))?;}
        result
    }

    /// Moves the screens that are on, without touching a profile.
    fn shift(&mut self, places:&[commands::Spot]) -> Result<(),ManagerError> {
        let manager=self.manager.as_mut().unwrap();
        let now=manager.get_layout()?;
        let mut after=now.clone();
        arrange(&mut after,places,&now)?;
        if now.outputs.iter().all(|o|after.outputs.contains(o)) {return Ok(());}
        manager.apply_layout(after)?;
        manager.confirm_current_layout()
    }

    fn mark(&mut self, key:&str, on:bool) -> Result<(),ManagerError> {
        let layout=self.manager.as_ref().unwrap().get_layout()?;
        let mut marked=marks();
        let screen=layout.outputs.iter().find(|o|screen_key(&o.display_id)==key)
            .ok_or_else(||ManagerError::NotFound("This screen is not connected now".into()))?.clone();
        if on && (!screen.enabled || screen.resolution.width==0) {
            return Err(ManagerError::Validation("Turn this screen on in Windows first, so that Luma knows its place.".into()));
        }
        marked.retain(|m|!same_screen(&m.display_id,&screen.display_id));
        if on {marked.push(OutputConfig {primary:false,clone_group:None,..screen.clone()});}
        self.edit(|config|config.profiles.iter_mut().try_for_each(|p|{
            if on {include(p,&screen); Ok(())} else {exclude(p,&screen.display_id)}
        }))?;
        monarch::store::atomic_write(&marks_path(),&serde_json::to_vec_pretty(&marked)?)?;
        Ok(())
    }

    fn observe(&mut self, retry:bool) -> Result<(Value,Value)> {
        let mut sound=audio::snapshot().unwrap_or_else(|e|AudioSnapshot::unavailable(e.to_string()));
        let snapshot=self.display_state(retry,&mut sound).unwrap_or_else(|e|
            json!({"quality":"unavailable","error":e.to_string(),"profiles":[],"monitors":[]}));
        Ok((snapshot,serde_json::to_value(sound)?))
    }

    fn display_state(&mut self,retry:bool,sound:&mut AudioSnapshot)->Result<Value> {
        let external=lease()?.is_none();
        let external_config=if external {
            self.release();
            Some(read_config(&FileConfigStore::default_config_path())?)
        } else {None};
        self.connect()?;
        let m=self.manager.as_mut().unwrap();
        if !external && m.has_pending_confirmation() {
            if let Some(_guard)=lease()? {
                m.rollback_if_confirmation_expired()?;
            }
        }
        let mut seen=m.snapshot()?;
        // Never re-run a failed request in a tight loop. A monitor returning
        // changes the observed layout, including its inactive targets.
        if retry && !m.has_pending_confirmation() && self.retry_due(&seen.layout,sound) {
            let strange=self.manager.as_ref().unwrap().config().profiles.iter().any(|p|self.desired.as_ref()==Some(&p.name) && has_stranger(p,&seen.layout));
            if let Some(name)=self.desired.clone().filter(|_|!strange) {
                if let Some(_guard)=lease()? {
                    if let Err(e)=self.apply(&name) {tracing::warn!(error=%e,"profile waiting");}
                    seen=self.manager.as_ref().unwrap().snapshot()?;
                    *sound=audio::snapshot().unwrap_or_else(|e|AudioSnapshot::unavailable(e.to_string()));
                }
            }
        }
        let m=self.manager.as_ref().unwrap();
        let config=external_config.as_ref().unwrap_or(m.config());
        let candidates: Vec<_>=config.profiles.iter().filter(|p|matches(p,&seen.layout,sound))
            .map(|p|&p.name).collect();
        let active=if candidates.len()==1 {Some(candidates[0])} else {None};
        let marked=marks();
        let monitors:Vec<_>=seen.displays.iter().map(|d|{
            let o=seen.layout.outputs.iter().find(|o|o.display_id==d.id);
            json!({"id":screen_key(&d.id),"always":marked.iter().any(|s|same_screen(&s.display_id,&d.id)),
                "name":d.friendly_name,"active":d.is_active,"primary":d.is_primary,
                "resolution":d.resolution,"refresh_mhz":d.refresh_rate_mhz,
                "rotation":o.and_then(|m|m.rotation),"hdr":o.and_then(|m|m.hdr_enabled),
                "scale_percent":o.and_then(|m|m.scale_percent),"position":o.map(|m|&m.position)})
        }).collect();
        Ok(json!({"quality":"confirmed","standalone":external,"profiles":bindings(config),
            "monitors":monitors,"active":active,"matches":candidates,"requested":self.desired,
            "last_error":self.failure,"recovery_pending":m.has_pending_confirmation()}))
    }
}

fn publish(core:&Core, display:Value, sound:Value) {
    let old=core.snapshot();
    let state=&old["state"];
    let display_change=state["display"]!=display;
    let audio_change=state["audio"]!=sound;
    let at=now();
    if !display_change && !audio_change && at-state["outputs_at"].as_i64().unwrap_or(0)<60000 {return;}
    core.change("outputs.observed",Value::Null,|s|{
        s["outputs_at"]=json!(at);
        s["modules"]["monarch"]=json!(if display["standalone"]==true {"standby"}
            else if display["quality"]=="confirmed" {"ready"} else {"unavailable"});
        s["modules"]["audio"]=json!(if sound["unavailable_reason"].is_null() {"ready"} else {"unavailable"});
        s["display"]=display.clone();
        s["audio"]=sound.clone();
    });
    if display_change {core.change("display.changed",display,|_|{});}
    if audio_change {core.change("audio.changed",sound,|_|{});}
}

fn cycle(core:&Core, cmd:Option<commands::Command>)->Result<Value> {
    let mut engine=match core.outputs.try_lock() {
        Ok(lock)=>lock,
        Err(std::sync::TryLockError::WouldBlock)=>return Ok(json!({"error":"outputs_busy"})),
        Err(std::sync::TryLockError::Poisoned(err))=>{
            let mut lock=err.into_inner();
            *lock=Engine::default();
            core.outputs.clear_poison();
            lock
        }
    };
    let retry=cmd.is_none() && !REST.lock().unwrap_or_else(|e|e.into_inner()).resting() && core.snapshot()["state"]["settings"]["keep_profile"]==true;
    let result=cmd.as_ref().map(|command|engine.command(command)).transpose();
    let (display,sound)=engine.observe(retry)?;
    publish(core,display,sound);
    match result {
        Ok(v)=>Ok(v.unwrap_or(Value::Null)),
        Err(e)=>{
            let undone=!matches!(e.downcast_ref(),Some(ManagerError::RecoveryRequired(_)));
            Ok(json!({"error":if undone {"output_command_failed"} else {"switch_unfinished"},"detail":e.to_string()}))
        }
    }
}

pub async fn execute(core:Core, cmd:commands::Command)->Result<Value> {
    tokio::task::spawn_blocking(move||cycle(&core,Some(cmd))).await?
}

pub async fn watch(core:Core)->Result<()> {
    static ONCE:std::sync::Once=std::sync::Once::new();
    ONCE.call_once(listen_for_rest);
    loop {
        let c=core.clone();
        let task=tokio::task::spawn_blocking(move||cycle(&c,None));
        if !matches!(tokio::time::timeout(Duration::from_secs(8),task).await,Ok(Ok(Ok(_)))) {
            core.change("outputs.stale",Value::Null,|s|{
                s["modules"]["monarch"]=json!("offline");
                s["modules"]["audio"]=json!("offline");
                s["display"]["quality"]=json!("stale");
            });
        }
        let frame=core.snapshot();
        let s=&frame["state"];
        // No endpoint secrets or access token cross this bridge.
        let _=tokio::time::timeout(Duration::from_secs(2),agent(json!({
            "op":"outputs.sync","display":s["display"],"audio":s["audio"],"settings":s["settings"]
        }))).await;
        let delay=core.snapshot()["state"]["settings"]["output_interval_secs"].as_u64().unwrap_or(15);
        tokio::select! {
            _=tokio::time::sleep(Duration::from_secs(delay))=>{},
            _=core.output_refresh.notified()=>{},
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use monarch::{DisplayId,MonitorIdentity,OutputConfig,Position,Resolution,Rotation};
    #[test]
    fn a_sleeping_screen_is_not_a_missing_one() {
        let mut rest=Rest {dark:false,since:None};
        rest.hear(1);
        assert!(!rest.resting()); // What Windows says at the start is no change.
        rest.hear(0);
        assert!(rest.resting());
        rest.hear(1);
        assert!(rest.resting()); // They come back one by one.
        rest.hear(2); // Dimming is not going dark.
        rest.since=Instant::now().checked_sub(Duration::from_secs(21));
        assert!(rest.since.is_none() || !rest.resting());
    }
    fn sample() -> Profile {
        Profile {
            name:"TV Gaming".into(),audio_output:None,display_options:Default::default(),
            layout: Layout {outputs:vec![OutputConfig {
                display_id:DisplayId{adapter_luid:1,target_id:2,edid_hash:Some(7),
                    identity:MonitorIdentity{device_path:Some("TV".into()),edid_serial:None}},
                enabled:true,position:Position{x:0,y:0},resolution:Resolution{width:3840,height:2160},
                refresh_rate_mhz:120000,primary:true,rotation:Some(Rotation::Landscape),
                hdr_enabled:Some(true),scale_percent:None,clone_group:None
            }]}
        }
    }

    #[test]
    fn selection_survives_absence_until_reconnect_or_release() {
        let mut engine=Engine::default();
        let mut sound=AudioSnapshot::default();
        let mut absent=sample().layout;
        absent.outputs.clear();
        engine.desired=Some("TV Gaming".into());
        engine.baseline=Some(absent.clone());
        engine.attempt=Some(Instant::now()-Duration::from_secs(6));
        assert!(!engine.retry_due(&absent,&sound));
        assert!(engine.retry_due(&sample().layout,&sound));
        engine.baseline=Some(sample().layout);
        engine.waiting_audio=Some("hdmi".into());
        assert!(!engine.retry_due(&sample().layout,&sound));
        sound.devices.push(monarch::AudioDevice{
            available:true,output:monarch::AudioOutput{id:"hdmi".into(),name:"TV".into()}
        });
        assert!(engine.retry_due(&sample().layout,&sound));
        engine.attempt=Some(Instant::now());
        assert!(!engine.retry_due(&sample().layout,&sound));
        engine.release();
        assert_eq!(engine.desired,None);
        assert!(!engine.retry_due(&sample().layout,&sound));
    }

    fn screen(target:u32,x:i32,y:i32,width:u32,height:u32)->OutputConfig {
        let mut o=sample().layout.outputs.remove(0);
        o.display_id=DisplayId {adapter_luid:1,target_id:target,edid_hash:Some(target.into()),
            identity:MonitorIdentity{device_path:Some(format!("screen {target}")),edid_serial:None}};
        o.position=Position{x,y};
        o.resolution=Resolution{width,height};
        o.primary=false;
        o
    }

    #[test]
    fn a_screen_can_be_on_with_every_profile_while_it_is_there() {
        // The desk has a portrait monitor on the left, and the tablet lies left of that.
        let mut desk=sample();
        desk.name="Desk".into();
        desk.layout.outputs=vec![screen(1,0,0,5120,1440),screen(2,-1440,0,1440,2560)];
        desk.layout.outputs[0].primary=true;
        let mut tv=sample();
        let tablet=screen(3,-3360,400,1920,1080);
        for p in [&mut desk,&mut tv] {
            include(p,&tablet);
            include(p,&tablet);
            p.layout.ensure_supported().unwrap();
            assert!(p.display_options.ignore_missing_displays);
        }
        assert_eq!(desk.layout.outputs[2].position,Position{x:-3360,y:400});
        assert_eq!(tv.layout.outputs[1].position,Position{x:-1920,y:400});
        // Marked while the TV was on: at the desk it goes further left, not on top.
        let mut again=desk.clone();
        again.layout.outputs.pop();
        include(&mut again,&tv.layout.outputs[1]);
        assert_eq!(again.layout.outputs[2].position,Position{x:-3360,y:400});

        // Both with and without the tablet the profile counts as the one in use.
        let mut seen=desk.layout.clone();
        assert!(arranged(&desk,&seen));
        seen.outputs.pop();
        assert!(arranged(&desk,&seen));
        seen.outputs[1].enabled=false;
        assert!(!arranged(&desk,&seen));
        // Connected but off is not the profile.
        let mut off=desk.layout.clone();
        off.outputs[2].enabled=false;
        assert!(!arranged(&desk,&off));

        assert!(!has_stranger(&desk,&desk.layout));
        desk.layout.outputs.pop();
        assert!(has_stranger(&desk,&tv.layout));

        assert!(exclude(&mut tv,&sample().layout.outputs[0].display_id).is_err());
        exclude(&mut tv,&tablet.display_id).unwrap();
        assert!(!tv.layout.outputs[1].enabled && tv.layout.outputs[0].enabled);
    }

    #[test]
    fn screens_are_moved_within_a_profile() {
        let mut desk=sample();
        desk.layout.outputs=vec![screen(1,0,0,5120,1440),screen(2,-1440,0,1440,2560),screen(3,0,0,0,0)];
        desk.layout.outputs[0].primary=true;
        desk.layout.outputs[2].enabled=false;
        let at=|id:u32,x,y|commands::Spot {id:format!("1-{id}"),x,y};
        let spot=|p:&Profile,id:u32|{let o=p.layout.outputs.iter().find(|o|o.display_id.target_id==id).unwrap(); (o.position.x,o.position.y)};

        // What fits stays exactly where it was put, seen from the main screen.
        let mut p=desk.clone();
        let now=desk.layout.clone();
        arrange(&mut p.layout,&[at(1,100,50),at(2,5220,-400)],&now).unwrap();
        assert_eq!((spot(&p,1),spot(&p,2)),((0,0),(5120,-450)));
        p.layout.ensure_supported().unwrap();
        assert_eq!(p.layout.outputs.len(),3);

        // A gap is closed, and nothing ends up on top of another screen.
        arrange(&mut p.layout,&[at(1,0,0),at(2,-3000,-200)],&now).unwrap();
        assert_eq!(spot(&p,2),(-1440,-200));
        arrange(&mut p.layout,&[at(1,0,0),at(2,-300,0)],&now).unwrap();
        assert_eq!(spot(&p,2),(-1440,0));

        for wrong in [vec![at(1,0,0)],vec![at(1,0,0),at(3,0,0)],vec![at(1,0,0),at(2,0,0),at(3,0,0)]] {
            assert!(arrange(&mut desk.layout.clone(),&wrong,&now).is_err());
        }
        // A screen that is missing now need not be named, and makes room for the others.
        let without=Layout {outputs:now.outputs.iter().filter(|o|o.display_id.target_id!=2).cloned().collect()};
        let mut p=desk.clone();
        arrange(&mut p.layout,&[at(1,0,0)],&without).unwrap();
        assert_eq!(p.layout.enabled_output_count(),2);
        let third=p.layout.outputs.iter_mut().find(|o|o.display_id.target_id==3).unwrap();
        (third.enabled,third.resolution)=(true,Resolution {width:1920,height:1080});
        arrange(&mut p.layout,&[at(1,0,0),at(3,-1920,0)],&without).unwrap();
        assert_eq!(spot(&p,3),(-1920,0));
        p.layout.ensure_supported().unwrap();
        desk.layout.outputs[1].clone_group=Some("a".into());
        assert!(arrange(&mut desk.layout,&[at(1,0,0),at(2,-1440,0)],&now).is_err());
    }

    #[test]
    fn names_the_screen_that_is_missing() {
        // Another screen on the TV's output is not the TV.
        let (tv,mut config)=(sample(),AppConfig::default());
        let mut other=screen(2,0,0,1920,1080);
        other.display_id.adapter_luid=1;
        let now=Layout {outputs:vec![screen(1,0,0,5120,1440),other]};
        assert!(absent(&tv,&config,&now).unwrap().contains("needs its screen"));
        config.display_fingerprints.push(monarch::DisplayFingerprint {display_id:tv.layout.outputs[0].display_id.clone(),friendly_name:"Beyond TV".into()});
        assert!(absent(&tv,&config,&now).unwrap().starts_with("TV Gaming needs Beyond TV,"));
        assert_eq!(absent(&tv,&config,&tv.layout),None);
        // One of two is enough.
        let mut both=tv.clone();
        both.layout.outputs.push(screen(1,3840,0,5120,1440));
        assert_eq!(absent(&both,&config,&now),None);
    }

    #[test]
    fn a_change_made_in_windows_is_kept() {
        let mut engine=Engine::default();
        let sound=AudioSnapshot::default();
        let mut now=Layout {outputs:vec![screen(1,0,0,5120,1440),screen(2,-1440,0,1440,2560)]};
        engine.desired=Some("Desk".into());
        engine.baseline=Some(now.clone());
        engine.attempt=Some(Instant::now()-Duration::from_secs(6));
        now.outputs[1].position.y=-300;
        now.outputs[0].hdr_enabled=Some(false);
        assert!(!engine.retry_due(&now,&sound));
        now.outputs.push(screen(3,5120,0,1920,1080));
        assert!(engine.retry_due(&now,&sound));
    }

    #[test]
    fn says_what_helps_when_monarch_refuses() {
        for stuck in ["a layout change is pending confirmation","SetDisplayConfig failed: 31. Recovery is pending."] {
            assert_eq!(refused(stuck)["error"],"monarch_stuck");
        }
        assert_eq!(refused("not found: profile 'TV'")["error"],"monarch_failed");
    }

    #[test]
    fn actual_layout_requires_hdr_mode_and_audio() {
        let mut profile=sample();
        let mut actual=profile.layout.clone();
        let mut sound=AudioSnapshot::default();
        assert!(matches(&profile,&actual,&sound));
        actual.outputs[0].hdr_enabled=Some(false);
        assert!(!matches(&profile,&actual,&sound));
        actual=profile.layout.clone();
        actual.outputs[0].refresh_rate_mhz=60000;
        assert!(!matches(&profile,&actual,&sound));
        profile.audio_output=Some(monarch::AudioOutput{id:"television".into(),name:"TV".into()});
        assert!(!matches(&profile,&profile.layout,&sound));
        sound.defaults=AudioDefaults::playback("television");
        assert!(matches(&profile,&profile.layout,&sound));
    }

    #[test]
    fn import_keeps_original_and_ignores_foreign_recovery() -> Result<()> {
        let path=std::env::temp_dir().join(format!("{}.json",db::secret()?));
        let mut cfg=AppConfig::default();
        cfg.profiles.push(sample());
        cfg.pending_recovery=Some(sample().layout);
        let source=serde_json::to_vec(&cfg)?;
        std::fs::write(&path,&source)?;
        let loaded=import(&path)?;
        assert_eq!(loaded.profiles,cfg.profiles);
        assert_eq!(loaded.pending_recovery,None);
        assert_eq!(std::fs::read(&path)?,source);
        std::fs::write(&path,b"invalid")?;
        assert!(import(&path).is_err());
        assert_eq!(std::fs::read(&path)?,b"invalid");
        std::fs::remove_file(path)?;
        Ok(())
    }
}

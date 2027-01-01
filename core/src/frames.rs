//! Frame rates of the game that runs. Intel's PresentMon reads them from the events Windows itself
//! writes for every picture shown. Nothing is put into the game and its memory is not read.
//! Windows lets administrators and members of "Performance Log Users" see those events, nobody else.
use super::*;
use rusqlite::params;
use std::process::Stdio;
use tokio::io::{AsyncBufReadExt, BufReader};
use tokio::process::{Child, Command};

const SESSION: &str = "LumaFrames";
const WINDOW: u64 = 5;
/// Ten minutes of play before a session is compared, and before it counts for later ones.
const ENOUGH: usize = 120;

// Frame times in steps of two percent, from half a millisecond up.
#[derive(Clone)]
struct Times {
    bins: Vec<u32>,
    count: u64,
    total: f64,
}

impl Times {
    fn new() -> Self {
        Self { bins: vec![0; 520], count: 0, total: 0.0 }
    }

    fn add(&mut self, ms: f64) {
        let bin = ((ms.max(0.5) / 0.5).ln() / 1.02f64.ln()) as usize;
        let last = self.bins.len() - 1;
        self.bins[bin.min(last)] += 1;
        self.count += 1;
        self.total += ms;
    }

    fn fps(&self) -> Option<f64> {
        (self.count > 1).then(|| 1000.0 * self.count as f64 / self.total)
    }

    /// The rate that 99 of 100 frames reach.
    fn low(&self) -> Option<f64> {
        let mut left = self.count.div_ceil(100);
        for (bin, n) in self.bins.iter().enumerate().rev() {
            if *n as u64 >= left && left > 0 {
                return Some(1000.0 / (0.5 * 1.02f64.powf(bin as f64 + 0.5)));
            }
            left -= *n as u64;
        }
        None
    }
}

// Where the two needed values stand in PresentMon's rows. A game can draw into several places at once.
struct Columns {
    time: usize,
    chain: usize,
}

impl Columns {
    fn find(header: &str) -> Option<Self> {
        let at = |name: &str| header.trim().split(',').position(|c| c.eq_ignore_ascii_case(name)); // Its two formats write them differently.
        Some(Self { time: at("MsBetweenPresents")?, chain: at("SwapChainAddress")? })
    }

    fn read<'a>(&self, row: &'a str) -> Option<(&'a str, f64)> {
        let mut time = None;
        let mut chain = None;
        for (i, value) in row.split(',').enumerate() {
            if i == self.time {
                time = value.trim().parse().ok();
            }
            if i == self.chain {
                chain = Some(value);
            }
        }
        time.filter(|ms| *ms > 0.0 && *ms < 10_000.0).map(|ms| (chain.unwrap_or(""), ms))
    }
}

fn program() -> Option<std::path::PathBuf> {
    let path = std::env::current_exe().ok()?.parent()?.join("PresentMon.exe");
    path.is_file().then_some(path)
}

// Whether this sign-in has the right. A membership given today only counts from the next sign-in on.
fn allowed() -> bool {
    use windows::Win32::Foundation::HANDLE;
    use windows::Win32::Security::*;
    [WinBuiltinPerfLoggingUsersSid, WinBuiltinAdministratorsSid].into_iter().any(|group| unsafe {
        let mut sid = [0u32; 17]; // Room for the longest one there is.
        let mut size = std::mem::size_of_val(&sid) as u32;
        let sid = PSID(sid.as_mut_ptr().cast());
        let mut member = Default::default();
        CreateWellKnownSid(group, None, Some(sid), &mut size).is_ok()
            && CheckTokenMembership(Some(HANDLE::default()), sid, &mut member).is_ok()
            && member.as_bool()
    })
}

fn command(path: &std::path::Path) -> Command {
    let mut command = Command::new(path);
    command.creation_flags(0x0800_0000).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).kill_on_drop(true);
    command
}

// The event session belongs to Windows and would outlive a PresentMon that was cut short.
async fn sweep(path: &std::path::Path) {
    if let Ok(mut child) = command(path).args(["--terminate_existing_session", "--session_name", SESSION]).spawn() {
        let _ = tokio::time::timeout(Duration::from_secs(5), child.wait()).await;
    }
}

// Ends PresentMon together with Core, however Core ends. Otherwise an update would find its file in use.
pub struct Leash(windows_sys::Win32::Foundation::HANDLE);
unsafe impl Send for Leash {}
unsafe impl Sync for Leash {}
impl Leash {
    pub fn new() -> Self {
        use windows_sys::Win32::System::JobObjects::*;
        unsafe {
            let job = CreateJobObjectW(std::ptr::null(), std::ptr::null());
            let mut limits: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, (&raw const limits).cast(), std::mem::size_of_val(&limits) as u32);
            Self(job)
        }
    }
    pub fn hold(&self, child: &Child) {
        if let Some(process) = child.raw_handle() {
            unsafe { windows_sys::Win32::System::JobObjects::AssignProcessToJobObject(self.0, process) };
        }
    }
}
impl Drop for Leash {
    fn drop(&mut self) {
        unsafe { windows_sys::Win32::Foundation::CloseHandle(self.0) };
    }
}

fn game(frame: &Value) -> Option<(String, u32)> {
    let state = &frame["state"];
    let pid = state["game_pid"].as_u64().filter(|p| *p > 0)? as u32;
    // While Agent is away the last word about the game stands.
    Some((state["game"].as_str()?.to_string(), pid))
}

fn status(core: &Core, status: &str) {
    if core.snapshot()["state"]["modules"]["frames"] != status {
        core.change("module.changed", json!("frames"), |s| s["modules"]["frames"] = json!(status));
    }
}

pub async fn watch(core: Core) -> Result<()> {
    let path = program();
    let resting = match &path {
        None => "missing",
        Some(_) if !allowed() => "denied",
        Some(path) => {
            sweep(path).await;
            "ready"
        }
    };
    status(&core, resting);
    let leash = Leash::new();
    let mut events = core.events.subscribe();
    let mut frame = core.snapshot();
    loop {
        if let Some((name, pid)) = game(&frame) {
            let path = path.as_deref().filter(|_| resting == "ready");
            play(&core, &name, pid, path, &leash).await?;
            frame = core.snapshot();
            events = core.events.subscribe();
            continue;
        }
        frame = match events.recv().await {
            Ok(event) => event,
            Err(broadcast::error::RecvError::Lagged(_)) => core.snapshot(),
            Err(e) => return Err(e.into()),
        };
    }
}

#[derive(Default)]
struct Mean(f64, f64);
impl Mean {
    fn add(&mut self, value: Option<f64>) {
        if let Some(v) = value {
            self.0 += v;
            self.1 += 1.0;
        }
    }
    fn get(&self) -> Option<f64> {
        (self.1 > 0.0).then(|| self.0 / self.1)
    }
}

type Rows = tokio::io::Lines<BufReader<tokio::process::ChildStdout>>;

fn reader(core: &Core, path: &std::path::Path, pid: u32, leash: &Leash, display: bool) -> (Option<tokio::process::Child>, Option<Rows>) {
    let mut start = command(path);
    start.args(["--process_id", &pid.to_string(), "--output_stdout", "--v1_metrics", "--no_console_stats", "--no_track_input",
        "--no_track_gpu", "--terminate_on_proc_exit", "--stop_existing_session", "--session_name", SESSION]);
    if !display {
        start.arg("--no_track_display");
    }
    let mut child = match start.stdout(Stdio::piped()).stderr(Stdio::piped()).spawn() {
        Ok(child) => child,
        Err(e) => {
            tracing::warn!(error=%e,"PresentMon did not start");
            status(core, "failed");
            return (None, None);
        }
    };
    leash.hold(&child);
    if let Some(errors) = child.stderr.take() {
        let core = core.clone();
        tokio::spawn(async move {
            let mut lines = BufReader::new(errors).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                let small = line.to_lowercase();
                if small.contains("denied") {
                    status(&core, "denied");
                } else if small.contains("error") {
                    tracing::warn!(line, "PresentMon");
                    status(&core, "failed");
                }
            }
        });
    }
    let rows = child.stdout.take().map(|o| BufReader::new(o).lines());
    (Some(child), rows)
}

async fn play(core: &Core, name: &str, pid: u32, path: Option<&std::path::Path>, leash: &Leash) -> Result<()> {
    let app = activity::key(name);
    let start = now();
    let (key, begin) = (app.clone(), start);
    let id = core
        .store
        .run(move |db| {
            db.execute("INSERT INTO plays(app,start,end,windows) VALUES(?,?,?,0)", params![key, begin, begin])?;
            Ok(db.last_insert_rowid())
        })
        .await?;

    // Display tracking comes first: without it games on Vulkan and OpenGL are not seen.
    let (mut child, mut rows) = path.map(|p| reader(core, p, pid, leash, true)).unwrap_or_default();
    let mut display = true;
    let mut silent = 0; // Windows in front without a single row so far.

    let mut columns = None;
    let mut window = std::collections::HashMap::<String, Times>::new();
    let mut all = Times::new();
    let mut rates = vec![]; // Of every window, for the middle one.
    let mut recent = std::collections::VecDeque::<Value>::new();
    let mut unsaved = vec![];
    let (mut cpu, mut gpu, mut heat, mut memory, mut vram) = <(Mean, Mean, Mean, Mean, Mean)>::default();
    let mut tick = tokio::time::interval(Duration::from_secs(WINDOW));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    tick.tick().await;
    let mut ticks = 0u32;
    loop {
        let line = async {
            match rows.as_mut() {
                Some(rows) => rows.next_line().await,
                None => std::future::pending().await,
            }
        };
        tokio::select! {
            line = line => match line {
                Ok(Some(line)) => match &columns {
                    None => columns = Columns::find(&line),
                    Some(at) => if let Some((chain, ms)) = at.read(&line) {
                        match window.get_mut(chain) {
                            Some(times) => times.add(ms),
                            None => { let mut times = Times::new(); times.add(ms); window.insert(chain.into(), times); }
                        }
                    },
                },
                _ => rows = None,
            },
            _ = tick.tick() => {
                let frame = core.snapshot();
                let running = game(&frame).is_some_and(|g| g.1 == pid);
                let state = &frame["state"];
                // In the background many games slow down on purpose.
                let front = state["foreground_pid"].as_u64() == Some(pid as u64) || state["foreground"].as_str() == Some(name);
                // On some virtual screens no picture is ever confirmed as shown, and then none is reported either.
                // So both ways take turns until one delivers.
                silent += u32::from(running && front && child.is_some() && columns.is_none());
                if let Some(path) = path.filter(|_| silent == 3) {
                    silent = 0;
                    display = !display;
                    if let Some(mut old) = child.take() { let _ = old.kill().await; }
                    (child, rows) = reader(core, path, pid, leash, display);
                }
                let busiest = std::mem::take(&mut window).into_values().max_by_key(|t| t.count);
                let mut rate = None;
                if let Some(times) = busiest.filter(|t| running && front && t.count > 5) {
                    for (sum, n) in all.bins.iter_mut().zip(&times.bins) { *sum += n; }
                    all.count += times.count;
                    all.total += times.total;
                    if let (Some(fps), Some(low)) = (times.fps(), times.low()) {
                        rates.push(fps);
                        unsaved.push((now(), fps, low));
                        rate = Some((fps, low));
                    }
                }
                if running && front {
                    let load = core.activity.load(&app).unwrap_or_default();
                    cpu.add(load.cpu);
                    gpu.add(load.gpu);
                    memory.add(Some(load.memory as f64).filter(|m| *m > 0.0));
                    vram.add(load.vram.map(|v| v as f64));
                    heat.add(state["hardware"]["gpu"]["temperature"].as_f64());
                }
                let round = |v: f64| (v * 10.0).round() / 10.0;
                if recent.len() == 120 { recent.pop_front(); }
                if running {
                    recent.push_back(json!({"at":now(),"fps":rate.map(|r| round(r.0)),"low":rate.map(|r| round(r.1))}));
                }
                let typical = activity::middle(&mut rates.clone());
                ticks += 1;
                if !running || ticks % 12 == 0 {
                    let row = Row { id, app: app.clone(), windows: rates.len(), average: all.fps(), typical, low: all.low(),
                        cpu: cpu.get(), gpu: gpu.get(), heat: heat.get(), memory: memory.get(), vram: vram.get() };
                    let batch = std::mem::take(&mut unsaved);
                    match core.store.run(move |db| row.save(db, batch, now())).await {
                        Ok(new) => if let Err(e) = activity::announce(core, new).await { tracing::warn!(error=%e,"activity storage unavailable"); },
                        Err(e) => tracing::warn!(error=%e,"activity storage unavailable"),
                    }
                }
                if !running { break; }
                let live = json!({"id":id,"app":app,"name":name,"since":start,"fps":rate.map(|r| round(r.0)),"average":all.fps().map(round),
                    "low":all.low().map(round),"recent":recent});
                core.change("play.changed", Value::Null, |s| s["play"] = live);
            }
        }
    }
    core.change("play.changed", Value::Null, |s| s["play"] = Value::Null);
    if let Some(mut child) = child {
        // It leaves with the game. If only the detection changed its mind, it is told to.
        if tokio::time::timeout(Duration::from_secs(4), child.wait()).await.is_err() {
            let _ = child.kill().await;
            sweep(path.unwrap()).await;
        }
    }
    Ok(())
}

struct Row {
    id: i64,
    app: String,
    windows: usize,
    average: Option<f64>,
    typical: Option<f64>,
    low: Option<f64>,
    cpu: Option<f64>,
    gpu: Option<f64>,
    heat: Option<f64>,
    memory: Option<f64>,
    vram: Option<f64>,
}

impl Row {
    fn save(self, db: &mut rusqlite::Connection, frames: Vec<(i64, f64, f64)>, at: i64) -> Result<Vec<i64>> {
        let tx = db.transaction()?;
        for (at, fps, low) in frames {
            tx.execute("INSERT INTO frames VALUES(?,?,?,?)", params![self.id, at, fps, low])?;
        }
        tx.execute(
            "UPDATE plays SET end=?,windows=?,average=?,typical=?,low=?,cpu=?,gpu=?,temperature=?,memory=?,vram=? WHERE id=?",
            params![at, self.windows as i64, self.average, self.typical, self.low, self.cpu, self.gpu, self.heat,
                self.memory.map(|m| m as i64), self.vram.map(|v| v as i64), self.id],
        )?;
        let new = self.judge(&tx, at)?;
        tx.commit()?;
        Ok(new)
    }

    // Against the last sessions of the same game, once there are three of them.
    fn judge(&self, db: &rusqlite::Connection, at: i64) -> Result<Vec<i64>> {
        let mut new = vec![];
        let (Some(typical), Some(low)) = (self.typical, self.low) else { return Ok(new) };
        if self.windows < ENOUGH {
            return Ok(new);
        }
        let before = db
            .prepare("SELECT typical,low,temperature FROM plays WHERE app=? AND id<? AND windows>=? AND typical IS NOT NULL ORDER BY id DESC LIMIT 8")?
            .query_map(params![self.app, self.id, ENOUGH as i64], |r| Ok((r.get::<_, f64>(0)?, r.get::<_, f64>(1)?, r.get::<_, Option<f64>>(2)?)))?
            .collect::<rusqlite::Result<Vec<_>>>()?;
        if before.len() < 3 {
            return Ok(new);
        }
        let usual = activity::middle(&mut before.iter().map(|r| r.0).collect::<Vec<_>>()).unwrap();
        let usual_low = activity::middle(&mut before.iter().map(|r| r.1).collect::<Vec<_>>()).unwrap();
        if typical < usual * 0.8 {
            new.extend(activity::raise(db, &self.app, "fps", typical, usual, at)?);
        } else if low < usual_low * 0.65 {
            new.extend(activity::raise(db, &self.app, "stutter", low, usual_low, at)?);
        }
        let mut heats: Vec<f64> = before.iter().filter_map(|r| r.2).collect();
        if let (Some(heat), Some(usual), true) = (self.heat, activity::middle(&mut heats), heats.len() >= 3) {
            if heat >= 75.0 && heat > usual + 8.0 {
                new.extend(activity::raise(db, &self.app, "heat", heat, usual, at)?);
            }
        }
        Ok(new)
    }
}

#[test]
fn rates_from_frame_times() {
    let mut times = Times::new();
    for i in 0..1000 {
        times.add(if i % 50 == 0 { 40.0 } else { 10.0 });
    }
    assert!((times.fps().unwrap() - 94.3).abs() < 0.1);
    assert!((times.low().unwrap() - 25.0).abs() < 0.5, "{:?}", times.low());
    assert_eq!(Times::new().low(), None);
    assert!((1000.0 / { let mut t = Times::new(); t.add(8.33); t.add(8.33); t.low().unwrap() } - 8.33).abs() < 0.1);
}

#[test]
fn finds_columns_by_name() {
    let at = Columns::find("Application,ProcessID,SwapChainAddress,Runtime,SyncInterval,PresentFlags,Dropped,TimeInSeconds,msInPresentAPI,msBetweenPresents,AllowsTearing,PresentMode\r").unwrap();
    assert_eq!(at.read("game.exe,12,0x1A,DXGI,0,0,0,1.5,0.1,6.94,1,Composed: Flip"), Some(("0x1A", 6.94)));
    assert_eq!(at.read("game.exe,12,0x1A,DXGI,0,0,0,1.5,0.1,0.0,1,Composed: Flip"), None);
    assert!(Columns::find("warning: something").is_none());
}

#[test]
fn slower_than_the_last_sessions() {
    let mut db = rusqlite::Connection::open_in_memory().unwrap();
    db.execute_batch(activity::TABLES).unwrap();
    let mut session = |id: i64, typical: f64, low: f64, heat: f64, windows: usize| {
        db.execute("INSERT INTO plays(id,app,start,end,windows) VALUES(?,'game',0,0,0)", [id]).unwrap();
        let row = Row { id, app: "game".into(), windows, average: Some(typical), typical: Some(typical), low: Some(low),
            cpu: None, gpu: None, heat: Some(heat), memory: None, vram: None };
        let new = row.save(&mut db, vec![], id * 24 * 3_600_000).unwrap().len();
        let kinds: Vec<String> = db.prepare("SELECT kind FROM alerts ORDER BY id DESC LIMIT ?").unwrap()
            .query_map([new as i64], |r| r.get(0)).unwrap().map(|k| k.unwrap()).collect();
        kinds.join(",")
    };
    for id in 1..=3 {
        assert_eq!(session(id, 120.0, 80.0, 65.0, 200), "");
    }
    assert_eq!(session(4, 40.0, 20.0, 90.0, 50), "", "too short to say");
    assert_eq!(session(5, 118.0, 78.0, 66.0, 200), "");
    assert_eq!(session(6, 80.0, 50.0, 66.0, 200), "fps");
    assert_eq!(session(7, 119.0, 40.0, 66.0, 200), "stutter");
    assert_eq!(session(8, 121.0, 79.0, 78.0, 200), "heat");
}

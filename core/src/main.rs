#![windows_subsystem = "windows"]
#![recursion_limit = "256"] // For the large json! of the first state.
use anyhow::{ensure, Result};
use serde_json::{json, Value};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::windows::named_pipe::ClientOptions;
use windows_sys::Win32::System::RemoteDesktop::ProcessIdToSessionId;

fn pipe_name() -> Result<String> {
    let mut session = 0;
    // Windows writes one DWORD to a live local variable.
    ensure!(
        unsafe { ProcessIdToSessionId(std::process::id(), &mut session) } != 0,
        "session lookup failed"
    );
    Ok(format!(r"\\.\pipe\Luma.Agent.v1.{session}"))
}

// The same account can have multiple interactive sessions. Never hand a
// request to a server outside the desktop session that owns this Core.
fn check_peer(pipe: &tokio::net::windows::named_pipe::NamedPipeClient) -> Result<()> {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::System::Pipes::GetNamedPipeServerSessionId;
    let (mut peer, mut current) = (0, 0);
    // The client owns the pipe throughout both Windows calls.
    unsafe {
        ensure!(GetNamedPipeServerSessionId(pipe.as_raw_handle(), &mut peer) != 0,
            "server session lookup failed");
        ensure!(ProcessIdToSessionId(std::process::id(), &mut current) != 0 && current == peer,
            "wrong server session");
    }
    Ok(())
}

async fn agent(request: Value) -> Result<Value> {
    let name = pipe_name()?;
    // Allow a just-finished server instance to accept the next request.
    // Once bytes are written, never retry (a command could run twice).
    let mut attempts = 0;
    let mut pipe = loop {
        match ClientOptions::new().open(&name) {
            Ok(p) => break p,
            Err(e) if e.raw_os_error() == Some(231) && attempts < 5 => {
                tokio::time::sleep(Duration::from_millis(40)).await;
                attempts += 1;
            }
            Err(e) => return Err(e.into()),
        }
    };
    check_peer(&pipe)?;
    let limit = if request["op"] == "outputs.sync" || request["op"] == "lamps.take" { 256 * 1024 } else { 16384 };
    let data = serde_json::to_vec(&request)?;
    ensure!(data.len() <= limit, "oversize request");
    ensure!(pipe.write(&data).await? == data.len(), "short message");
    let mut buf = Vec::new();
    pipe.take(512 * 1024).read_to_end(&mut buf).await?;
    ensure!(buf.len() < 512 * 1024, "oversize reply");
    Ok(serde_json::from_slice(&buf)?)
}

mod activity;
mod api;
mod assistant;
mod automation;
mod commands;
mod db;
mod desktop;
mod frames;
mod games;
mod hardware;
mod journal;
mod lamps;
mod modules;
mod playback;
mod remote;
mod displays;
mod scripts;
mod server;
mod settings;
mod setup;
mod monarch_windows;

mod diagnostics {
    pub fn log(message: impl AsRef<str>) {
        let message=message.as_ref();
        // How a switch of displays went belongs in the log; the many readings do not.
        if message.starts_with("display_config:") {tracing::info!(target:"monarch", "{message}");}
        else {tracing::debug!(target:"monarch", "{message}");}
    }
}

use std::sync::{atomic::{AtomicU64, Ordering}, Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tokio::sync::{broadcast, Notify, Semaphore};

fn now() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64
}

#[derive(Clone)]
struct Core {
    store: db::Store,
    owner: Arc<Vec<u8>>,
    state: Arc<Mutex<Value>>,
    events: broadcast::Sender<Value>,
    lanes: Arc<[Semaphore; 3]>,
    executions: Arc<AtomicU64>,
    root: std::path::PathBuf,
    runtime: tokio::runtime::Handle,
    // For hardware and playback, when there is a reason to look now.
    wake: Arc<(Notify, Notify)>,
    refresh: Arc<Notify>,
    jobs: automation::Jobs,
    outputs: Arc<Mutex<displays::Engine>>,
    output_refresh: Arc<Notify>,
    settings_write: Arc<Mutex<()>>,
    remote: Arc<remote::Remote>,
    activity: Arc<activity::Activity>,
    server: Arc<server::Server>,
    lamps: Arc<lamps::Lamps>,
    assistant: Arc<assistant::Assistant>,
}

impl Core {
    fn snapshot(&self) -> Value {
        self.state.lock().unwrap().clone()
    }

    fn change(&self, event: &str, data: Value, apply: impl FnOnce(&mut Value)) {
        let mut frame = self.state.lock().unwrap();
        apply(&mut frame["state"]);
        let next = frame["revision"].as_u64().unwrap() + 1;
        frame["revision"] = json!(next);
        let _ = self
            .events
            .send(json!({"event":event,"revision":next,"data":data,"state":frame["state"]}));
    }

    fn unavailable(&self) {
        let snapshot = self.snapshot();
        if snapshot["state"]["modules"]["agent"] == "offline" {
            return;
        }
        self.change("agent.disconnected", Value::Null, |s| {
            for key in ["agent", "activity", "lighting", "media", "apps"] {
                s["modules"][key] = json!("offline");
            }
            s["quality"] = json!(if s["observed_at"].is_null() {
                "unavailable"
            } else {
                "stale"
            });
        });
    }

    fn update(&self, reply: Value, observed: i64) {
        let snapshot = self.snapshot();
        let old = &snapshot["state"];
        let activity = &reply["activity"];
        let fresh = old["modules"]["agent"] != "ready";
        let foreground = activity["foreground"].clone();
        let game = activity["game"].clone();
        let mut changes = vec![];
        if fresh || old["display_generation"]!=reply["display_generation"] {
            self.output_refresh.notify_one();
        }
        if fresh {
            changes.push(("agent.connected", Value::Null));
        }
        if old["lighting"] != reply["lighting"] {
            changes.push(("lighting.changed", reply["lighting"].clone()));
        }
        if old["apps"] != reply["apps"] {
            for (event, from, to) in [
                ("app.started", &reply["apps"], &old["apps"]),
                ("app.stopped", &old["apps"], &reply["apps"]),
            ] {
                for app in from.as_array().into_iter().flatten() {
                    if !to.as_array().is_some_and(|apps| apps.contains(app)) && !fresh {
                        changes.push((event, app.clone()));
                    }
                }
            }
        }
        for r in activity["records"].as_array().into_iter().flatten() {
            match r["kind"].as_str() {
                Some("resume") => changes.push(("system.resume", r.clone())),
                Some("sleep") => changes.push(("system.sleep", r.clone())),
                _ => {}
            }
        }
        if old["game"] != game || old["game_pid"] != activity["game_pid"] {
            if old["game"].is_string() {
                changes.push(("game.ended", old["game"].clone()));
            }
            if game.is_string() && !fresh {
                changes.push(("game.started", game.clone()));
            }
        }
        if !fresh
            && old["display_generation"]==reply["display_generation"]
            && old["foreground"] == foreground
            && old["allowed"] == reply["allowed"]
            && old["hotkeys"] == reply["hotkeys"]
            && old["wallpaper"] == reply["wallpaper"]
            && changes.is_empty()
            && observed - old["observed_at"].as_i64().unwrap_or(0) < 15000
        {
            return;
        }
        // Read only when it changed: this looks into files of the program.
        let named = |known: &Value, name: &Value, key: &str, find: fn(&Core, &Value, &Value) -> Value| {
            let pid = format!("{key}_pid");
            let same = old[key] == *name && old[&pid] == activity[&pid] && known.is_null() == name.is_null();
            if same { known.clone() } else { find(self, name, &activity[&pid]) }
        };
        let playing = named(&old["playing"], &game, "game", activity::playing);
        let front = named(&old["front"], &foreground, "foreground", activity::front);
        self.change("state.updated", Value::Null, |s| {
            for key in ["agent", "activity", "lighting", "media", "apps"] {
                s["modules"][key] = json!("ready");
            }
            s["quality"] = json!("confirmed");
            s["observed_at"] = json!(observed);
            for key in ["apps", "uptime", "allowed", "hotkeys", "wallpaper", "lighting"] {
                s[key] = reply[key].clone();
            }
            s["display_generation"]=reply["display_generation"].clone();
            s["foreground"] = foreground;
            s["foreground_pid"] = activity["foreground_pid"].clone();
            s["game"] = game;
            s["playing"] = playing;
            s["front"] = front;
            s["game_pid"] = activity["game_pid"].clone();
        });
        for (event, payload) in changes {
            self.change(event, payload, |_| {});
        }
    }

    async fn observe(&self) -> Result<()> {
        let mut cursor: Value = self
            .store
            .run(|db| {
                use rusqlite::OptionalExtension;
                let raw: Option<String> = db
                    .query_row("SELECT value FROM settings WHERE key='cursor'", [], |r| {
                        r.get(0)
                    })
                    .optional()?;
                Ok(serde_json::from_str(&raw.unwrap_or_else(|| "{}".into()))?)
            })
            .await?;
        let mut last_write = 0;
        let mut hands: Option<Value> = None;
        let mut views = activity::Views::default();
        let mut delay = 2u64;
        loop {
            let request = json!({"op":"snapshot","epoch":cursor["epoch"].as_str().unwrap_or_default(),
                "after":cursor["sequence"].as_i64().unwrap_or(0)});
            match tokio::time::timeout(Duration::from_secs(3), agent(request)).await {
                Ok(Ok(reply)) if reply["activity"]["epoch"].is_string() => {
                    let at = now();
                    let a = &reply["activity"];
                    if cursor["epoch"] != a["epoch"]
                        || cursor["sequence"] != a["sequence"]
                        || at - last_write >= 30000
                    {
                        let batch = a.clone();
                        let previous = cursor.clone();
                        match self
                            .store
                            .run(move |db| db::record(db, batch, previous, at))
                            .await
                        {
                            Ok(saved) => {
                                cursor = saved;
                                last_write = at;
                            }
                            Err(e) => tracing::warn!(error=%e,"activity storage unavailable"),
                        }
                    }
                    let names = activity::visible(a);
                    if views.due(&names, at) {
                        let open = std::mem::take(&mut views);
                        match self.store.run(move |db| open.save(db, names, at)).await {
                            Ok(saved) => views = saved,
                            Err(e) => tracing::warn!(error=%e,"activity storage unavailable"),
                        }
                    }
                    self.lamps.see(&reply["lamps"]);
                    let set = server::newer(hands.as_ref(), &reply["hands"]);
                    hands = Some(reply["hands"].clone());
                    if !set.is_empty() {
                        tokio::spawn(server::hands(self.clone(), set));
                    }
                    self.update(reply, at);
                    delay = 3;
                }
                _ => {
                    self.lamps.see(&Value::Null);
                    self.unavailable();
                    delay = (delay * 2).min(30);
                }
            }
            tokio::select! {
                _=tokio::time::sleep(Duration::from_secs(delay))=>{},
                _=self.refresh.notified()=>{},
            }
        }
    }
}

#[tokio::main(worker_threads = 2)]
async fn main() -> Result<()> {
    use std::{fs, os::windows::fs::OpenOptionsExt};
    let root = std::path::PathBuf::from(
        std::env::var_os("LOCALAPPDATA").ok_or_else(|| anyhow::anyhow!("no user profile"))?,
    )
    .join("Luma/core");
    fs::create_dir_all(&root)?;
    let _instance = fs::OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(false)
        .share_mode(0)
        .open(root.join("instance.lock"))?;
    let path = root.join("core.log");
    if path.metadata().is_ok_and(|m| m.len() > 2_000_000) {
        fs::rename(&path, root.join("previous.log"))?;
    }
    let log = fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open(path)?;
    tracing_subscriber::fmt()
        .json()
        .with_writer(Mutex::new(log))
        .init();
    let result = run(root).await;
    if let Err(e) = &result {
        tracing::error!(error=%e,"service stopped");
    }
    result
}

async fn run(root: std::path::PathBuf) -> Result<()> {
    let store = db::Store(root.join("core.sqlite"));
    store.init()?;
    let owner = Arc::new(db::owner(root.join("owner.dpapi"))?);
    let remote = Arc::new(remote::Remote::load(root.join("network.dpapi"))?);
    let listener = tokio::net::TcpListener::bind(("127.0.0.1", 17643)).await?;
    let settings = settings::load(&store).await?;
    let core = Core {
        outputs: Default::default(),
        output_refresh: Arc::new(Notify::new()),
        settings_write: Default::default(),
        remote,
        activity: Default::default(),
        server: Arc::new(server::Server::load(root.join("server.dpapi"))),
        lamps: Default::default(),
        assistant: Arc::new(assistant::Assistant::new(&root)),
        owner,
        store,
        events: broadcast::channel(128).0,
        lanes: Arc::new([Semaphore::new(1), Semaphore::new(1), Semaphore::new(1)]),
        executions: Default::default(),
        root,
        runtime: tokio::runtime::Handle::current(),
        wake: Arc::new((Notify::new(), Notify::new())),
        refresh: Arc::new(Notify::new()),
        jobs: Default::default(),
        state: Arc::new(Mutex::new(json!({"event":"snapshot","revision":0,"state":{
            "settings":settings,"display":{"quality":"unavailable"},"audio":null,
            "host":{"name":std::env::var("COMPUTERNAME").ok(),"api":1,"core":env!("CARGO_PKG_VERSION"),"wake":null},
            "available":true,"core_start":now(),"quality":"unavailable","clients":[],
            "hardware":null,"volume":null,"media":null,"play":null,"activity":{"unusual":[]},
            "requested":null,"server":null,"observed_at":null,"apps":[],"game":null,"playing":null,"front":null,"lighting":null,
            "modules":{"core":"ready","automation":"ready","agent":"starting","activity":"starting",
                "lighting":"starting","apps":"starting","media":"starting","monarch":"unavailable",
                "audio":"unavailable","remote":"disabled","hardware":"starting","playback":"starting","frames":"starting","server":"disabled","journal":"starting","assistant":"ready","unraid":"unavailable"}
        }}))),
    };
    activity::restore(&core).await?;
    let _providers = modules::Providers::start(&core);
    core.change("core.started", json!({"version":env!("CARGO_PKG_VERSION")}), |_| {});
    if let Err(e) = desktop::connect(core.clone()) {
        tracing::warn!(error=%e, "Desktop shortcut unavailable");
    }
    tracing::info!("listening on loopback");
    axum::serve(listener, api::router(core)).await?;
    Ok(())
}

#[test]
fn session_local_pipe() {
    assert!(pipe_name().unwrap().starts_with(r"\\.\pipe\Luma.Agent.v1."));
}

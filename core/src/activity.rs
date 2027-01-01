//! What every program uses, kept per minute, and what stands out against its own past.
//! Windows hands out the list of processes as a whole: no program is opened for its load,
//! which matters for games with an anti-cheat.
use super::*;
use rusqlite::{params, Connection, OptionalExtension};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::time::Instant;

pub const TABLES: &str = "
    CREATE TABLE IF NOT EXISTS usage(at INTEGER, app TEXT, front INTEGER, cpu REAL, gpu REAL, memory INTEGER, vram INTEGER);
    CREATE INDEX IF NOT EXISTS usage_by_app ON usage(app,at);
    CREATE INDEX IF NOT EXISTS usage_by_time ON usage(at);
    CREATE TABLE IF NOT EXISTS load(at INTEGER PRIMARY KEY, cpu REAL, gpu REAL, temperature REAL, memory REAL, vram REAL, game TEXT);
    CREATE TABLE IF NOT EXISTS titles(app TEXT PRIMARY KEY, title TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS plays(id INTEGER PRIMARY KEY, app TEXT, start INTEGER, end INTEGER, windows INTEGER,
        average REAL, typical REAL, low REAL, cpu REAL, gpu REAL, temperature REAL, memory INTEGER, vram INTEGER);
    CREATE INDEX IF NOT EXISTS plays_by_app ON plays(app,start);
    CREATE TABLE IF NOT EXISTS frames(play INTEGER, at INTEGER, fps REAL, low REAL);
    CREATE INDEX IF NOT EXISTS frames_by_play ON frames(play,at);
    CREATE TABLE IF NOT EXISTS alerts(id INTEGER PRIMARY KEY, at INTEGER, until INTEGER, app TEXT, kind TEXT, value REAL, usual REAL);
    CREATE TABLE IF NOT EXISTS views(app TEXT, start INTEGER, end INTEGER);
    CREATE INDEX IF NOT EXISTS views_by_end ON views(end);
    DROP TABLE IF EXISTS samples;
";
pub const MINUTE: i64 = 60_000;
pub const HOUR: i64 = 60 * MINUTE;
pub const DAY: i64 = 24 * HOUR;
const GIB: f64 = 1_073_741_824.0;

pub fn prune(db: &Connection, now: i64) -> rusqlite::Result<()> {
    for (table, column, days) in [("usage", "at", 30), ("load", "at", 90), ("frames", "at", 90), ("alerts", "until", 90), ("views", "end", 90), ("plays", "end", 730), ("events", "at", 730)] {
        db.execute(&format!("DELETE FROM {table} WHERE {column}<?"), [now - days * DAY])?;
    }
    Ok(())
}

pub fn key(name: &str) -> String {
    name.to_lowercase()
}

// ---- Measuring

struct Process {
    pid: u32,
    created: i64,
    name: String,
    cpu: u64,
    memory: u64,
}

// SYSTEM_PROCESS_INFORMATION as 64-bit Windows lays it out. The documented form hides the first times.
fn processes() -> Option<Vec<Process>> {
    use windows_sys::Wdk::System::SystemInformation::{NtQuerySystemInformation, SystemProcessInformation};
    let mut buffer = vec![0u64; 64 * 1024];
    let mut needed = 0u32;
    loop {
        let size = buffer.len() * 8;
        let status = unsafe {
            NtQuerySystemInformation(SystemProcessInformation, buffer.as_mut_ptr().cast(), size as u32, &mut needed)
        };
        match status as u32 {
            0 => break,
            0xC000_0004 if size < 64 << 20 => buffer.resize((needed as usize / 8 + 8192).max(buffer.len() * 2), 0),
            _ => return None,
        }
    }
    let bytes = unsafe { std::slice::from_raw_parts(buffer.as_ptr().cast::<u8>(), buffer.len() * 8) };
    let base = bytes.as_ptr() as usize;
    let long = |at: usize| Some(u64::from_le_bytes(bytes.get(at..at + 8)?.try_into().ok()?));
    let mut found = vec![];
    let mut at = 0usize;
    loop {
        let next = long(at)? as u32 as usize;
        let length = long(at + 56)? as u16 as usize;
        // The name lies in the same buffer, behind the threads. Anything else is not read.
        let name = (long(at + 64)? as usize)
            .checked_sub(base)
            .and_then(|start| bytes.get(start..start + length))
            .map(|raw| String::from_utf16_lossy(&raw.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>()))
            .unwrap_or_default();
        let pid = long(at + 80)? as u32;
        if pid != 0 && name != "Memory Compression" {
            let name = match name.len().checked_sub(4).filter(|n| name.is_char_boundary(*n)) {
                _ if name.is_empty() => "System".into(),
                Some(n) if name[n..].eq_ignore_ascii_case(".exe") => name[..n].to_string(),
                _ => name,
            };
            found.push(Process { pid, created: long(at + 32)? as i64, name,
                cpu: long(at + 40)? + long(at + 48)?,
                // Its own memory, as in Task Manager. Where that is not counted, with the shared part.
                memory: long(at + 8).filter(|m| *m > 0).or(long(at + 144))? });
        }
        if next == 0 {
            return Some(found);
        }
        at += next;
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Load {
    pub name: String,
    pub cpu: Option<f64>,
    pub gpu: Option<f64>,
    pub memory: u64,
    pub vram: Option<u64>,
    pub processes: u32,
    pub pid: u32,
}

/// Rows of a Windows graphics counter: `pid_12_luid_0x0_0xABCD_phys_0_eng_3_engtype_3D` and a value.
pub type Rows = Vec<(String, f64)>;

fn owner(row: &str) -> Option<u32> {
    row.strip_prefix("pid_")?.split('_').next()?.parse().ok()
}

pub struct Meter {
    before: HashMap<(u32, i64), u64>,
    at: Instant,
    cores: f64,
}

impl Meter {
    pub fn new() -> Self {
        let mut meter = Self {
            before: HashMap::new(),
            at: Instant::now(),
            cores: std::thread::available_parallelism().map_or(1, |n| n.get()) as f64,
        };
        meter.read(None);
        meter
    }

    /// One entry per program, with all its processes together. Values since the call before.
    pub fn read(&mut self, graphics: Option<(&str, &Rows, &Rows)>) -> HashMap<String, Load> {
        let Some(all) = processes() else {
            return HashMap::new();
        };
        let passed = self.at.elapsed().as_secs_f64();
        self.at = Instant::now();
        let mut times = HashMap::with_capacity(all.len());
        let mut names = HashMap::with_capacity(all.len());
        let mut out = HashMap::<String, Load>::new();
        for p in all {
            let id = key(&p.name);
            let load = out.entry(id.clone()).or_insert_with(|| Load { name: p.name.clone(), pid: p.pid, ..Default::default() });
            load.memory += p.memory;
            load.processes += 1;
            if let (Some(before), true) = (self.before.get(&(p.pid, p.created)), passed > 0.2) {
                let used = p.cpu.saturating_sub(*before) as f64 / 1e7;
                load.cpu = Some((load.cpu.unwrap_or(0.0) + 100.0 * used / passed / self.cores).min(100.0));
            }
            times.insert((p.pid, p.created), p.cpu);
            names.insert(p.pid, id);
        }
        self.before = times;
        if let Some((card, engines, memory)) = graphics {
            // As Task Manager does: a program's use of the graphics card is its busiest engine.
            let mut each = HashMap::<(&str, &str), f64>::new();
            for (row, value) in engines {
                let (Some(at), Some(app)) = (row.find(card), owner(row).and_then(|pid| names.get(&pid))) else { continue };
                *each.entry((app, &row[at..])).or_default() += value;
            }
            for ((app, _), value) in each {
                let load = out.get_mut(app).unwrap();
                load.gpu = Some(load.gpu.unwrap_or(0.0).max(value).min(100.0));
            }
            for (row, value) in memory.iter().filter(|(row, _)| row.contains(card)) {
                if let Some(load) = owner(row).and_then(|pid| names.get(&pid)).and_then(|app| out.get_mut(app)) {
                    load.vram = Some(load.vram.unwrap_or(0) + *value as u64);
                }
            }
        }
        out
    }
}

// ---- Keeping it by the minute

#[derive(Default)]
struct Sum {
    seconds: f64,
    front: f64,
    cpu: f64,
    gpu: f64,
    memory: f64,
    vram: f64,
    graphics: bool,
}

#[derive(Clone)]
struct Minute {
    app: String,
    front: bool,
    cpu: f64,
    gpu: Option<f64>,
    memory: f64,
    vram: Option<f64>,
}

#[derive(Default)]
pub struct Activity {
    now: Mutex<(i64, HashMap<String, Load>)>,
    titles: Mutex<HashMap<String, String>>,
    usual: Mutex<HashMap<(String, bool), (i64, Option<Usual>)>>,
}

impl Activity {
    pub fn load(&self, app: &str) -> Option<Load> {
        self.now.lock().unwrap().1.get(app).cloned()
    }
}

/// Lives on the hardware thread.
// The PC as a whole, as found in state.hardware.
const WHOLE: [&str; 5] = ["/cpu/percent", "/gpu/percent", "/gpu/temperature", "/memory/used", "/gpu/memory_used"];

pub struct Recorder {
    whole: [(f64, f64); 5], // sum, and the seconds it covers
    meter: Meter,
    sums: HashMap<String, Sum>,
    since: Instant,
    last: Instant,
    tried: HashSet<String>,
}

impl Recorder {
    pub fn new() -> Self {
        Self { whole: Default::default(), meter: Meter::new(), sums: HashMap::new(), since: Instant::now(), last: Instant::now(), tried: HashSet::new() }
    }

    pub fn sample(&mut self, core: &Core, hardware: &Value, graphics: Option<(&str, &Rows, &Rows)>) {
        let loads = self.meter.read(graphics);
        // After sleep, or a stall, the time that passed was nobody's.
        let passed = self.last.elapsed().as_secs_f64().min(45.0);
        self.last = Instant::now();
        let state = core.snapshot()["state"].clone();
        let fresh = state["quality"] == "confirmed";
        let front = state["foreground"].as_str().filter(|_| fresh).map(key);
        let windows = windows(&state);
        for (sum, path) in self.whole.iter_mut().zip(WHOLE) {
            if let Some(v) = hardware.pointer(path).and_then(Value::as_f64) {
                sum.0 += v * passed;
                sum.1 += passed;
            }
        }
        for (app, load) in &loads {
            let busy = load.cpu.unwrap_or(0.0) >= 1.0 || load.gpu.unwrap_or(0.0) >= 1.0 || load.memory as f64 >= GIB;
            if !busy && !windows.contains(app) && !self.sums.contains_key(app) {
                continue;
            }
            let Some(cpu) = load.cpu else { continue };
            let sum = self.sums.entry(app.clone()).or_default();
            sum.seconds += passed;
            if front.as_ref() == Some(app) {
                sum.front += passed;
            }
            sum.cpu += cpu * passed;
            sum.gpu += load.gpu.unwrap_or(0.0) * passed;
            sum.memory += load.memory as f64 * passed;
            sum.vram += load.vram.unwrap_or(0) as f64 * passed;
            sum.graphics |= graphics.is_some();
        }
        for app in &windows {
            if let Some(load) = loads.get(app).filter(|_| self.tried.insert(app.clone())) {
                learn_title(core, app, load.pid);
            }
        }
        *core.activity.now.lock().unwrap() = (now(), loads);
        if self.since.elapsed().as_secs() >= 60 {
            self.since = Instant::now();
            let minutes = std::mem::take(&mut self.sums)
                .into_iter()
                .filter(|(_, s)| s.seconds > 0.0)
                .map(|(app, s)| Minute {
                    front: s.front * 2.0 > s.seconds,
                    cpu: s.cpu / s.seconds,
                    gpu: s.graphics.then_some(s.gpu / s.seconds),
                    memory: s.memory / s.seconds,
                    vram: s.graphics.then_some(s.vram / s.seconds),
                    app,
                })
                .collect();
            let game = state["game"].as_str().map(key);
            let whole = std::mem::take(&mut self.whole).map(|(sum, time)| (time > 0.0).then(|| sum / time));
            if let Err(e) = core.runtime.clone().block_on(keep(core, whole, minutes, game)) {
                tracing::warn!(error=%e,"activity storage unavailable");
            }
        }
    }
}

fn windows(state: &Value) -> HashSet<String> {
    let apps = state["apps"].as_array().into_iter().flatten().filter_map(|a| a["name"].as_str());
    apps.chain(state["foreground"].as_str()).chain(state["game"].as_str()).map(key).collect()
}

async fn keep(core: &Core, whole: [Option<f64>; 5], minutes: Vec<Minute>, game: Option<String>) -> Result<()> {
    let at = now();
    let owned = core.clone();
    let drives: Vec<(String, f64, f64)> = core.snapshot()["state"]["hardware"]["drives"].as_array().into_iter().flatten()
        .filter_map(|d| Some((d["name"].as_str()?.to_owned(), d["free"].as_f64()?, d["total"].as_f64()?))).collect();
    let changed = core
        .store
        .run(move |db| {
            let tx = db.transaction()?;
            let [cpu, gpu, heat, memory, vram] = whole;
            tx.execute("INSERT OR REPLACE INTO load VALUES(?,?,?,?,?,?,?)", params![at, cpu, gpu, heat, memory, vram, game])?;
            for m in &minutes {
                tx.execute("INSERT INTO usage VALUES(?,?,?,?,?,?,?)",
                    params![at, m.app, m.front, m.cpu, m.gpu, m.memory as i64, m.vram.map(|v| v as i64)])?;
            }
            let mut usual = owned.activity.usual.lock().unwrap();
            let mut new = vec![];
            for m in &minutes {
                new.extend(judge(&tx, m, game.as_deref() == Some(&m.app), at, &mut usual)?);
            }
            drop(usual);
            new.extend(hot(&tx, at)?);
            for (name, free, total) in &drives {
                new.extend(full(&tx, name, *free, *total, at)?);
            }
            tx.commit()?;
            Ok(new)
        })
        .await?;
    announce(core, changed).await
}

/// Puts what is unusual right now into the state, and tells listeners about anything new.
pub async fn announce(core: &Core, new: Vec<i64>) -> Result<()> {
    let list = core.store.run(|db| Ok(alerts(db, now(), 20)?)).await?;
    let open: Vec<Value> = list.iter().filter(|a| a["open"] == true).cloned().collect();
    let state = json!({"unusual":open});
    if core.snapshot()["state"]["activity"] != state {
        core.change("activity.changed", Value::Null, |s| s["activity"] = state);
    }
    for alert in list {
        if new.contains(&alert["id"].as_i64().unwrap_or(0)) {
            core.change("activity.unusual", alert, |_| {});
        }
    }
    Ok(())
}

// ---- What stands out

#[derive(Clone, Copy, Debug, PartialEq)]
struct Spread {
    middle: f64,
    high: f64,
}

#[derive(Clone, Copy, Debug)]
struct Usual {
    cpu: Spread,
    gpu: Spread,
    memory: Spread,
}

pub fn middle(values: &mut [f64]) -> Option<f64> {
    at_share(values, 0.5)
}

fn at_share(values: &mut [f64], share: f64) -> Option<f64> {
    if values.is_empty() {
        return None;
    }
    let i = ((values.len() - 1) as f64 * share).round() as usize;
    Some(*values.select_nth_unstable_by(i, f64::total_cmp).1)
}

// Two weeks of the program's own past, in front and behind apart. The last hour does not count, or a
// problem would soon call itself normal. Three days and three hours of it are the least to go by.
fn usual(db: &Connection, app: &str, front: bool, at: i64) -> Result<Option<Usual>> {
    let mut query = db.prepare_cached("SELECT at,cpu,ifnull(gpu,0),memory FROM usage WHERE app=? AND front=? AND at BETWEEN ? AND ?")?;
    let rows = query
        .query_map(params![app, front, at - 14 * DAY, at - HOUR], |r| {
            Ok((r.get::<_, i64>(0)?, [r.get::<_, f64>(1)?, r.get(2)?, r.get(3)?]))
        })?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    let days: HashSet<i64> = rows.iter().map(|r| r.0 / DAY).collect();
    if rows.len() < 180 || days.len() < 3 {
        return Ok(None);
    }
    let spread = |i: usize| {
        let mut values: Vec<f64> = rows.iter().map(|r| r.1[i]).collect();
        Spread { middle: at_share(&mut values, 0.5).unwrap(), high: at_share(&mut values, 0.98).unwrap() }
    };
    Ok(Some(Usual { cpu: spread(0), gpu: spread(1), memory: spread(2) }))
}

const KINDS: [(&str, f64); 3] = [("cpu", 10.0), ("gpu", 15.0), ("memory", GIB)];

// Clearly above nearly everything seen before, and by an amount that a person would notice.
fn stands_out(value: f64, usual: Spread, step: f64) -> bool {
    value > usual.middle + step && value > usual.high * 1.25
}

fn judge(db: &Connection, m: &Minute, game: bool, at: i64, cache: &mut HashMap<(String, bool), (i64, Option<Usual>)>) -> Result<Vec<i64>> {
    let mut new = vec![];
    if m.cpu < KINDS[0].1 && m.gpu.unwrap_or(0.0) < KINDS[1].1 && m.memory < KINDS[2].1 {
        return Ok(new);
    }
    // Five minutes in a row, so that starting up or one heavy page is no reason.
    let mut query = db.prepare_cached("SELECT cpu,ifnull(gpu,0),memory FROM usage WHERE app=? AND front=? AND at>? ORDER BY at DESC LIMIT 5")?;
    let last = query
        .query_map(params![m.app, m.front, at - 8 * MINUTE], |r| Ok([r.get::<_, f64>(0)?, r.get(1)?, r.get(2)?]))?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    if last.len() < 5 {
        return Ok(new);
    }
    let slot = (m.app.clone(), m.front);
    let known = match cache.get(&slot) {
        Some((made, known)) if at - made < HOUR => *known,
        _ => {
            let known = usual(db, &m.app, m.front, at)?;
            cache.insert(slot, (at, known));
            known
        }
    };
    let Some(known) = known else { return Ok(new) };
    for (i, (kind, step)) in KINDS.into_iter().enumerate() {
        // How hard a game works depends on the scene. For games the frame rate is the measure.
        if game && kind != "memory" {
            continue;
        }
        let spread = [known.cpu, known.gpu, known.memory][i];
        if last.iter().all(|row| stands_out(row[i], spread, step)) {
            let value = last.iter().map(|row| row[i]).sum::<f64>() / 5.0;
            new.extend(raise(db, &m.app, kind, value, spread.middle, at)?);
        }
    }
    Ok(new)
}

const CARD: &str = "Graphics card";

/// Whether the graphics card is hotter than nearly always in the last two weeks, while it works as hard.
fn hot(db: &Connection, at: i64) -> Result<Option<i64>> {
    let last = db.prepare_cached("SELECT temperature FROM load WHERE at>? AND gpu>=80 AND temperature>0 ORDER BY at DESC LIMIT 5")?
        .query_map([at - 8 * MINUTE], |r| r.get::<_, f64>(0))?.collect::<rusqlite::Result<Vec<_>>>()?;
    if last.len() < 5 {
        return Ok(None);
    }
    let coolest = last.iter().copied().fold(f64::MAX, f64::min);
    let past = "FROM load WHERE at BETWEEN ?1 AND ?2 AND gpu>=80 AND temperature>0";
    let (count, days): (i64, i64) = db.prepare_cached(&format!("SELECT count(*),count(DISTINCT at/{DAY}) {past}"))?
        .query_row([at - 14 * DAY, at - HOUR], |r| Ok((r.get(0)?, r.get(1)?)))?;
    if count < 60 || days < 3 {
        return Ok(None);
    }
    let place = |share: f64| -> Result<f64> {
        Ok(db.prepare_cached(&format!("SELECT temperature {past} ORDER BY temperature LIMIT 1 OFFSET ?3"))?
            .query_row([at - 14 * DAY, at - HOUR, ((count - 1) as f64 * share) as i64], |r| r.get(0))?)
    };
    if coolest < place(0.98)? + 4.0 {
        return Ok(None);
    }
    raise(db, CARD, "heat", last.iter().sum::<f64>() / 5.0, place(0.5)?, at)
}

/// Said once, and again only when there was room in between for a week.
fn full(db: &Connection, drive: &str, free: f64, total: f64, at: i64) -> Result<Option<i64>> {
    // Recovery partitions and memory cards are not what somebody fills up without noticing.
    if total < 30.0 * GIB || free > total * 0.05 && free > 10.0 * GIB || free > 50.0 * GIB {
        return Ok(None);
    }
    raise_for(db, &format!("Drive {drive}"), "drive", free, total, at, 7 * DAY)
}

/// One entry per program and kind in twelve hours. Returns its number when it is new.
pub fn raise(db: &Connection, app: &str, kind: &str, value: f64, usual: f64, at: i64) -> Result<Option<i64>> {
    raise_for(db, app, kind, value, usual, at, 12 * HOUR)
}

fn raise_for(db: &Connection, app: &str, kind: &str, value: f64, usual: f64, at: i64, once_in: i64) -> Result<Option<i64>> {
    let old: Option<i64> = db
        .query_row("SELECT id FROM alerts WHERE app=? AND kind=? AND until>? ORDER BY id DESC LIMIT 1",
            params![app, kind, at - once_in], |r| r.get(0))
        .optional()?;
    if let Some(id) = old {
        db.execute("UPDATE alerts SET until=?,value=?,usual=? WHERE id=?", params![at, value, usual, id])?;
        return Ok(None);
    }
    db.execute("INSERT INTO alerts(at,until,app,kind,value,usual) VALUES(?,?,?,?,?,?)", params![at, at, app, kind, value, usual])?;
    Ok(Some(db.last_insert_rowid()))
}

pub fn wording(kind: &str, value: f64, usual: f64) -> String {
    let whole = |v: f64| format!("{:.0}", v);
    let size = |v: f64| if v >= GIB { format!("{:.1} GB", v / GIB) } else { format!("{:.0} MB", v / 1_048_576.0) };
    match kind {
        "cpu" => format!("Uses {}% of the processor, usually {}%", whole(value), whole(usual)),
        "gpu" => format!("Uses {}% of the graphics card, usually {}%", whole(value), whole(usual)),
        "memory" => format!("Uses {} of memory, usually {}", size(value), size(usual)),
        "fps" => format!("Runs at {} fps, usually {}", whole(value), whole(usual)),
        "stutter" => format!("Stutters: 1% low is {} fps, usually {}", whole(value), whole(usual)),
        "drive" => format!("Only {} of {} free", size(value), size(usual)),
        _ => format!("Graphics card at {}\u{b0}C, usually {}\u{b0}C", whole(value), whole(usual)),
    }
}

fn alerts(db: &Connection, at: i64, limit: i64) -> rusqlite::Result<Vec<Value>> {
    let mut query = db.prepare("SELECT id,at,until,a.app,kind,value,usual,ifnull(title,a.app) FROM alerts a LEFT JOIN titles t ON t.app=a.app ORDER BY until DESC, id DESC LIMIT ?")?;
    let rows = query.query_map([limit], |r| {
        let (until, kind, value, usual): (i64, String, f64, f64) = (r.get(2)?, r.get(4)?, r.get(5)?, r.get(6)?);
        Ok(json!({"id":r.get::<_,i64>(0)?,"at":r.get::<_,i64>(1)?,"until":until,"open":at-until<3*MINUTE,
            "app":r.get::<_,String>(3)?,"title":r.get::<_,String>(7)?,"text":wording(&kind,value,usual),
            "kind":kind,"value":value,"usual":usual}))
    })?;
    rows.collect()
}

// ---- Names people know

fn learn_title(core: &Core, app: &str, pid: u32) {
    if core.activity.titles.lock().unwrap().contains_key(app) {
        return;
    }
    let Some(path) = program(pid) else { return };
    if let Some(title) = games::find(&path).map(|g| g.0).or_else(|| described(&path)) {
        keep_title(core, app, title);
    }
}

fn keep_title(core: &Core, app: &str, title: String) {
    core.activity.titles.lock().unwrap().insert(app.into(), title.clone());
    let (app, store) = (app.to_string(), core.store.clone());
    core.runtime.spawn(async move {
        store.run(move |db| Ok(db.execute("INSERT OR REPLACE INTO titles VALUES(?,?)", [app, title])?)).await
    });
}

/// The program in front and the running game, by the names people know.
pub fn front(core: &Core, name: &Value, pid: &Value) -> Value {
    let Some(name) = name.as_str() else { return Value::Null };
    let app = key(name);
    learn_title(core, &app, pid.as_u64().unwrap_or(0) as u32);
    let title = core.activity.titles.lock().unwrap().get(&app).cloned();
    json!({"title":title.unwrap_or_else(|| name.into()),"app":app})
}

pub fn playing(core: &Core, name: &Value, pid: &Value) -> Value {
    let Some(name) = name.as_str() else { return Value::Null };
    // Read anew every time: many games share a program name such as "game" or "javaw".
    match program(pid.as_u64().unwrap_or(0) as u32).and_then(|path| games::find(&path)) {
        Some((title, id)) => {
            let app = key(name);
            if core.activity.titles.lock().unwrap().get(&app) != Some(&title) {
                keep_title(core, &app, title.clone());
            }
            json!({"title":title,"id":id})
        }
        None => json!({"title":front(core, &json!(name), pid)["title"],"id":null}),
    }
}

// Asks for the path and nothing else, as the game detection does. The path itself is not kept.
fn program(pid: u32) -> Option<String> {
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::System::Threading::*;
    let mut path = [0u16; 1024];
    let mut size = path.len() as u32;
    unsafe {
        let process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
        let done = QueryFullProcessImageNameW(process, PROCESS_NAME_FORMAT(0), windows::core::PWSTR(path.as_mut_ptr()), &mut size);
        let _ = CloseHandle(process);
        done.ok()?;
    }
    Some(String::from_utf16_lossy(&path[..size as usize]))
}

// What the maker wrote into the file, such as "Google Chrome" for chrome.exe.
fn described(path: &str) -> Option<String> {
    use windows::core::HSTRING;
    use windows::Win32::Storage::FileSystem::*;
    let file = HSTRING::from(path);
    unsafe {
        let size = GetFileVersionInfoSizeW(&file, None);
        if size == 0 || size > 1 << 20 {
            return None;
        }
        let mut data = vec![0u64; size as usize / 8 + 1];
        GetFileVersionInfoW(&file, None, size, data.as_mut_ptr().cast()).ok()?;
        let look = |entry: &str| {
            let (mut found, mut length) = (std::ptr::null_mut(), 0u32);
            (VerQueryValueW(data.as_ptr().cast(), &HSTRING::from(entry), &mut found, &mut length).as_bool() && length > 0)
                .then_some((found.cast::<u16>(), length as usize))
        };
        let (language, _) = look(r"\VarFileInfo\Translation")?;
        let (a, b) = (language.read_unaligned(), language.add(1).read_unaligned());
        let (text, length) = look(&format!(r"\StringFileInfo\{a:04x}{b:04x}\FileDescription"))?;
        let text = String::from_utf16_lossy(std::slice::from_raw_parts(text, length));
        let text = text.trim_matches(|c: char| c == '\0' || c.is_whitespace());
        (!text.is_empty() && text.chars().count() <= 60).then(|| text.to_string())
    }
}

// ---- Reading it back

fn round(value: Option<f64>) -> Option<f64> {
    value.map(|v| (v * 10.0).round() / 10.0)
}

fn local_days(db: &Connection, days: u32) -> rusqlite::Result<Vec<(String, i64)>> {
    // Midnights by the clock on the wall, also over a change to summer time.
    let mut query = db.prepare("SELECT date('now','localtime',?1), unixepoch('now','localtime','start of day',?1,'utc')*1000")?;
    (0..days as i64 + 1)
        .rev()
        .map(|i| query.query_row([format!("{} days", 1 - i)], |r| Ok((r.get(0)?, r.get(1)?))))
        .collect()
}

// The PC as a whole over the days asked for, in steps that leave a readable number of points.
// A step without a minute is left empty: the PC was off or asleep.
fn trend(db: &Connection, from: i64, to: i64) -> rusqlite::Result<Value> {
    let step = match (to - from + HOUR) / DAY { // The hour is for days on which the clocks change.
        ..=1 => 10 * MINUTE,
        ..=7 => HOUR,
        ..=31 => 6 * HOUR,
        _ => DAY,
    };
    const PARTS: [&str; 5] = ["cpu", "gpu", "temperature", "memory", "vram"];
    let means = PARTS.map(|p| format!("avg({p}),max({p})")).join(",");
    let mut points: Vec<Value> = (0..(to - from + step - 1) / step).map(|i| json!({"at":from + i * step})).collect();
    let row = |r: &rusqlite::Row, into: &mut Value| -> rusqlite::Result<()> {
        for (i, part) in PARTS.iter().enumerate() {
            into[*part] = json!(round(r.get(1 + i * 2)?));
            into[format!("{part}_high")] = json!(round(r.get(2 + i * 2)?));
        }
        Ok(())
    };
    let mut query = db.prepare(&format!("SELECT (at-?1)/?3,{means},avg(game IS NOT NULL) FROM load WHERE at>=?1 AND at<?2 GROUP BY 1"))?;
    let mut rows = query.query([from, to, step])?;
    while let Some(r) = rows.next()? {
        let Some(point) = points.get_mut(r.get::<_, i64>(0)? as usize) else { continue };
        row(r, point)?;
        point["games"] = json!(round(r.get(11)?));
    }
    let (mut gaming, mut other) = (Value::Null, Value::Null);
    let mut query = db.prepare(&format!("SELECT game IS NOT NULL,{means} FROM load WHERE at>=? AND at<? GROUP BY 1"))?;
    let mut rows = query.query([from, to])?;
    while let Some(r) = rows.next()? {
        let mut out = json!({});
        row(r, &mut out)?;
        *(if r.get(0)? { &mut gaming } else { &mut other }) = out;
    }
    Ok(json!({"step":step,"points":points,"gaming":gaming,"other":other}))
}

/// Programs that can be seen right now, and the row each of them fills.
#[derive(Default)]
pub struct Views {
    open: HashMap<String, i64>,
    last: i64,
    saved: i64,
}

impl Views {
    /// To be called every few seconds. True when there is something to write.
    pub fn due(&mut self, names: &HashSet<String>, at: i64) -> bool {
        if at - self.last > MINUTE || at < self.last {
            self.open.clear(); // Asleep, or Agent was away: nobody saw anything meanwhile.
        }
        self.last = at;
        names.len() != self.open.len() || names.iter().any(|n| !self.open.contains_key(n)) || at - self.saved >= 30_000
    }

    pub fn save(mut self, db: &mut Connection, names: HashSet<String>, at: i64) -> Result<Self> {
        let tx = db.transaction()?;
        for row in self.open.values() {
            tx.execute("UPDATE views SET end=max(start,?) WHERE rowid=?", (at, row))?;
        }
        self.open.retain(|app, _| names.contains(app));
        for app in names {
            if !self.open.contains_key(&app) {
                tx.execute("INSERT INTO views VALUES(?,?,?)", params![app, at, at])?;
                self.open.insert(app, tx.last_insert_rowid());
            }
        }
        tx.commit()?;
        self.saved = at;
        Ok(self)
    }
}

/// What Agent sees on the screens. The program in front is one of them, also in a mode of its own on the whole screen.
pub fn visible(activity: &Value) -> HashSet<String> {
    let names = activity["visible"].as_array().into_iter().flatten().filter_map(Value::as_str);
    names.chain(activity["foreground"].as_str().filter(|_| activity["visible"].is_array())).map(key).collect()
}

fn report(db: &Connection, days: u32, game: Option<String>, at: i64) -> Result<Value> {
    let marks = local_days(db, days)?;
    let from = marks[0].1;
    let titles: HashMap<String, String> = db
        .prepare("SELECT app,title FROM titles")?
        .query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?
        .collect::<rusqlite::Result<_>>()?;
    let title = |app: &str| titles.get(app).cloned().unwrap_or_else(|| app.to_string());

    let mut games = db
        .prepare("SELECT app,sum(end-start)/1000,count(*),max(end) FROM plays WHERE end>? GROUP BY app ORDER BY 2 DESC LIMIT 40")?
        .query_map([from], |r| Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?, r.get::<_, i64>(2)?, r.get::<_, i64>(3)?)))?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    let known: HashSet<String> = db.prepare("SELECT DISTINCT app FROM plays")?.query_map([], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?;

    // Time in front, cut at midnight.
    let mut daily = vec![(0i64, 0i64); days as usize];
    let mut spent = BTreeMap::<String, i64>::new();
    for row in db
        .prepare("SELECT name,start,end FROM sessions WHERE kind='foreground' AND end>?")?
        .query_map([from], |r| Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?, r.get::<_, i64>(2)?)))?
    {
        let (name, start, end) = row?;
        let app = key(&name);
        for (i, day) in daily.iter_mut().enumerate() {
            let time = (end.min(marks[i + 1].1) - start.max(marks[i].1)).max(0);
            day.0 += time;
            if known.contains(&app) {
                day.1 += time;
            }
            if time > 0 {
                *spent.entry(app.clone()).or_default() += time;
            }
        }
    }
    // Time on a screen, in front or beside it. Recorded since a later version, so there is a day on which it begins.
    let mut viewed = HashMap::<String, i64>::new();
    for row in db
        .prepare("SELECT app,sum(min(end,?2)-max(start,?1)) FROM views WHERE end>?1 AND start<?2 GROUP BY app")?
        .query_map([from, marks[days as usize].1], |r| Ok((r.get(0)?, r.get(1)?)))?
    {
        let (app, time) = row?;
        viewed.insert(app, time);
    }
    let since: Option<i64> = db.query_row("SELECT min(start) FROM views", [], |r| r.get(0))?;
    let since = since.filter(|s| *s > from);
    for (app, time) in &viewed {
        if *time >= MINUTE {
            spent.entry(app.clone()).or_default();
        }
    }
    let mut average = HashMap::new();
    for row in db
        .prepare("SELECT app,avg(cpu),avg(gpu),avg(memory) FROM usage WHERE at>? GROUP BY app")?
        .query_map([from], |r| Ok((r.get::<_, String>(0)?, (r.get::<_, Option<f64>>(1)?, r.get::<_, Option<f64>>(2)?, r.get::<_, Option<f64>>(3)?))))?
    {
        let (app, values) = row?;
        average.insert(app, values);
    }
    let mut apps: Vec<_> = spent.into_iter().filter(|(app, time)| *time >= 1000 || viewed.get(app).is_some_and(|v| *v >= MINUTE)).collect();
    apps.sort_by_key(|(app, time)| (-time, -viewed.get(app).copied().unwrap_or(0)));
    apps.truncate(40);
    let apps: Vec<_> = apps
        .into_iter()
        .map(|(app, time)| {
            let (cpu, gpu, memory) = average.get(&app).copied().unwrap_or_default();
            // Less than the time in front means that it was not recorded from the beginning.
            let visible = viewed.get(&app).filter(|v| **v + MINUTE >= time).map(|v| v.max(&time) / 1000);
            json!({"title":title(&app),"seconds":time/1000,"visible":visible,"game":known.contains(&app),
                "cpu":round(cpu),"gpu":round(gpu),"memory":memory.map(|m|m as i64),"app":app})
        })
        .collect();

    // A game chosen by hand may have no session in this span any more.
    let chosen = game.filter(|g| known.contains(g)).or_else(|| games.iter().max_by_key(|g| g.3).map(|g| g.0.clone()));
    let mut plays = vec![];
    let mut frames = vec![];
    if let Some(app) = &chosen {
        plays = db
            .prepare("SELECT id,start,end,average,typical,low,cpu,gpu,temperature,memory,vram FROM plays WHERE app=? ORDER BY start DESC LIMIT 20")?
            .query_map([app], |r| {
                let number = |i| r.get::<_, Option<f64>>(i).map(round);
                Ok(json!({"id":r.get::<_,i64>(0)?,"start":r.get::<_,i64>(1)?,"seconds":(r.get::<_,i64>(2)?-r.get::<_,i64>(1)?)/1000,
                    "average":number(3)?,"typical":number(4)?,"low":number(5)?,"cpu":number(6)?,"gpu":number(7)?,"temperature":number(8)?,
                    "memory":r.get::<_,Option<i64>>(9)?,"vram":r.get::<_,Option<i64>>(10)?}))
            })?
            .collect::<rusqlite::Result<_>>()?;
        if let Some(play) = plays.iter().find(|p: &&Value| p["average"].is_number()) {
            let rows = db
                .prepare("SELECT at,fps,low FROM frames WHERE play=? ORDER BY at")?
                .query_map([play["id"].as_i64()], |r| Ok((r.get::<_, i64>(0)?, r.get::<_, f64>(1)?, r.get::<_, f64>(2)?)))?
                .collect::<rusqlite::Result<Vec<_>>>()?;
            let step = rows.len().div_ceil(120).max(1);
            // Middle rate and worst low of each stretch: averaging would hide the dips.
            frames = rows
                .chunks(step)
                .map(|part| {
                    let fps = middle(&mut part.iter().map(|r| r.1).collect::<Vec<_>>());
                    let low = part.iter().map(|r| r.2).reduce(f64::min);
                    json!({"at":part[0].0,"fps":round(fps),"low":round(low),"play":play["id"]})
                })
                .collect();
        }
    }
    let games: Vec<_> = games
        .drain(..)
        .map(|(app, seconds, sessions, last)| {
            let (fps, low): (Option<f64>, Option<f64>) = db
                .query_row("SELECT avg(typical),avg(low) FROM plays WHERE app=? AND end>? AND average IS NOT NULL", params![app, from], |r| Ok((r.get(0)?, r.get(1)?)))
                .unwrap_or_default();
            json!({"title":title(&app),"seconds":seconds,"sessions":sessions,"last":last,"fps":round(fps),"low":round(low),"app":app})
        })
        .collect();
    let daily: Vec<_> = marks.iter().zip(&daily).map(|(m, d)| json!({"day":m.0,"seconds":d.0/1000,"games":d.1/1000})).collect();
    Ok(json!({"at":at,"days":days,"daily":daily,"apps":apps,"visible_since":since,"games":games,"game":chosen,"plays":plays,"frames":frames,
        "trend":trend(db,from,marks[days as usize].1)?,"unusual":alerts(db,at,20)?}))
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Ask {
    #[serde(default)]
    days: Option<u32>,
    #[serde(default)]
    game: Option<String>,
}

/// Everything the panel shows.
pub async fn overview(core: &Core, days: u32, game: Option<String>) -> Result<Value> {
    let mut out = core.store.run(move |db| report(db, days, game.map(|g| key(&g)), now())).await?;
    let state = core.snapshot()["state"].clone();
    out["now"] = running(core, &state);
    out["hardware"] = state["hardware"].clone();
    out["play"] = state["play"].clone();
    out["fps"] = state["modules"]["frames"].clone();
    Ok(out)
}

pub fn routes() -> axum::Router<Core> {
    use axum::{extract::{Query, State}, http::StatusCode, routing::get, Json};
    axum::Router::new()
        .route("/v1/activity", get(|State(c): State<Core>| async move {
            c.store.history().await.map(Json).map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
        }))
        .route("/v1/activity/unusual", get(|State(c): State<Core>| async move {
            c.store.run(|db| Ok(alerts(db, now(), 50)?)).await.map(Json).map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
        }))
        .route("/v1/activity/report", get(|State(c): State<Core>, Query(ask): Query<Ask>| async move {
            let days = ask.days.unwrap_or(7);
            if !(1..=90).contains(&days) || ask.game.as_ref().is_some_and(|g| g.len() > 260) {
                return Err(StatusCode::BAD_REQUEST);
            }
            // Whoever looks at this wants the next answer to be fresh.
            c.wake.0.notify_one();
            overview(&c, days, ask.game).await.map(Json).map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
        }))
}

// The programs with a window, and whatever else is busy.
fn running(core: &Core, state: &Value) -> Value {
    let windows = windows(state);
    let front = state["foreground"].as_str().map(key);
    let titles = core.activity.titles.lock().unwrap();
    let now = core.activity.now.lock().unwrap();
    let mut list: Vec<_> = now.1.iter().filter(|(app, load)| {
        windows.contains(*app) || load.cpu.unwrap_or(0.0) >= 1.0 || load.gpu.unwrap_or(0.0) >= 1.0
    }).collect();
    list.sort_by(|a, b| {
        let weight = |l: &Load| l.cpu.unwrap_or(0.0).max(l.gpu.unwrap_or(0.0));
        weight(b.1).total_cmp(&weight(a.1)).then_with(|| b.1.memory.cmp(&a.1.memory))
    });
    list.truncate(40);
    let apps: Vec<_> = list.into_iter().map(|(app, l)| json!({
        "app":app,"title":titles.get(app).unwrap_or(&l.name),"window":windows.contains(app),"front":front.as_ref()==Some(app),
        "cpu":round(l.cpu),"gpu":round(l.gpu),"memory":l.memory,"vram":l.vram,"processes":l.processes
    })).collect();
    json!({"at":now.0,"apps":apps})
}

pub async fn restore(core: &Core) -> Result<()> {
    let titles = core
        .store
        .run(|db| Ok(db.prepare("SELECT app,title FROM titles")?.query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<HashMap<String, String>>>()?))
        .await?;
    *core.activity.titles.lock().unwrap() = titles;
    announce(core, vec![]).await
}

#[cfg(test)]
pub fn empty() -> Connection {
    let db = Connection::open_in_memory().unwrap();
    db.execute_batch("CREATE TABLE sessions(kind TEXT, name TEXT, pid INTEGER, start INTEGER, end INTEGER);").unwrap();
    db.execute_batch(TABLES).unwrap();
    db.execute_batch(journal::TABLES).unwrap();
    db
}

#[cfg(test)]
fn minute(app: &str, cpu: f64, gib: f64) -> Minute {
    Minute { app: app.into(), front: false, cpu, gpu: Some(0.0), memory: gib * GIB, vram: None }
}

#[cfg(test)]
fn put(db: &Connection, m: &Minute, at: i64) {
    db.execute("INSERT INTO usage VALUES(?,?,?,?,?,?,?)", params![at, m.app, m.front, m.cpu, m.gpu, m.memory as i64, 0]).unwrap();
}

#[test]
fn unusual_only_against_its_own_past() {
    let db = empty();
    let at = 1_800_000_000_000i64;
    // Four days of an editor that idles, with a few heavy minutes in between.
    for day in 1..=4 {
        for i in 0..120 {
            put(&db, &minute("editor", if i == 60 { 30.0 } else { 2.0 }, 0.5), at - day * DAY + i * MINUTE);
        }
    }
    let run = |app: &str, cpu: f64, gib: f64, game: bool, minutes: i64, at: i64| {
        let mut cache = HashMap::new();
        let mut new = vec![];
        for i in 0..minutes {
            let m = minute(app, cpu, gib);
            put(&db, &m, at + i * MINUTE);
            new.extend(judge(&db, &m, game, at + i * MINUTE, &mut cache).unwrap());
        }
        new.len()
    };
    assert_eq!(run("editor", 35.0, 0.5, false, 4, at), 0, "not before five minutes");
    assert_eq!(run("editor", 35.0, 0.5, false, 6, at + HOUR), 1, "once, not every minute");
    let row = alerts(&db, at + HOUR + 6 * MINUTE, 5).unwrap();
    assert_eq!(row[0]["text"], "Uses 35% of the processor, usually 2%");
    assert_eq!(row[0]["open"], true);
    assert_eq!(alerts(&db, at + 3 * HOUR, 5).unwrap()[0]["open"], false);
    assert_eq!(run("editor", 8.0, 0.5, false, 6, at + 2 * HOUR), 0, "too little to matter");
    assert_eq!(run("editor", 2.0, 3.0, false, 6, at + 3 * HOUR), 1, "memory");
    assert_eq!(run("editor", 2.0, 0.5, false, 6, at + 4 * HOUR), 0, "as always");
    assert_eq!(run("newcomer", 90.0, 8.0, false, 30, at), 0, "no past, no verdict");
    db.execute("DELETE FROM alerts", []).unwrap();
    assert_eq!(run("editor", 60.0, 0.5, true, 6, at + 5 * HOUR), 0, "a game may work hard");
}

#[test]
fn hot_cards_and_full_drives() {
    let db = empty();
    let at = 1_800_000_000_000i64;
    let load = |at: i64, gpu: f64, heat: f64| { db.execute("INSERT INTO load VALUES(?,10,?,?,0,0,NULL)", params![at, gpu, heat]).unwrap(); };
    let run = |from: i64, gpu: f64, heat: f64| (0..6).filter(|i| { load(from + i * MINUTE, gpu, heat); hot(&db, from + i * MINUTE).unwrap().is_some() }).count();
    assert_eq!(run(at - 5 * DAY, 95.0, 90.0), 0, "no past, no verdict");
    db.execute("DELETE FROM load", []).unwrap();
    for day in 1..=4 {
        for i in 0..60 { load(at - day * DAY + i * MINUTE, 90.0, 66.0 + (i % 4) as f64); }
    }
    assert_eq!(run(at, 95.0, 71.0), 0, "a little warmer");
    assert_eq!(run(at + HOUR, 40.0, 85.0), 0, "only while it works");
    assert_eq!(run(at + 2 * HOUR, 95.0, 78.0), 1);
    assert_eq!(alerts(&db, at + 2 * HOUR + 5 * MINUTE, 1).unwrap()[0]["text"], "Graphics card at 78\u{b0}C, usually 68\u{b0}C");
    let see = |free: f64, total: f64, at: i64| full(&db, "D:", free * GIB, total * GIB, at).unwrap().is_some();
    assert!(!see(30.0, 500.0, at) && !see(60.0, 4000.0, at) && !see(0.1, 1.0, at));
    assert!(see(8.0, 100.0, at) && !see(7.0, 100.0, at + 5 * DAY) && see(40.0, 1000.0, at + 13 * DAY));
    assert_eq!(alerts(&db, at + 13 * DAY, 1).unwrap()[0]["text"], "Only 40.0 GB of 1000.0 GB free");
}

#[test]
fn report_cuts_at_midnight() {
    let db = empty();
    let marks = local_days(&db, 2).unwrap();
    let today = marks[1].1;
    db.execute("INSERT INTO sessions VALUES('foreground','Game',1,?,?)", [today - 60_000, today + 120_000]).unwrap();
    db.execute("INSERT INTO sessions VALUES('foreground','Editor',2,?,?)", [today - 5 * DAY, today - 5 * DAY + 9000]).unwrap();
    db.execute("INSERT INTO sessions VALUES('foreground','Editor',2,?,?)", [today + 120_000, today + 150_000]).unwrap();
    db.execute("INSERT INTO titles VALUES('game','The Game')", []).unwrap();
    db.execute("INSERT INTO plays VALUES(7,'game',?,?,24,99.5,100,60,20,90,70,5,6)", [today - 60_000, today + 120_000]).unwrap();
    for i in 0..300 {
        db.execute("INSERT INTO frames VALUES(7,?,100,?)", params![today + i * 5000, if i == 200 { 12.0 } else { 80.0 }]).unwrap();
    }
    for (at, cpu, game) in [(-60_000, 10.0, None), (0, 20.0, None), (60_000, 40.0, Some("game")), (HOUR, 90.0, None)] {
        db.execute("INSERT INTO load VALUES(?,?,NULL,50,1000,NULL,?)", params![today + at, cpu, game]).unwrap();
    }
    // Seen beside the game for five minutes, and another program that never was in front.
    let mut views = Views::default();
    let set = |names: &[&str]| names.iter().map(|n| n.to_string()).collect::<HashSet<_>>();
    let mut db = db;
    for (second, names) in [(0, set(&["editor", "player"])), (3, set(&["editor", "player"])), (33, set(&["editor", "player"])), (63, set(&["editor", "player"])), (94, set(&["editor", "player"])), (100, set(&["editor"])), (4000, set(&["editor"]))] {
        let at = today + second * 1000;
        if views.due(&names, at) {
            views = views.save(&mut db, names, at).unwrap();
        } else {
            assert_eq!(second, 3);
        }
    }
    let out = report(&db, 2, None, today + 200_000).unwrap();
    assert_eq!(out["visible_since"], today);
    assert_eq!((&out["apps"][0]["visible"], &out["apps"][1]["visible"]), (&Value::Null, &json!(100)), "no sleep, and nothing made up for the game");
    assert_eq!((&out["apps"][2]["app"], &out["apps"][2]["seconds"], &out["apps"][2]["visible"]), (&json!("player"), &json!(0), &json!(100)));
    let trend = &out["trend"];
    assert_eq!((trend["step"].as_i64(), trend["points"].as_array().unwrap().len() >= 47), (Some(HOUR), true));
    let point = trend["points"].as_array().unwrap().iter().find(|p| p["at"] == today).unwrap();
    assert_eq!((point["cpu"].as_f64(), point["cpu_high"].as_f64(), point["games"].as_f64()), (Some(30.0), Some(40.0), Some(0.5)));
    assert!(point["gpu"].is_null() && trend["points"][0]["cpu"].is_null(), "nothing measured is not zero");
    assert_eq!((trend["gaming"]["cpu"].as_f64(), trend["other"]["cpu"].as_f64()), (Some(40.0), Some(40.0)));
    assert_eq!(out["daily"].as_array().unwrap().len(), 2);
    assert_eq!((out["daily"][0]["seconds"].as_i64(), out["daily"][0]["games"].as_i64()), (Some(60), Some(60)));
    assert_eq!((out["daily"][1]["seconds"].as_i64(), out["daily"][1]["games"].as_i64()), (Some(150), Some(120)));
    assert_eq!(out["apps"][0]["title"], "The Game");
    assert_eq!(out["apps"][1]["seconds"], 30);
    assert_eq!(out["games"][0]["fps"], 100.0);
    assert_eq!(out["plays"][0]["average"], 99.5);
    let frames = out["frames"].as_array().unwrap();
    assert!(frames.len() <= 120 && frames.iter().any(|f| f["low"] == 12.0), "a dip stays visible");
}

#[test]
fn reads_the_graphics_counters_per_program() {
    assert_eq!(owner("pid_4312_luid_0x0_0xA_phys_0_eng_0_engtype_3D"), Some(4312));
    assert_eq!(owner("luid_0x0_0xA_phys_0"), None);
    let mut meter = Meter::new();
    let until = Instant::now() + Duration::from_millis(400);
    let mut n = 0u64;
    while Instant::now() < until {
        n = std::hint::black_box(n + 1);
    }
    let me = std::process::id();
    let engines = vec![
        (format!("pid_{me}_luid_0x0_0xA_phys_0_eng_0_engtype_3D"), 30.0),
        (format!("pid_{me}_luid_0x0_0xA_phys_0_eng_1_engtype_Copy"), 45.0),
        (format!("pid_{me}_luid_0x0_0xB_phys_0_eng_0_engtype_3D"), 99.0),
    ];
    let memory = vec![(format!("pid_{me}_luid_0x0_0xA_phys_0"), 1000.0)];
    let loads = meter.read(Some(("luid_0x0_0xA", &engines, &memory)));
    let path = std::env::current_exe().unwrap();
    let own = &loads[&key(&path.file_stem().unwrap().to_string_lossy())];
    assert_eq!((own.gpu, own.vram), (Some(45.0), Some(1000)));
    assert!(own.cpu.unwrap() > 0.0 && own.memory > 100_000, "{own:?}");
    assert_eq!(program(me).unwrap().to_lowercase(), path.to_string_lossy().to_lowercase());
}

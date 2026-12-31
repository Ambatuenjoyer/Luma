//! What happened on this PC: new drivers, Windows and game updates, crashes, and with what Core records anyway a
//! timeline of all of it. From the same data comes the recap of a week, with games that got slower after an update.
use super::*;
use crate::activity::{key, middle, DAY, HOUR, MINUTE};
use axum::{extract::{Query, State}, http::StatusCode, routing::get, Json, Router};
use rusqlite::{params, Connection, OptionalExtension};
use std::collections::{BTreeMap, HashMap, HashSet};

pub const TABLES: &str = "
    CREATE TABLE IF NOT EXISTS events(at INTEGER NOT NULL, kind TEXT NOT NULL, name TEXT NOT NULL, now TEXT, before TEXT, PRIMARY KEY(at,kind,name)) WITHOUT ROWID;
";

#[derive(Debug, PartialEq)]
struct Event {
    at: i64,
    kind: &'static str,
    name: String,
    now: Option<String>,
    before: Option<String>,
}

fn note(db: &Connection, e: &Event) -> Result<()> {
    db.prepare_cached("INSERT OR IGNORE INTO events VALUES(?,?,?,?,?)")?.execute(params![e.at, e.kind, e.name, e.now, e.before])?;
    Ok(())
}

// ---- Updates: whatever has another version than the last time

/// kind, id, name, version, and when it came if that is known.
type Version = (&'static str, String, String, String, Option<i64>);

fn versions() -> Vec<Version> {
    let mut all = vec![];
    if let Some((name, version)) = hardware::driver() {
        all.push(("driver", name.clone(), name, version, None));
    }
    if let Some(version) = windows_version() {
        all.push(("windows", String::new(), "Windows".into(), version, None));
    }
    all.extend(games::builds().into_iter().map(|b| ("game_update", b.id, b.name, b.build, (b.updated > 0).then_some(b.updated * 1000))));
    all
}

fn windows_version() -> Option<String> {
    use windows::core::HSTRING;
    use windows::Win32::System::Registry::{RegGetValueW, HKEY_LOCAL_MACHINE, RRF_RT_REG_DWORD, RRF_RT_REG_SZ};
    let path = HSTRING::from(r"SOFTWARE\Microsoft\Windows NT\CurrentVersion");
    let (mut build, mut patch) = ([0u16; 32], 0u32);
    let (mut long, mut four) = (std::mem::size_of_val(&build) as u32, 4u32);
    unsafe {
        RegGetValueW(HKEY_LOCAL_MACHINE, &path, &HSTRING::from("CurrentBuild"), RRF_RT_REG_SZ, None, Some(build.as_mut_ptr().cast()), Some(&mut long)).ok().ok()?;
        let _ = RegGetValueW(HKEY_LOCAL_MACHINE, &path, &HSTRING::from("UBR"), RRF_RT_REG_DWORD, None, Some((&mut patch as *mut u32).cast()), Some(&mut four));
    }
    let build = String::from_utf16_lossy(&build[..build.iter().position(|c| *c == 0)?]);
    Some(if patch > 0 { format!("{build}.{patch}") } else { build })
}

/// The first look only learns. A game that is installed anew is no update either.
fn compare(db: &Connection, seen: Vec<Version>, at: i64) -> Result<()> {
    let old: Option<String> = db.query_row("SELECT value FROM settings WHERE key='versions'", [], |r| r.get(0)).optional()?;
    let mut known: BTreeMap<String, String> = old.and_then(|o| serde_json::from_str(&o).ok()).unwrap_or_default();
    let mut changed = false;
    for (kind, id, name, version, since) in seen {
        let slot = format!("{kind} {id}");
        match known.get(&slot) {
            Some(v) if *v == version => continue,
            Some(before) => {
                let at = since.filter(|s| (at - 30 * DAY..=at).contains(s)).unwrap_or(at);
                // The numbers Steam gives a build mean nothing to people.
                let shown = kind != "game_update";
                note(db, &Event { at, kind, name, now: shown.then(|| version.clone()), before: shown.then(|| before.clone()) })?;
            }
            None => {}
        }
        known.insert(slot, version);
        changed = true;
    }
    if changed {
        db.execute("INSERT OR REPLACE INTO settings VALUES('versions',?)", [serde_json::to_string(&known)?])?;
    }
    Ok(())
}

// ---- Crashes, from the logs Windows keeps

fn plain(text: &str) -> String {
    text.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&apos;", "'").replace("&amp;", "&")
}

/// The time, the number and the texts of one entry. Windows always writes them in the same form.
fn entry(xml: &str) -> Option<(String, u32, Vec<String>)> {
    let after = |mark: &str| xml.find(mark).map(|i| &xml[i + mark.len()..]);
    let when = after("SystemTime=").and_then(|t| t.get(1..)?.split(['"', '\'']).next())?;
    let id = after("<EventID").and_then(|t| t.split_once('>')?.1.split('<').next()?.trim().parse().ok())?;
    let mut texts = vec![];
    let mut rest = after("<EventData").unwrap_or("");
    while let Some(i) = rest.find("<Data") {
        rest = &rest[i..];
        let Some((head, tail)) = rest.split_once('>') else { break };
        if head.ends_with('/') { texts.push(String::new()); rest = tail; continue }
        let Some((text, tail)) = tail.split_once("</Data>") else { break };
        texts.push(plain(text.trim()));
        rest = tail;
    }
    Some((when.into(), id, texts))
}

fn crash(xml: &str, time: impl Fn(&str) -> Option<i64>) -> Option<Event> {
    let (when, id, texts) = entry(xml)?;
    let at = time(&when)?;
    // Only file names: a path could say more than somebody wants to keep.
    let file = |i: usize| texts.get(i).map(|t| t.rsplit(['\\', '/']).next().unwrap_or(t)).filter(|t| !t.is_empty() && t.len() <= 200).map(str::to_owned);
    let event = |kind, name, now| Some(Event { at, kind, name, now, before: None });
    match id {
        1000 => event("crash", file(0)?, file(3).filter(|m| *m != "unknown" && Some(m) != file(0).as_ref())),
        1002 => event("hang", file(0)?, None),
        41 => event("power_loss", "The PC".into(), None),
        _ => None,
    }
}

fn logged(channel: &str, what: &str, back: i64) -> Vec<String> {
    use windows_sys::Win32::System::EventLog::{EvtClose, EvtNext, EvtQuery, EvtQueryChannelPath, EvtQueryReverseDirection, EvtRender, EvtRenderEventXml};
    let wide = |t: &str| t.encode_utf16().chain([0]).collect::<Vec<u16>>();
    let (channel, query) = (wide(channel), wide(&format!("*[System[{what} and TimeCreated[timediff(@SystemTime) <= {back}]]]")));
    let mut out = vec![];
    // Every handle is closed below, and Windows writes at most as many bytes as the buffer has.
    unsafe {
        let all = EvtQuery(0, channel.as_ptr(), query.as_ptr(), EvtQueryChannelPath | EvtQueryReverseDirection);
        if all == 0 {
            return out;
        }
        let (mut one, mut got) = (0, 0);
        let mut buffer = vec![0u16; 32768];
        while out.len() < 200 && EvtNext(all, 1, &mut one, 2000, 0, &mut got) != 0 {
            let (mut used, mut count) = (0, 0);
            if EvtRender(0, one, EvtRenderEventXml, (buffer.len() * 2) as u32, buffer.as_mut_ptr().cast(), &mut used, &mut count) != 0 {
                let text = String::from_utf16_lossy(&buffer[..used as usize / 2]);
                out.push(text.trim_end_matches('\0').to_owned());
            }
            EvtClose(one);
        }
        EvtClose(all);
    }
    out
}

pub async fn watch(core: Core) -> Result<()> {
    // Windows is still busy with starting everything.
    tokio::time::sleep(Duration::from_secs(20)).await;
    core.change("module.ready", json!("journal"), |s| s["modules"]["journal"] = json!("ready"));
    let mut back = 30 * DAY;
    loop {
        let found = tokio::task::spawn_blocking(move || {
            let mut logs = logged("Application", "(Provider[@Name='Application Error'] and EventID=1000 or Provider[@Name='Application Hang'] and EventID=1002)", back);
            logs.extend(logged("System", "Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41", back));
            (versions(), logs)
        }).await?;
        core.store.run(move |db| {
            let tx = db.transaction()?;
            compare(&tx, found.0, now())?;
            for xml in &found.1 {
                let time = |t: &str| tx.query_row("SELECT CAST(round((julianday(?)-2440587.5)*86400000) AS INTEGER)", [t.trim_end_matches('Z')], |r| r.get(0)).ok();
                if let Some(event) = crash(xml, time) { note(&tx, &event)?; }
            }
            Ok(tx.commit()?)
        }).await?;
        back = 2 * HOUR;
        tokio::time::sleep(Duration::from_secs(600)).await;
    }
}

// ---- The timeline

const GROUPS: [(&str, &str); 4] = [
    ("games", "'game'"), ("updates", "'driver','windows','game_update'"), ("crashes", "'crash','hang','power_loss'"), ("unusual", "'unusual'"),
];

fn span(ms: i64) -> String {
    let minutes = (ms / MINUTE).max(1);
    if minutes < 60 { format!("{minutes} min") } else { format!("{} h {} min", minutes / 60, minutes % 60) }
}

pub fn timeline(db: &Connection, before: i64, group: Option<&str>, search: &str, limit: usize) -> Result<Vec<Value>> {
    let kinds = match group {
        Some(g) => match GROUPS.iter().find(|x| x.0 == g) { Some(g) => format!("AND kind IN ({})", g.1), None => return Ok(vec![]) },
        None => String::new(),
    };
    let mut query = db.prepare(&format!("WITH everything AS (
            SELECT at,NULL AS until,kind,name AS title,now AS a,before AS b,NULL AS x,NULL AS y FROM events
            UNION ALL SELECT start,end,'game',app,NULL,NULL,typical,NULL FROM plays
            UNION ALL SELECT at,until,'unusual',app,kind,NULL,value,usual FROM alerts),
        named AS (SELECT at,until,kind,ifnull(t.title,e.title) AS title,a,b,x,y FROM everything e
            LEFT JOIN titles t ON t.app=iif(lower(e.title) LIKE '%.exe',substr(lower(e.title),1,length(e.title)-4),e.title))
        SELECT * FROM named WHERE at<?1 {kinds} AND instr(lower(title),lower(?2))>0 ORDER BY at DESC LIMIT ?3"))?;
    let rows = query.query_map(params![before, search, limit as i64], |r| {
        let (at, until, kind, title): (i64, Option<i64>, String, String) = (r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?);
        let (a, b): (Option<String>, Option<String>) = (r.get(4)?, r.get(5)?);
        let (x, y): (Option<f64>, Option<f64>) = (r.get(6)?, r.get(7)?);
        let text = match kind.as_str() {
            "game" => span(until.unwrap_or(at) - at) + &x.map(|f| format!(", {f:.0} fps")).unwrap_or_default(),
            "unusual" => activity::wording(a.as_deref().unwrap_or(""), x.unwrap_or(0.0), y.unwrap_or(0.0)),
            "driver" | "windows" => format!("Updated to {}, was {}", a.unwrap_or_default(), b.unwrap_or_default()),
            "game_update" => "Updated".into(),
            "crash" => a.map_or("Crashed".into(), |m| format!("Crashed in {m}")),
            "hang" => "Did not respond and was closed".into(),
            _ => "Went off without shutting down".into(),
        };
        Ok(json!({"at":at,"until":until,"kind":kind,"title":title,"text":text}))
    })?;
    Ok(rows.collect::<rusqlite::Result<_>>()?)
}

// ---- The week

/// Games whose frame rate is another one since an update, the latest update first.
fn turned(db: &Connection, from: i64, to: i64, titles: &HashMap<String, String>) -> Result<Vec<Value>> {
    let causes: Vec<(i64, String, String, Option<String>)> = db.prepare("SELECT at,kind,name,now FROM events WHERE kind IN ('driver','windows','game_update') AND at BETWEEN ? AND ? ORDER BY at DESC")?
        .query_map([from - 7 * DAY, to], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)))?.collect::<rusqlite::Result<_>>()?;
    let (mut out, mut done) = (vec![], HashSet::new());
    for (at, kind, name, version) in causes {
        let mut rates: BTreeMap<String, (Vec<f64>, Vec<f64>)> = BTreeMap::new();
        // Short ones are menus and loading screens.
        for row in db.prepare("SELECT app,start,typical FROM plays WHERE start BETWEEN ? AND ? AND end-start>=600000 AND typical>0")?
            .query_map([at - 30 * DAY, to], |r| Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?, r.get::<_, f64>(2)?)))? {
            let (app, start, fps) = row?;
            let both = rates.entry(app).or_default();
            if start < at { both.0.push(fps) } else { both.1.push(fps) }
        }
        for (app, (mut old, mut new)) in rates {
            let title = titles.get(&app).cloned().unwrap_or_else(|| app.clone());
            if kind == "game_update" && !title.eq_ignore_ascii_case(&name) || old.len() < 2 || new.len() < 2 { continue }
            let (Some(was), Some(is)) = (middle(&mut old), middle(&mut new)) else { continue };
            if (0.9..=1.1).contains(&(is / was)) || !done.insert(app) { continue }
            let since = match kind.as_str() { "driver" => format!("graphics driver {}", version.clone().unwrap_or_default()), "windows" => format!("Windows {}", version.clone().unwrap_or_default()), _ => "its update".into() };
            out.push(json!({"title":title,"fps":is.round(),"was":was.round(),"slower":is<was,"since":since,"at":at}));
        }
    }
    out.sort_by_key(|o| o["slower"] != true);
    Ok(out)
}

/// 0 is the week that is not over, 1 the last whole one. Weeks begin on Monday.
pub fn recap(db: &Connection, week: u32, at: i64) -> Result<Value> {
    let marks: Vec<(String, i64)> = {
        let mut q = db.prepare("SELECT date(?1/1000,'unixepoch','localtime','-6 days','weekday 1',?2), unixepoch(?1/1000,'unixepoch','localtime','start of day','-6 days','weekday 1',?2,'utc')*1000")?;
        (0..15).map(|i| q.query_row(params![at, format!("{} days", i - 7 - 7 * week as i64)], |r| Ok((r.get(0)?, r.get(1)?)))).collect::<rusqlite::Result<_>>()?
    };
    let (from, to) = (marks[7].1, marks[14].1);
    // A week that has just begun is compared with the same part of the one before.
    let cut = if week == 0 { at - 7 * DAY } else { from };
    let titles: HashMap<String, String> = db.prepare("SELECT app,title FROM titles")?.query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
    let title = |app: &str| titles.get(app).cloned().unwrap_or_else(|| app.to_owned());
    let known: HashSet<String> = db.prepare("SELECT DISTINCT app FROM plays")?.query_map([], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?;

    let mut days = vec![(0i64, 0i64); 7];
    let (mut before, mut spent) = ((0i64, 0i64), BTreeMap::<String, i64>::new());
    for row in db.prepare("SELECT name,start,end FROM sessions WHERE kind='foreground' AND end>? AND start<?")?
        .query_map([marks[0].1, to], |r| Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?, r.get::<_, i64>(2)?)))? {
        let (name, start, end) = row?;
        let app = key(&name);
        let game = known.contains(&app);
        let earlier = (end.min(from).min(cut) - start.max(marks[0].1)).max(0);
        before.0 += earlier;
        if game { before.1 += earlier }
        for (i, day) in days.iter_mut().enumerate() {
            let time = (end.min(marks[i + 8].1) - start.max(marks[i + 7].1)).max(0);
            day.0 += time;
            if game { day.1 += time }
            if time > 0 { *spent.entry(app.clone()).or_default() += time }
        }
    }
    let mut apps: Vec<_> = spent.into_iter().filter(|s| s.1 >= MINUTE && !known.contains(&s.0)).collect();
    apps.sort_by_key(|a| -a.1);
    let apps: Vec<_> = apps.into_iter().take(5).map(|(app, ms)| json!({"title":title(&app),"seconds":ms / 1000})).collect();

    let games: Vec<Value> = db.prepare("SELECT app,sum(min(end,?2)-max(start,?1))/1000,count(*),
            avg(typical),(SELECT avg(typical) FROM plays b WHERE b.app=p.app AND b.start BETWEEN ?1-2419200000 AND ?1-1 AND typical>0)
            FROM plays p WHERE end>?1 AND start<?2 GROUP BY app ORDER BY 2 DESC LIMIT 8")?
        .query_map([from, to], |r| Ok(json!({"title":title(&r.get::<_, String>(0)?),"seconds":r.get::<_, i64>(1)?,"sessions":r.get::<_, i64>(2)?,
            "fps":r.get::<_, Option<f64>>(3)?.map(f64::round),"usual":r.get::<_, Option<f64>>(4)?.map(f64::round)})))?.collect::<rusqlite::Result<_>>()?;
    let count = |kinds: &str| -> Result<i64> { Ok(db.query_row(&format!("SELECT count(*) FROM events WHERE kind IN ({kinds}) AND at BETWEEN ? AND ?"), [from, to - 1], |r| r.get(0))?) };
    let updates: Vec<Value> = timeline(db, to.min(at + 1), Some("updates"), "", 60)?.into_iter().filter(|e| e["at"].as_i64() >= Some(from)).collect();
    let seconds = |f: fn(&(i64, i64)) -> i64| days.iter().map(f).sum::<i64>() / 1000;
    Ok(json!({
        "week":week,"from":from,"to":to,"seconds":seconds(|d| d.0),"games_seconds":seconds(|d| d.1),
        "before":(before.0 > 0).then(|| json!({"seconds":before.0 / 1000,"games":before.1 / 1000})),
        "daily":marks[7..14].iter().zip(&days).map(|(m, d)| json!({"day":m.0,"seconds":d.0 / 1000,"games":d.1 / 1000})).collect::<Vec<_>>(),
        "games":games,"apps":apps,"updates":updates,"changed":turned(db, from, to, &titles)?,
        "crashes":count("'crash','hang'")?,"power_losses":count("'power_loss'")?,
        "unusual":db.query_row("SELECT count(*) FROM alerts WHERE at BETWEEN ? AND ?", [from, to - 1], |r| r.get::<_, i64>(0))?,
    }))
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Ask {
    before: Option<i64>,
    kind: Option<String>,
    search: Option<String>,
    limit: Option<usize>,
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Week {
    week: Option<u32>,
}

pub fn routes() -> Router<Core> {
    Router::new()
        .route("/v1/activity/timeline", get(|State(c): State<Core>, Query(ask): Query<Ask>| async move {
            let (limit, search) = (ask.limit.unwrap_or(60), ask.search.unwrap_or_default());
            if !(1..=200).contains(&limit) || search.len() > 100 || ask.kind.as_ref().is_some_and(|k| !GROUPS.iter().any(|g| g.0 == k)) {
                return Err(StatusCode::BAD_REQUEST);
            }
            c.store.run(move |db| timeline(db, ask.before.unwrap_or(now() + 1), ask.kind.as_deref(), &search, limit)).await
                .map(Json).map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
        }))
        .route("/v1/activity/recap", get(|State(c): State<Core>, Query(ask): Query<Week>| async move {
            let week = ask.week.unwrap_or(1);
            if week > 10 { return Err(StatusCode::BAD_REQUEST); }
            c.store.run(move |db| recap(db, week, now())).await.map(Json).map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
        }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn empty() -> Connection {
        let db = activity::empty();
        db.execute_batch("CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT NOT NULL);").unwrap();
        db
    }

    #[test]
    fn reads_what_windows_logs() {
        let xml = |id: u32, data: &str| format!("<Event xmlns='x'><System><Provider Name='Application Error' Guid='{{a}}'/><EventID Qualifiers='0'>{id}</EventID><TimeCreated SystemTime='2026-12-30T21:15:04.1234567Z'/></System><EventData>{data}</EventData></Event>");
        let time = |t: &str| (t == "2026-12-30T21:15:04.1234567Z").then_some(5);
        let event = |kind, name: &str, now: Option<&str>| Some(Event { at: 5, kind, name: name.into(), now: now.map(Into::into), before: None });
        assert_eq!(crash(&xml(1000, "<Data Name='AppName'>game.exe</Data><Data>1</Data><Data/><Data Name='ModuleName'>C:\\x\\driver&amp;co.dll</Data>"), time), event("crash", "game.exe", Some("driver&co.dll")));
        assert_eq!(crash(&xml(1000, "<Data>game.exe</Data><Data>1</Data><Data>2</Data><Data>game.exe</Data>"), time), event("crash", "game.exe", None));
        assert_eq!(crash(&xml(1002, "<Data>a.exe</Data>"), time), event("hang", "a.exe", None));
        assert_eq!(crash(&xml(41, ""), time), event("power_loss", "The PC", None));
        assert_eq!(crash(&xml(7, "<Data>a.exe</Data>"), time), None);
        assert_eq!(crash("<Event>", time), None);
    }

    #[test]
    fn updates_are_noticed_once() {
        let db = empty();
        let look = |driver: &str, build: &str, at| compare(&db, vec![("driver", "Card".into(), "Card".into(), driver.into(), None), ("game_update", "steam-1".into(), "Game".into(), build.into(), Some(at - HOUR))], at).unwrap();
        let count = || db.query_row("SELECT count(*) FROM events", [], |r| r.get::<_, i64>(0)).unwrap();
        look("1", "a", 100 * DAY);
        assert_eq!(count(), 0);
        look("2", "a", 101 * DAY);
        look("2", "b", 102 * DAY);
        look("2", "b", 103 * DAY);
        let all = timeline(&db, i64::MAX, Some("updates"), "", 9).unwrap();
        assert_eq!(all.len(), 2);
        assert_eq!((&all[0]["title"], &all[0]["at"]), (&json!("Game"), &json!(102 * DAY - HOUR)));
        assert_eq!(all[1]["text"], "Updated to 2, was 1");
    }

    #[test]
    fn a_week_and_what_got_slower() {
        let db = empty();
        // Wednesday, 30 December 2026, noon.
        let at = 1_798_632_000_000i64;
        db.execute("INSERT INTO titles VALUES('game','The Game')", []).unwrap();
        for day in 0..20 {
            let start = at - day * DAY;
            let fps = if day < 5 { 80.0 } else { 120.0 };
            db.execute("INSERT INTO plays(app,start,end,windows,average,typical,low) VALUES('game',?,?,1,?,?,50)", params![start, start + HOUR, fps, fps]).unwrap();
            db.execute("INSERT INTO sessions VALUES('foreground','Game',1,?,?)", [start, start + HOUR]).unwrap();
            db.execute("INSERT INTO sessions VALUES('foreground','Editor',1,?,?)", [start + HOUR, start + 3 * HOUR]).unwrap();
        }
        note(&db, &Event { at: at - 5 * DAY + 2 * HOUR, kind: "driver", name: "Card".into(), now: Some("566.36".into()), before: Some("561.09".into()) }).unwrap();
        note(&db, &Event { at: at - 9 * DAY, kind: "crash", name: "Game.exe".into(), now: None, before: None }).unwrap();
        let out = recap(&db, 1, at).unwrap();
        assert_eq!((&out["daily"][0]["day"], out["daily"].as_array().unwrap().len()), (&json!("2026-12-21"), 7));
        assert_eq!((&out["seconds"], &out["games_seconds"]), (&json!(7 * 3 * 3600), &json!(7 * 3600)));
        assert_eq!(out["before"]["games"], 7 * 3600);
        assert_eq!((&out["games"][0]["title"], &out["games"][0]["sessions"], &out["games"][0]["usual"]), (&json!("The Game"), &json!(7), &json!(120.0)));
        assert_eq!((&out["crashes"], out["updates"].as_array().unwrap().len()), (&json!(1), 1));
        assert_eq!(out["changed"], json!([{"title":"The Game","fps":80.0,"was":120.0,"slower":true,"since":"graphics driver 566.36","at":at - 5 * DAY + 2 * HOUR}]));
        let now_ = recap(&db, 0, at).unwrap();
        assert_eq!((&now_["daily"][0]["day"], &now_["before"]["games"]), (&json!("2026-12-28"), &json!(2 * 3600)));

        let all = timeline(&db, i64::MAX, None, "", 200).unwrap();
        assert_eq!(all.len(), 22);
        assert_eq!((&all[0]["title"], &all[0]["text"], &all[0]["kind"]), (&json!("The Game"), &json!("1 h 0 min, 80 fps"), &json!("game")));
        assert_eq!(timeline(&db, i64::MAX, Some("crashes"), "the g", 9).unwrap()[0]["text"], "Crashed");
        assert_eq!(timeline(&db, all[4]["at"].as_i64().unwrap(), None, "", 3).unwrap()[0], all[5]);
    }

    #[test]
    fn asks_this_machine() {
        let _ = (versions(), logged("Application", "EventID=1000", DAY));
        assert!(windows_version().is_some());
    }
}

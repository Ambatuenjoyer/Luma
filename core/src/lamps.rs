//! Hands the lamps on the network over to Luma Server while this PC is away, and takes them back.
//!
//! A lamp cannot tell two senders apart, so only one of both may send. While Core runs it tells the server every few seconds
//! that the lamps are driven here. The server goes on with them once that stops, or at once when Windows goes to sleep.
//! After a start or after sleep Agent sends nothing to lamps until it hears `lamps.take` from here. By then the server has
//! stopped, or there is none.
use super::*;
use server::{Line, Link, Server};
use std::{collections::HashMap, sync::atomic::AtomicBool, time::Instant};

const EVERY: Duration = Duration::from_secs(6);
/// How long the lamps wait for a server that does not answer. Agent itself waits for 20 seconds.
const PATIENCE: Duration = Duration::from_secs(12);
/// A server from before it could do this may be updated one day.
const OLD: Duration = Duration::from_secs(300);

#[derive(Default)]
pub struct Lamps {
    agent: Mutex<Value>,
    changed: Notify,
    asleep: AtomicBool,
    released: (Mutex<bool>, std::sync::Condvar),
}

impl Lamps {
    /// What Agent said last: whether its lamps wait, how many there are, and a word that changes with the plan.
    pub fn see(&self, now: &Value) {
        let mut agent = self.agent.lock().unwrap();
        if *agent != *now {
            *agent = now.clone();
            self.changed.notify_one();
        }
    }
}

// ---- Windows goes to sleep

unsafe extern "system" fn power(context: *const core::ffi::c_void, what: u32, _: *const core::ffi::c_void) -> u32 {
    use windows_sys::Win32::UI::WindowsAndMessaging::{PBT_APMRESUMEAUTOMATIC, PBT_APMSUSPEND};
    // The lamps live as long as Core does, see `listen`.
    let lamps = unsafe { &*(context as *const Lamps) };
    if what == PBT_APMSUSPEND {
        *lamps.released.0.lock().unwrap() = false;
        lamps.asleep.store(true, Ordering::SeqCst);
        lamps.changed.notify_one();
        // Windows waits for this for about two seconds.
        let _ = lamps.released.1.wait_timeout_while(lamps.released.0.lock().unwrap(), Duration::from_millis(1500), |done| !*done);
    } else if what == PBT_APMRESUMEAUTOMATIC {
        lamps.asleep.store(false, Ordering::SeqCst);
        lamps.changed.notify_one();
    }
    0
}

fn listen(lamps: &Arc<Lamps>) {
    use windows_sys::Win32::{System::Power::{PowerRegisterSuspendResumeNotification, DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS}, UI::WindowsAndMessaging::DEVICE_NOTIFY_CALLBACK};
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        // Both are never freed, as Windows may call at any time.
        let context = Arc::into_raw(lamps.clone()) as *mut core::ffi::c_void;
        let how = Box::leak(Box::new(DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS { Callback: Some(power), Context: context }));
        let mut handle = std::ptr::null_mut();
        let code = unsafe { PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, how as *mut _ as _, &mut handle) };
        if code != 0 { tracing::warn!(code, "sleep is only noticed afterwards"); }
    });
}

// ---- The plan

struct Kept { at: SystemTime, size: u64, sha: String, html: Arc<String> }
type Pages = HashMap<String, Kept>;

fn read(path: &str, known: &mut Pages) -> Result<String> {
    let file = std::fs::metadata(path)?;
    let (at, size) = (file.modified()?, file.len());
    if let Some(k) = known.get(path).filter(|k| k.at == at && k.size == size) { return Ok(k.sha.clone()) }
    ensure!(size <= 4 << 20, "larger than an effect may be");
    let html = String::from_utf8_lossy(&std::fs::read(path)?).trim_start_matches('\u{feff}').to_owned();
    let sha: String = <sha2::Sha256 as sha2::Digest>::digest(html.as_bytes()).iter().map(|b| format!("{b:02x}")).collect();
    known.insert(path.into(), Kept { at, size, sha: sha.clone(), html: Arc::new(html) });
    Ok(sha)
}

/// Agent names the files. The server gets what is in them, and no path.
fn prepare(plan: &mut Value, known: &mut Pages) {
    let mut used = std::collections::HashSet::new();
    if let Some(effects) = plan["effects"].as_array_mut() {
        effects.retain_mut(|e| {
            let Some(path) = e.as_object_mut().and_then(|e| e.remove("path")).and_then(|p| p.as_str().map(String::from)) else { return false };
            match read(&path, known) {
                Ok(sha) => { e["sha"] = json!(sha); used.insert(path); true }
                Err(error) => { tracing::warn!(%error, effect=%e["name"], "an effect stays on this PC"); false }
            }
        });
    }
    known.retain(|path, _| used.contains(path));
}

async fn send_plan(line: &mut Line, pages: &mut Pages) -> Result<()> {
    let mut plan = tokio::time::timeout(Duration::from_secs(5), agent(json!({"op":"lamps.plan"}))).await??;
    ensure!(plan["lamps"].is_array(), "no plan");
    let mut known = std::mem::take(pages);
    (plan, known) = tokio::task::spawn_blocking(move || { prepare(&mut plan, &mut known); (plan, known) }).await?;
    *pages = known;
    let (status, reply) = line.ask("PUT", "/v1/lamps", Some(&plan)).await?;
    ensure!(status == 200, "the server answers {status} to what the lamps show");
    for sha in reply["missing"].as_array().into_iter().flatten().filter_map(Value::as_str) {
        let Some(html) = pages.values().find(|k| k.sha == sha).map(|k| k.html.clone()) else { continue };
        let (status, _) = line.ask("PUT", &format!("/v1/lamps/pages/{sha}"), Some(&json!({"html":*html}))).await?;
        ensure!(status == 204, "the server answers {status} to an effect");
    }
    Ok(())
}

// ---- Who drives them

/// `leased`: the server goes on once Core is silent, so Agent has to stop then.
async fn take(leased: bool, changed: &Value) -> Result<()> {
    let reply = tokio::time::timeout(Duration::from_secs(4), agent(json!({"op":"lamps.take","leased":leased,"changed":changed}))).await??;
    ensure!(reply["accepted"] == true, "Agent does not take its lamps");
    Ok(())
}

enum Answer { Ours(Value), Old, No }

async fn claim(line: &mut Option<Line>, link: &Link) -> Result<Answer> {
    if line.is_none() { *line = Some(Line::to(link).await?); }
    let (status, reply) = line.as_mut().unwrap().ask("POST", "/v1/lamps", None).await?;
    Ok(match status { 200 => Answer::Ours(reply), 401 => Answer::No, 404 | 405 => Answer::Old, _ => anyhow::bail!("the server answers {status}") })
}

pub async fn watch(core: Core) -> Result<()> {
    listen(&core.lamps);
    let mut pages = Pages::new();
    let (mut line, mut last): (Option<Line>, Option<Link>) = (None, None);
    let (mut sent, mut leased, mut waiting): (Option<Value>, bool, Option<Instant>) = (None, false, None);
    loop {
        let link = core.server.link();
        if !matches!((&link, &last), (Some(a), Some(b)) if Server::same(a, b)) {
            (line, sent) = (None, None);
            last = link.clone();
        }
        let agent = core.lamps.agent.lock().unwrap().clone();
        let closed = agent["open"] == false;
        waiting = closed.then(|| waiting.unwrap_or_else(Instant::now));
        let mut pause = EVERY;
        if core.lamps.asleep.load(Ordering::SeqCst) {
            if let Some(link) = link.as_ref().filter(|_| sent.is_some()) {
                let work = async {
                    if line.is_none() { line = Some(Line::to(link).await?); }
                    line.as_mut().unwrap().ask("DELETE", "/v1/lamps", None).await
                };
                let done = tokio::time::timeout(Duration::from_millis(1300), work).await;
                tracing::info!(released = matches!(done, Ok(Ok((204, _)))), "this PC goes to sleep");
            }
            line = None; // It does not survive sleep.
            *core.lamps.released.0.lock().unwrap() = true;
            core.lamps.released.1.notify_all();
            pause = Duration::from_secs(3600);
        } else {
            // A PC without such lamps has nothing to say, once the server knows that.
            let none = agent["count"].as_i64().unwrap_or(0) == 0 && (sent.is_none() || sent.as_ref() == Some(&agent["plan"]));
            let answer = match &link {
                Some(link) if !none || agent.is_null() && sent.is_some() => {
                    let first = tokio::time::timeout(Duration::from_secs(4), claim(&mut line, link)).await;
                    match first {
                        Ok(Ok(a)) => Some(a),
                        // The server may have closed a connection that was quiet.
                        _ => { line = None; None }
                    }
                }
                _ => Some(Answer::No),
            };
            let ours = matches!(answer, Some(Answer::Ours(_)));
            match answer {
                Some(Answer::Ours(reply)) => {
                    if reply["empty"] == true { sent = None; }
                    let mut open = agent["open"] == true;
                    if closed || open && !leased {
                        match take(true, &reply["changed"]).await { Ok(()) => (leased, open) = (true, true), Err(error) => tracing::debug!(%error, "lamps") }
                    }
                    // Not before Agent has what was changed at the server, as that is forgotten there with a new plan.
                    let other = reply["changed"].as_array().is_some_and(|c| !c.is_empty());
                    if open && (closed || other || sent.as_ref() != Some(&agent["plan"])) {
                        match send_plan(line.as_mut().unwrap(), &mut pages).await {
                            Ok(()) => sent = Some(agent["plan"].clone()),
                            Err(error) => { tracing::info!(%error, "the server does not know what the lamps show"); line = None; }
                        }
                    }
                }
                Some(other) => {
                    if closed || leased { if take(false, &Value::Null).await.is_ok() { leased = false; } }
                    if let Answer::Old = other { pause = OLD; }
                }
                None => {
                    if waiting.is_some_and(|w| w.elapsed() > PATIENCE) { let _ = take(false, &Value::Null).await; leased = false; }
                    else { pause = Duration::from_secs(if closed { 1 } else { 3 }); }
                }
            }
            if !ours && agent.is_null() { leased = false; }
        }
        tokio::select! {
            _ = tokio::time::sleep(pause) => {}
            _ = core.lamps.changed.notified() => {}
        }
    }
}

#[test]
fn the_server_gets_no_paths() {
    let path = std::env::temp_dir().join(format!("luma-effect-{}.html", std::process::id()));
    std::fs::write(&path, b"\xef\xbb\xbfabc").unwrap();
    let mut pages = Pages::new();
    let mut plan = json!({"lamps":[],"effects":[{"id":"html:a","name":"A","path":path},{"id":"html:b","name":"B","path":"C:\\nowhere.html"}]});
    prepare(&mut plan, &mut pages);
    std::fs::remove_file(path).unwrap();
    assert_eq!(plan["effects"], json!([{"id":"html:a","name":"A","sha":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}]));
    assert_eq!(pages.len(), 1);
}

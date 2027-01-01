//! Sends what Core measures to Luma Server, which keeps it for good and looks for slow changes in it.
//! Nothing here is needed for Core to work, and nothing leaves this PC before the owner connects a server.
//!
//! While one is connected, triggers in the database note every new or changed row in `unsent`. A row leaves
//! that list once the server has confirmed it. So an outage of any length is caught up with, and no clock
//! and no counter has to be trusted. The rows themselves are kept as long as ever, see `activity::prune`.
use super::*;
use anyhow::Context;
use axum::{extract::{Query, State}, http::StatusCode, response::{IntoResponse, Response}, routing::{get, post}, Json, Router};
use hmac::{Hmac, Mac};
use http_body_util::{BodyExt, Full, Limited};
use hyper::{body::Bytes, client::conn::http1::SendRequest};
use rusqlite::{Connection, OptionalExtension};
use serde::{Deserialize, Serialize};
use sha2::Sha256;
use std::{path::PathBuf, time::Instant};
use subtle::ConstantTimeEq;
use tokio_rustls::rustls::{self, client::danger, pki_types};

const PORT: u16 = 17645;
const KINDS: [&str; 7] = ["titles", "usage", "load", "sessions", "plays", "frames", "alerts"];
const BATCH: i64 = 4000;
/// Rarely enough to let a server rest, often enough that what was just played is there soon.
const PAUSE: Duration = Duration::from_secs(300);

#[derive(Clone, Serialize, Deserialize)]
pub struct Link {
    pub address: String,
    fingerprint: String,
    token: String,
}

#[derive(Default)]
pub struct Status {
    last: Option<i64>,
    error: Option<&'static str>,
    /// The server is from before tablets could ask it.
    pub old: bool,
}

pub struct Server {
    path: PathBuf,
    link: Mutex<Option<Link>>,
    changed: Notify,
    pub status: Mutex<Status>,
    history: Mutex<Option<(Instant, u32, Value)>>,
    reports: Mutex<Option<(Instant, Value)>>,
    /// The copy of the setup that the server has: which server, and its digest.
    pub copied: Mutex<Option<(String, Vec<u8>)>>,
    pub restored: Mutex<Value>,
    /// The app file that is on its way to a tablet, or why the last one did not get there.
    sending: Mutex<Value>,
}

impl Server {
    pub fn load(path: PathBuf) -> Self {
        let read = || -> Result<Option<Link>> {
            Ok(if path.try_exists()? { Some(serde_json::from_slice(&db::dpapi(std::fs::read(&path)?, false)?)?) } else { None })
        };
        // A damaged file means connecting again. It is no reason for Core not to start.
        let link = read().unwrap_or_else(|e| { tracing::warn!(error=%e,"server access unreadable"); None });
        Self { path, link: Mutex::new(link), changed: Notify::new(), status: Default::default(), history: Default::default(), reports: Default::default(), copied: Default::default(), restored: Default::default(), sending: Default::default() }
    }

    pub fn send_now(&self) {
        self.changed.notify_one();
    }

    pub fn link(&self) -> Option<Link> {
        self.link.lock().unwrap().clone()
    }

    /// The same connection as another one.
    pub fn same(a: &Link, b: &Link) -> bool {
        a.token == b.token && a.address == b.address
    }

    fn keep(&self, link: Option<Link>) -> Result<()> {
        match &link {
            Some(l) => {
                let next = self.path.with_extension("tmp");
                std::fs::write(&next, db::dpapi(serde_json::to_vec(l)?, true)?)?;
                std::fs::rename(next, &self.path)?;
            }
            None if self.path.try_exists()? => std::fs::remove_file(&self.path)?,
            None => {}
        }
        *self.link.lock().unwrap() = link;
        *self.status.lock().unwrap() = Status::default();
        *self.history.lock().unwrap() = None;
        *self.copied.lock().unwrap() = None;
        self.changed.notify_one();
        Ok(())
    }
}

// ---- What has not been sent

fn note(db: &mut Connection, on: bool) -> Result<()> {
    let tx = db.transaction()?;
    if on {
        // Numbers are never used twice. A row that changes while it is on its way gets a new one, and is sent again.
        tx.execute_batch("CREATE TABLE IF NOT EXISTS unsent(number INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT NOT NULL, row INTEGER NOT NULL, UNIQUE(kind,row));")?;
        for kind in KINDS {
            for (when, event) in [("new", "INSERT"), ("changed", "UPDATE")] {
                tx.execute_batch(&format!("CREATE TRIGGER IF NOT EXISTS unsent_{when}_{kind} AFTER {event} ON {kind}
                    BEGIN INSERT OR REPLACE INTO unsent(kind,row) VALUES('{kind}',new.rowid); END;"))?;
            }
        }
        // Everything there is, for a server that may be new. That can take seconds, so it is done later and not here.
        tx.execute("INSERT OR REPLACE INTO settings VALUES('server_all','1')", [])?;
    } else {
        for kind in KINDS {
            tx.execute_batch(&format!("DROP TRIGGER IF EXISTS unsent_new_{kind}; DROP TRIGGER IF EXISTS unsent_changed_{kind};"))?;
        }
        tx.execute_batch("DROP TABLE IF EXISTS unsent; DELETE FROM settings WHERE key='server_all';")?;
    }
    tx.commit()?;
    Ok(())
}

fn fill(db: &mut Connection) -> Result<()> {
    let tx = db.transaction()?;
    if tx.execute("DELETE FROM settings WHERE key='server_all'", [])? > 0 {
        for kind in KINDS {
            tx.execute(&format!("INSERT OR IGNORE INTO unsent(kind,row) SELECT '{kind}',rowid FROM {kind}"), [])?;
        }
    }
    tx.commit()?;
    Ok(())
}

fn waiting(db: &Connection) -> Result<i64> {
    let on = db.query_row("SELECT EXISTS(SELECT 1 FROM sqlite_master WHERE name='unsent')", [], |r| r.get(0))?;
    Ok(if on { db.query_row("SELECT count(*) FROM unsent", [], |r| r.get(0))? } else { 0 })
}

/// The day by this PC's clock, counted from 1970.
fn day(at: &str) -> String {
    format!("unixepoch(date({at}/1000,'unixepoch','localtime'))/86400")
}

fn row_of(kind: &str) -> String {
    match kind {
        "titles" => "SELECT json_array(app,title) FROM titles WHERE rowid=?".into(),
        "usage" => format!("SELECT json_array(app,{},at,json(iif(front,'true','false')),cpu,gpu,memory,vram) FROM usage WHERE rowid=?", day("at")),
        "load" => format!("SELECT json_array({},at,cpu,gpu,temperature,memory,vram,game) FROM load WHERE rowid=?", day("at")),
        "sessions" => format!("SELECT json_array(json(iif(kind='game','true','false')),name,{},unixepoch(date(start/1000,'unixepoch','localtime','+1 day'),'utc')*1000,start,end)
            FROM sessions WHERE rowid=?", day("start")),
        "plays" => format!("SELECT json_array(app,{},start,end,ifnull(windows,0),average,typical,low,cpu,gpu,temperature,memory,vram) FROM plays WHERE rowid=?", day("start")),
        "frames" => "SELECT json_array(app,start,at,fps,f.low) FROM frames f JOIN plays p ON p.id=f.play WHERE f.rowid=?".into(),
        _ => "SELECT json_array(app,kind,at,until,value,usual) FROM alerts WHERE rowid=?".into(),
    }
}

/// The oldest rows that wait, in the form the server takes. Numbers without a row were deleted meanwhile.
fn gather(db: &Connection, most: i64) -> Result<Option<(Vec<i64>, Value)>> {
    let list = db.prepare("SELECT number,kind,row FROM unsent ORDER BY number LIMIT ?")?
        .query_map([most], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)))?.collect::<rusqlite::Result<Vec<(i64, String, i64)>>>()?;
    if list.is_empty() {
        return Ok(None);
    }
    let mut out = json!({});
    for kind in KINDS {
        let mut query = db.prepare(&row_of(kind))?;
        let mut rows = vec![];
        for (_, _, row) in list.iter().filter(|l| l.1 == kind) {
            let Some(text) = query.query_row([row], |r| r.get::<_, String>(0)).optional()? else { continue };
            // SQLite writes an infinite number in a way that is no JSON. Such a reading is worth nothing.
            let Ok(mut value) = serde_json::from_str::<Value>(&text) else { continue };
            if kind == "sessions" {
                value[1] = json!(activity::key(value[1].as_str().unwrap_or_default()));
            }
            rows.push(value);
        }
        if !rows.is_empty() {
            out[kind] = json!(rows);
        }
    }
    Ok(Some((list.into_iter().map(|l| l.0).collect(), out)))
}

fn sent(db: &mut Connection, numbers: Vec<i64>) -> Result<()> {
    let tx = db.transaction()?;
    for number in numbers {
        tx.prepare_cached("DELETE FROM unsent WHERE number=?")?.execute([number])?;
    }
    tx.commit()?;
    Ok(())
}

// ---- The connection

/// Accepts one certificate, or any while pairing: then the proofs decide.
#[derive(Debug)]
struct Pinned(Option<String>, rustls::crypto::WebPkiSupportedAlgorithms);

fn print(certificate: &[u8]) -> String {
    <Sha256 as sha2::Digest>::digest(certificate).iter().map(|b| format!("{b:02x}")).collect()
}

impl danger::ServerCertVerifier for Pinned {
    fn verify_server_cert(&self, end: &pki_types::CertificateDer<'_>, _: &[pki_types::CertificateDer<'_>], _: &pki_types::ServerName<'_>, _: &[u8], _: pki_types::UnixTime)
        -> std::result::Result<danger::ServerCertVerified, rustls::Error> {
        if self.0.as_ref().is_none_or(|pin| *pin == print(end)) {
            Ok(danger::ServerCertVerified::assertion())
        } else {
            Err(rustls::Error::InvalidCertificate(rustls::CertificateError::ApplicationVerificationFailure))
        }
    }
    fn verify_tls12_signature(&self, m: &[u8], c: &pki_types::CertificateDer<'_>, s: &rustls::DigitallySignedStruct) -> std::result::Result<danger::HandshakeSignatureValid, rustls::Error> {
        rustls::crypto::verify_tls12_signature(m, c, s, &self.1)
    }
    fn verify_tls13_signature(&self, m: &[u8], c: &pki_types::CertificateDer<'_>, s: &rustls::DigitallySignedStruct) -> std::result::Result<danger::HandshakeSignatureValid, rustls::Error> {
        rustls::crypto::verify_tls13_signature(m, c, s, &self.1)
    }
    fn supported_verify_schemes(&self) -> Vec<rustls::SignatureScheme> {
        self.1.supported_schemes()
    }
}

pub struct Line {
    send: SendRequest<Full<Bytes>>,
    fingerprint: String,
    token: Option<String>,
}

impl Line {
    async fn open(address: &str, pin: Option<String>, token: Option<String>) -> Result<Self> {
        #[allow(deprecated)] // As in remote.rs.
        let provider = rustls::crypto::ring::default_provider();
        let known = provider.signature_verification_algorithms;
        let config = rustls::ClientConfig::builder_with_provider(Arc::new(provider))
            .with_safe_default_protocol_versions()?
            .dangerous()
            .with_custom_certificate_verifier(Arc::new(Pinned(pin, known)))
            .with_no_client_auth();
        let stream = tokio::net::TcpStream::connect(address).await?;
        let stream = tokio_rustls::TlsConnector::from(Arc::new(config)).connect("luma-server".try_into()?, stream).await?;
        let fingerprint = print(stream.get_ref().1.peer_certificates().and_then(|c| c.first()).context("no certificate")?);
        let (send, talk) = hyper::client::conn::http1::handshake(hyper_util::rt::TokioIo::new(stream)).await?;
        tokio::spawn(async move { let _ = talk.await; }); // Ends with the sender.
        Ok(Self { send, fingerprint, token })
    }

    pub async fn to(link: &Link) -> Result<Self> {
        tokio::time::timeout(Duration::from_secs(6), Self::open(&link.address, Some(link.fingerprint.clone()), Some(link.token.clone()))).await?
    }

    pub async fn ask(&mut self, method: &str, path: &str, body: Option<&Value>) -> Result<(u16, Value)> {
        let mut request = hyper::Request::builder().method(method).uri(path).header("host", "luma-server");
        if let Some(token) = &self.token {
            request = request.header("authorization", format!("Bearer {token}"));
        }
        if body.is_some() {
            request = request.header("content-type", "application/json");
        }
        self.talk(request.body(Full::new(body.map(|b| Bytes::from(b.to_string())).unwrap_or_default()))?, 30).await
    }

    async fn talk(&mut self, request: hyper::Request<Full<Bytes>>, seconds: u64) -> Result<(u16, Value)> {
        let work = async {
            self.send.ready().await?;
            let reply = self.send.send_request(request).await?;
            let code = reply.status().as_u16();
            let data = Limited::new(reply.into_body(), 4 << 20).collect().await.map_err(|e| anyhow::anyhow!(e))?.to_bytes();
            Ok((code, serde_json::from_slice(&data).unwrap_or_default()))
        };
        tokio::time::timeout(Duration::from_secs(seconds), work).await?
    }

    async fn put_app(&mut self, tablet: &str, name: &str, file: Vec<u8>) -> Result<u16> {
        let request = hyper::Request::post(format!("/v1/tablets/{tablet}/app?name={}", escape(name))).header("host", "luma-server")
            .header("authorization", format!("Bearer {}", self.token.as_deref().unwrap_or_default())).body(Full::new(Bytes::from(file)))?;
        Ok(self.talk(request, 540).await?.0)
    }
}

fn prove(code: &str, parts: &[&str]) -> String {
    let mut mac = Hmac::<Sha256>::new_from_slice(code.as_bytes()).expect("any key length");
    mac.update(parts.join("\n").as_bytes());
    mac.finalize().into_bytes().iter().map(|b| format!("{b:02x}")).collect()
}

/// This PC towards servers. It stays when the server is disconnected, so that the history goes on later.
fn identity(db: &Connection) -> Result<String> {
    db.execute("INSERT OR IGNORE INTO settings VALUES('server_pc',?)", [db::secret()?])?;
    Ok(db.query_row("SELECT value FROM settings WHERE key='server_pc'", [], |r| r.get(0))?)
}

async fn pair(core: &Core, address: String, code: &str) -> std::result::Result<Link, &'static str> {
    let pc = core.store.run(|db| identity(db)).await.map_err(|_| "storage")?;
    let nonce = db::secret().map_err(|_| "rng")?;
    let name = std::env::var("COMPUTERNAME").ok().filter(|n| !n.is_empty() && n.len() <= 64).unwrap_or_else(|| "PC".into());
    let mut line = Line::open(&address, None, None).await.map_err(|_| "server_unreachable")?;
    let proof = prove(code, &["luma-server-pc-v1", &line.fingerprint, &nonce, &pc, &name]);
    let (status, reply) = line.ask("POST", "/v1/pair", Some(&json!({"pc":pc,"name":name,"nonce":nonce,"proof":proof}))).await.map_err(|_| "server_unreachable")?;
    match status {
        200 => {}
        403 => return Err("wrong_or_used_code"),
        _ => return Err("not_a_luma_server"),
    }
    let token = reply["token"].as_str().filter(|t| t.len() == 64).ok_or("not_a_luma_server")?;
    // Only this shows that the certificate belongs to the machine that made the code.
    let expected = prove(code, &["luma-server-v1", &line.fingerprint, &nonce, token]);
    if !bool::from(expected.as_bytes().ct_eq(reply["proof"].as_str().unwrap_or_default().as_bytes())) {
        return Err("not_a_luma_server");
    }
    Ok(Link { address, fingerprint: line.fingerprint.clone(), token: token.into() })
}

// ---- Sending

enum Refused {
    Access,
    Trouble(anyhow::Error),
}

impl<E: Into<anyhow::Error>> From<E> for Refused {
    fn from(e: E) -> Self {
        Self::Trouble(e.into())
    }
}

async fn send_all(core: &Core, link: &Link) -> std::result::Result<bool, Refused> {
    core.store.run(fill).await?;
    let mut line = None;
    let mut most = BATCH;
    let mut any = false;
    while let Some((numbers, rows)) = core.store.run(move |db| gather(db, most)).await? {
        if line.is_none() {
            line = Some(Line::to(link).await?);
        }
        let (status, _) = line.as_mut().unwrap().ask("POST", "/v1/sync", Some(&rows)).await?;
        match status {
            200 => {}
            401 => return Err(Refused::Access),
            // One row in there is nothing the server can use. Halving finds it, and only that one is left out.
            413 | 422 if numbers.len() > 1 => {
                most = (numbers.len() as i64 / 2).max(1);
                continue;
            }
            413 | 422 => tracing::warn!(row=%rows, "the server refuses a row"),
            _ => return Err(anyhow::anyhow!("the server answers {status}").into()),
        }
        most = (most * 2).min(BATCH);
        any = true;
        core.store.run(move |db| sent(db, numbers)).await?;
    }
    Ok(any)
}

async fn history(link: &Link, store: &db::Store, days: u32) -> Result<Value> {
    let today: i64 = store.run(|db| Ok(db.query_row(&format!("SELECT {}", day("?")), [now()], |r| r.get(0))?)).await?;
    let (status, reply) = Line::to(link).await?.ask("GET", &format!("/v1/insights?days={days}&today={today}"), None).await?;
    ensure!(status == 200 && reply.is_object(), "the server answers {status}");
    Ok(reply)
}

/// What the server has found becomes a notice here, once. It lists them for as long as they last.
async fn report(core: &Core, link: &Link) -> Result<()> {
    let found = history(link, &core.store, 30).await?;
    let server = link.fingerprint.clone();
    let new = core.store.run(move |db| {
        let known: Option<String> = db.query_row("SELECT value FROM settings WHERE key='server_seen'", [], |r| r.get(0)).optional()?;
        let last = known.as_deref().and_then(|k| k.strip_prefix(&server)).and_then(|n| n.trim().parse::<i64>().ok()).unwrap_or(0);
        let (mut new, mut top) = (vec![], last);
        let tx = db.transaction()?;
        for f in found["findings"].as_array().into_iter().flatten() {
            let id = f["id"].as_i64().unwrap_or(0);
            top = top.max(id);
            if let (true, true, Some(kind), Some(value), Some(usual)) = (id > last, f["open"] == true, f["kind"].as_str(), f["value"].as_f64(), f["usual"].as_f64()) {
                let app = f["app"].as_str().unwrap_or("Graphics card");
                new.extend(activity::raise(&tx, app, kind, value, usual, now())?);
            }
        }
        tx.execute("INSERT OR REPLACE INTO settings VALUES('server_seen',?)", [format!("{server} {top}")])?;
        tx.commit()?;
        Ok(new)
    }).await?;
    if new.is_empty() { Ok(()) } else { activity::announce(core, new).await }
}

// ---- For tablets, while this PC is away

/// The devices of this PC that may look. Everybody else has no business at the server either.
fn lookers(db: &Connection) -> Result<Vec<String>> {
    Ok(db.prepare("SELECT id FROM network_clients JOIN clients USING(id) WHERE EXISTS(SELECT 1 FROM json_each(scopes) WHERE value='read') ORDER BY paired_at DESC LIMIT 100")?
        .query_map([], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?)
}

/// What a tablet shows of a PC that is not there: the last readings and the panel's reports, with their time.
async fn portrait(core: &Core, age: Duration) -> Result<Value> {
    let kept = core.server.reports.lock().unwrap().as_ref().filter(|r| r.0.elapsed() < age).map(|r| r.1.clone());
    let reports = match kept {
        Some(reports) => reports,
        None => {
            let mut reports = json!({});
            for days in [1, 7, 30] {
                reports[days.to_string()] = activity::overview(core, days, None).await?;
            }
            let at = now();
            let (weeks, events) = core.store.run(move |db| Ok(([journal::recap(db, 0, at)?, journal::recap(db, 1, at)?], journal::timeline(db, at + 1, None, "", 100)?))).await?;
            for (i, week) in weeks.into_iter().enumerate() {
                reports[format!("week{i}")] = week;
            }
            reports["timeline"] = json!(events);
            *core.server.reports.lock().unwrap() = Some((Instant::now(), reports.clone()));
            reports
        }
    };
    let now_ = core.snapshot()["state"].clone();
    let mut state = json!({"host":{"name":now_["host"]["name"]}});
    for key in ["uptime", "game", "playing", "front", "foreground", "hardware"] {
        state[key] = now_[key].clone();
    }
    Ok(json!({"at":now(),"wake":now_["host"]["wake"],"body":{"state":state,"reports":reports}}))
}

/// Keeps what tablets may ask the server for up to date. The reports take work, so they are made less often than sent.
async fn show(core: &Core, link: &Link, age: Duration) -> Result<()> {
    let devices = core.store.run(|db| lookers(db)).await?;
    let mut line = Line::to(link).await?;
    let (status, _) = line.ask("PUT", "/v1/devices", Some(&json!(devices))).await?;
    core.server.status.lock().unwrap().old = matches!(status, 404 | 405);
    if status == 404 || status == 405 {
        return Ok(());
    }
    ensure!(status == 204, "the server answers {status}");
    if devices.is_empty() {
        return Ok(());
    }
    let (status, _) = line.ask("PUT", "/v1/last", Some(&portrait(core, age).await?)).await?;
    ensure!(status == 204, "the server answers {status}");
    Ok(())
}

/// After Windows was installed again: the server knows this PC as a new one until here. From now on it is the one the
/// copy came from, and everything is sent once more, now into its history.
pub async fn go_on_as(core: &Core, link: &Link, copy: i64) -> Result<()> {
    let (status, reply) = Line::to(link).await?.ask("POST", &format!("/v1/backups/{copy}/pc"), None).await?;
    if status == 409 {
        return Ok(()); // It is that PC already, or the old one is still in use.
    }
    let pc = reply["pc"].as_str().filter(|_| status == 200).with_context(|| format!("the server answers {status}"))?.to_owned();
    core.store.run(move |db| {
        let tx = db.transaction()?;
        tx.execute("INSERT OR REPLACE INTO settings VALUES('server_pc',?)", [pc])?;
        tx.execute("INSERT OR REPLACE INTO settings VALUES('server_all','1')", [])?;
        Ok(tx.commit()?)
    }).await
}

pub async fn say_goodbye(core: &Core) -> Result<()> {
    match core.server.link() {
        Some(link) => show(core, &link, Duration::from_secs(300)).await,
        None => Ok(()),
    }
}

pub async fn pass(core: &Core, device: &str) -> Response {
    let Some(link) = core.server.link() else {
        return fail(StatusCode::NOT_FOUND, "no_server");
    };
    let work = async {
        let mut line = Line::to(&link).await?;
        line.ask("POST", &format!("/v1/devices/{device}"), None).await
    };
    match tokio::time::timeout(Duration::from_secs(8), work).await {
        Ok(Ok((200, reply))) if reply["token"].is_string() => {
            core.server.reports.lock().unwrap().take();
            core.server.send_now(); // The first look at it should not come up empty.
            Json(json!({"address":link.address,"pin":link.fingerprint,"token":reply["token"]})).into_response()
        }
        Ok(Ok((404 | 405, _))) => fail(StatusCode::BAD_GATEWAY, "server_too_old"),
        _ => fail(StatusCode::BAD_GATEWAY, "server_unreachable"),
    }
}

/// Tablets learn from the state which server it is, and ask for access of their own when it is a new one.
fn tell(core: &Core, status: &str) {
    let server = core.server.link().map(|l| json!({"address":l.address,"pin":l.fingerprint})).unwrap_or_default();
    let old = core.snapshot();
    if old["state"]["modules"]["server"] != status || old["state"]["server"] != server {
        core.change("server.changed", json!(status), |s| {
            s["modules"]["server"] = json!(status);
            s["server"] = server;
        });
    }
}

pub async fn watch(core: Core) -> Result<()> {
    let mut failures = 0u32;
    let mut asked: Option<Instant> = None;
    // Said before the first contact, which can take a while. A tablet would think that there is no server any more.
    if core.server.link().is_some() { tell(&core, "starting"); }
    loop {
        let Some(link) = core.server.link() else {
            tell(&core, "disabled");
            (failures, asked) = (0, None);
            core.server.changed.notified().await;
            continue;
        };
        let mut result = send_all(&core, &link).await;
        if result.is_ok() {
            if let Err(e) = show(&core, &link, Duration::from_secs(900)).await {
                result = Err(e.into());
            }
        }
        if result.is_ok() {
            if let Err(e) = setup::keep(&core, &link).await {
                result = Err(e.into());
            }
        }
        // The server looks at new data every ten minutes, and what it looks for takes weeks.
        if matches!(result, Ok(true)) && asked.is_none_or(|a| a.elapsed() > Duration::from_secs(3600)) {
            asked = Some(Instant::now());
            if let Err(e) = report(&core, &link).await {
                result = Err(e.into());
            }
        }
        let error = match &result {
            Ok(_) => None,
            Err(Refused::Access) => Some("access_ended"),
            Err(Refused::Trouble(e)) => { tracing::debug!(error=%e, "server not reached"); Some("server_unreachable") }
        };
        {
            let mut status = core.server.status.lock().unwrap();
            status.error = error;
            if error.is_none() { status.last = Some(now()); }
        }
        tell(&core, match error { None => "ready", Some("access_ended") => "refused", _ => "offline" });
        failures = if error.is_some() { failures + 1 } else { 0 };
        let pause = if failures == 0 { PAUSE } else { Duration::from_secs(30 << (failures - 1).min(5)) };
        tokio::select! {
            _ = tokio::time::sleep(pause) => {}
            _ = core.server.changed.notified() => {}
        }
    }
}

// ---- Local API. All of it is for the owner, see `api::authenticate`, apart from the history.

fn fail(code: StatusCode, error: &str) -> Response {
    (code, Json(json!({"status":"failed","error":error}))).into_response()
}

async fn status(State(core): State<Core>) -> Response {
    let Ok(waiting) = core.store.run(|db| waiting(db)).await else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "storage");
    };
    let link = core.server.link();
    let status = core.server.status.lock().unwrap();
    Json(json!({"connected":link.is_some(),"address":link.map(|l| l.address),"last":status.last,"waiting":waiting,"error":status.error,"old":status.old})).into_response()
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Join {
    address: String,
    code: String,
}

fn place(text: &str) -> Option<String> {
    let (host, port) = match text.rsplit_once(':') { Some((h, p)) => (h, p.parse().ok()?), None => (text, PORT) };
    let fine = !host.is_empty() && host.len() <= 253 && host.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-');
    (fine && port > 0).then(|| format!("{host}:{port}"))
}

async fn join(State(core): State<Core>, Json(join): Json<Join>) -> Response {
    let code: String = join.code.chars().filter(|c| *c != '-').collect::<String>().to_ascii_uppercase();
    let (Some(address), true) = (place(&join.address), code.len() == 20 && code.bytes().all(|b| b.is_ascii_alphanumeric())) else {
        return fail(StatusCode::BAD_REQUEST, "invalid_address_or_code");
    };
    // Shorter than the time Luma Agent waits for this answer.
    let link = match tokio::time::timeout(Duration::from_millis(2200), pair(&core, address, &code)).await {
        Ok(Ok(link)) => link,
        Ok(Err(e)) => return fail(StatusCode::BAD_GATEWAY, e),
        Err(_) => return fail(StatusCode::BAD_GATEWAY, "server_unreachable"),
    };
    let saved = core.store.run(|db| note(db, true)).await.and_then(|_| core.server.keep(Some(link)));
    if saved.is_err() {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "storage");
    }
    StatusCode::NO_CONTENT.into_response()
}

async fn part(State(core): State<Core>) -> Response {
    let link = core.server.link();
    if core.server.keep(None).is_err() || core.store.run(|db| note(db, false)).await.is_err() {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "storage");
    }
    // A server that is away keeps a token that nobody has any more.
    tokio::spawn(async move {
        if let Some(link) = link {
            if let Ok(mut line) = Line::to(&link).await { let _ = line.ask("DELETE", "/v1/self", None).await; }
        }
    });
    StatusCode::NO_CONTENT.into_response()
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Ask {
    days: Option<u32>,
}

async fn look_back(State(core): State<Core>, Query(ask): Query<Ask>) -> Response {
    let days = ask.days.unwrap_or(30);
    if !(1..=3660).contains(&days) {
        return fail(StatusCode::BAD_REQUEST, "invalid_days");
    }
    let Some(link) = core.server.link() else {
        return fail(StatusCode::NOT_FOUND, "no_server");
    };
    // The panel and a tablet may ask every few seconds.
    let kept = core.server.history.lock().unwrap().as_ref().filter(|h| h.1 == days && h.0.elapsed() < Duration::from_secs(60)).map(|h| h.2.clone());
    if let Some(kept) = kept {
        return Json(kept).into_response();
    }
    match tokio::time::timeout(Duration::from_secs(6), history(&link, &core.store, days)).await {
        Ok(Ok(out)) => {
            *core.server.history.lock().unwrap() = Some((Instant::now(), days, out.clone()));
            Json(out).into_response()
        }
        _ => fail(StatusCode::BAD_GATEWAY, "server_unreachable"),
    }
}

// ---- Lamps that somebody has set here, past Home Assistant

/// The lamps that were set by hand since the last look. What was before the first one is old.
pub fn newer(before: Option<&Value>, now: &Value) -> Vec<String> {
    let Some(before) = before else { return vec![] };
    now.as_object().into_iter().flatten().filter(|(id, at)| before[id.as_str()] != **at).map(|(id, _)| id.clone()).collect()
}

/// The server ends the automations that are at work on them. Without a server or Home Assistant nothing happens.
pub async fn hands(core: Core, lamps: Vec<String>) {
    let Some(link) = core.server.link() else { return };
    let work = async { Line::to(&link).await?.ask("POST", "/v1/lights/hands", Some(&json!(lamps))).await };
    match tokio::time::timeout(Duration::from_secs(8), work).await {
        Ok(Ok((200, reply))) if reply["ended"].as_array().is_some_and(|e| !e.is_empty()) => {
            tracing::info!(automations=%reply["ended"], "ended for a lamp that was set by hand");
            let _ = tokio::time::timeout(Duration::from_secs(3), agent(json!({"op":"lighting.again","ids":lamps}))).await;
        }
        Ok(Ok(_)) => {} // Also a server from before it could do this.
        _ => tracing::info!("the server was not told of a lamp that was set by hand"),
    }
}

#[test]
fn lamps_set_by_hand() {
    let now = json!({"a":5,"b":7});
    assert!(newer(None, &now).is_empty() && newer(Some(&now), &now).is_empty() && newer(Some(&Value::Null), &Value::Null).is_empty());
    assert_eq!(newer(Some(&json!({"a":5,"b":6})), &now), ["b"]);
    assert_eq!(newer(Some(&json!({})), &now), ["a", "b"]);
}

// ---- Tablets that the server manages. What can be asked for is the server's business, see its README. All for the owner.

fn escape(text: &str) -> String {
    text.bytes().map(|b| if b.is_ascii_alphanumeric() || b"-_.".contains(&b) { char::from(b).to_string() } else { format!("%{b:02X}") }).collect()
}

/// Shorter than the time Luma Agent waits for this answer.
async fn hand_on(core: &Core, method: &str, path: &str, body: Option<&Value>) -> Response {
    let Some(link) = core.server.link() else {
        return fail(StatusCode::NOT_FOUND, "no_server");
    };
    let work = async { Line::to(&link).await?.ask(method, path, body).await };
    match tokio::time::timeout(Duration::from_millis(2200), work).await {
        // The server is from before it could do this. It answers a missing tablet with a word.
        Ok(Ok((404 | 405, reply))) if reply["error"].is_null() => fail(StatusCode::BAD_GATEWAY, "server_too_old"),
        Ok(Ok((code, reply))) => {
            let code = StatusCode::from_u16(code).unwrap_or(StatusCode::BAD_GATEWAY);
            if reply.is_null() { code.into_response() } else { (code, Json(reply)).into_response() }
        }
        _ => fail(StatusCode::BAD_GATEWAY, "server_unreachable"),
    }
}

type Id = axum::extract::Path<String>;

async fn tablets(State(core): State<Core>) -> Response {
    hand_on(&core, "GET", "/v1/tablets", None).await
}

async fn tablet(State(core): State<Core>, axum::extract::Path(id): Id, request: axum::extract::Request) -> Response {
    if !commands::valid_id(&id) {
        return fail(StatusCode::BAD_REQUEST, "invalid_id");
    }
    let method = request.method().to_string();
    let body = axum::body::to_bytes(request.into_body(), 4096).await.ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok());
    if method == "POST" && body.is_none() {
        return fail(StatusCode::BAD_REQUEST, "invalid_value");
    }
    hand_on(&core, &method, &format!("/v1/tablets/{id}"), body.as_ref()).await
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct AppFile {
    path: PathBuf,
}

/// Sends an app file from this PC. That takes longer than anybody waits, so `GET /v1/server/sending` tells how it went.
async fn send_app(State(core): State<Core>, axum::extract::Path(id): Id, Json(app): Json<AppFile>) -> Response {
    let Some(link) = core.server.link() else {
        return fail(StatusCode::NOT_FOUND, "no_server");
    };
    let fits = app.path.is_absolute() && app.path.extension().is_some_and(|e| e.eq_ignore_ascii_case("apk"))
        && std::fs::metadata(&app.path).is_ok_and(|m| m.is_file() && m.len() <= 512 << 20);
    if !commands::valid_id(&id) || !fits {
        return fail(StatusCode::BAD_REQUEST, "invalid_file");
    }
    let name = app.path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
    {
        let mut sending = core.server.sending.lock().unwrap();
        if sending["busy"] == true {
            return fail(StatusCode::CONFLICT, "busy");
        }
        *sending = json!({"tablet":id,"name":name,"busy":true,"error":null});
    }
    tokio::spawn(async move {
        let work = async {
            let file = tokio::task::spawn_blocking(move || std::fs::read(app.path)).await??;
            Line::to(&link).await?.put_app(&id, &name, file).await
        };
        let error = match work.await {
            Ok(200..=299) => None,
            Ok(409) => Some("busy"),
            Ok(422) => Some("not_an_app"),
            Ok(_) => Some("server_refused"),
            Err(e) => { tracing::warn!(error=%e, "app file not sent"); Some("server_unreachable") }
        };
        *core.server.sending.lock().unwrap() = json!({"tablet":id,"name":name,"busy":false,"error":error});
    });
    StatusCode::ACCEPTED.into_response()
}

pub fn routes() -> Router<Core> {
    Router::new()
        .route("/v1/server", get(status).put(join).delete(part))
        .route("/v1/server/send", post(|State(c): State<Core>| async move {
            c.server.changed.notify_one();
            StatusCode::NO_CONTENT
        }))
        .route("/v1/server/tablets", get(tablets))
        .route("/v1/server/tablets/{id}", get(tablet).post(tablet).delete(tablet))
        .route("/v1/server/tablets/{id}/app", post(send_app))
        .route("/v1/server/sending", get(|State(c): State<Core>| async move { Json(c.server.sending.lock().unwrap().clone()) }))
        .route("/v1/activity/history", get(look_back))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn known_proof() {
        // The same line as in Luma Server.
        assert_eq!(prove("0123456789ABCDEFGHJK", &["luma-server-pc-v1", "aa", "bb", "cc", "PC"]), "2615fdb809dd708cec82fcfc43448b71d654470be7d5bca05245e959219e9f40");
    }

    #[test]
    fn names_in_an_address() {
        assert_eq!(escape("Größe & Co-1.0"), "Gr%C3%B6%C3%9Fe%20%26%20Co-1.0");
    }

    #[test]
    fn addresses() {
        assert_eq!(place("192.168.1.5").as_deref(), Some("192.168.1.5:17645"));
        assert_eq!(place("tower.local:99").as_deref(), Some("tower.local:99"));
        for wrong in ["", "http://x", "a b", "x:", "x:0", "x:99999", "ADDRESS/"] {
            assert_eq!(place(wrong), None, "{wrong}");
        }
    }

    #[test]
    fn every_row_waits_until_it_is_confirmed_as_it_is_now() {
        let path = std::env::temp_dir().join(format!("luma-{}.sqlite", db::secret().unwrap()));
        db::Store(path.clone()).init().unwrap();
        let mut db = Connection::open(&path).unwrap();
        let at = now();
        let play = "INSERT INTO plays(id,app,start,end,windows,typical) VALUES(1,'game',?1,?1,0,60)";
        db.execute("INSERT INTO usage VALUES(?,'old',1,2.5,NULL,100,NULL)", [at]).unwrap();
        assert_eq!(waiting(&db).unwrap(), 0, "nothing is noted without a server");
        note(&mut db, true).unwrap();
        db.execute("INSERT INTO sessions VALUES('foreground','Ünder',4,?1,?1)", [at]).unwrap();
        fill(&mut db).unwrap();
        fill(&mut db).unwrap();
        assert_eq!(waiting(&db).unwrap(), 2);
        let (numbers, rows) = gather(&db, 100).unwrap().unwrap();
        let today = rows["usage"][0][1].as_i64().unwrap();
        assert!((today - at / 86_400_000).abs() <= 1);
        assert_eq!(rows["usage"][0], json!(["old", today, at, true, 2.5, null, 100, null]));
        assert_eq!((&rows["sessions"][0][0], &rows["sessions"][0][1]), (&json!(false), &json!("ünder")));
        let midnight = rows["sessions"][0][3].as_i64().unwrap();
        assert!(midnight > at && midnight - at <= 25 * 3_600_000);
        // The session goes on while the first batch is on its way.
        db.execute("UPDATE sessions SET end=end+5000", []).unwrap();
        sent(&mut db, numbers).unwrap();
        let (numbers, rows) = gather(&db, 100).unwrap().unwrap();
        assert_eq!((numbers.len(), rows["sessions"][0][5].as_i64(), rows.get("usage")), (1, Some(at + 5000), None));
        sent(&mut db, numbers).unwrap();
        assert!(gather(&db, 100).unwrap().is_none());
        // Frames go with the start of their play. A row that is gone meanwhile leaves no trace.
        db.execute(play, [at]).unwrap();
        db.execute("INSERT INTO frames VALUES(1,?,60,40)", [at + 5000]).unwrap();
        db.execute("INSERT INTO load VALUES(?,1,NULL,NULL,2,NULL,'game')", [at]).unwrap();
        db.execute("DELETE FROM load", []).unwrap();
        let (numbers, rows) = gather(&db, 100).unwrap().unwrap();
        assert_eq!((numbers.len(), &rows["frames"][0], rows.get("load")), (3, &json!(["game", at, at + 5000, 60.0, 40.0]), None));
        note(&mut db, false).unwrap();
        db.execute("UPDATE plays SET end=end+1", []).unwrap();
        assert_eq!(waiting(&db).unwrap(), 0);
        drop(db);
        let _ = std::fs::remove_file(path);
    }
}

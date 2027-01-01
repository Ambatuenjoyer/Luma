//! Encrypted access for paired devices on the home network. Off until the
//! owner turns it on for one network adapter. The loopback API is unchanged.
//!
//! The certificate is self-signed, so pairing has to prove who is on the other
//! end. Core shows a short-lived code. Both sides send an HMAC keyed with that
//! code over the certificate they see. Somebody in the middle has another
//! certificate and cannot produce either proof. Afterwards the device pins it.
//!
//! The other way needs no code. The device asks, both screens show the same six
//! digits, and the owner presses Allow on the PC. The digits come from the
//! certificate and a random number of each side. The device commits to its own
//! before it sees Core's, so nobody in between can steer towards equal digits.
use super::*;
use axum::{
    extract::State,
    http::StatusCode,
    response::{IntoResponse, Response},
    routing::{get, post},
    Extension, Json, Router,
};
use hmac::{Hmac, Mac};
use hyper_util::rt::{TokioIo, TokioTimer};
use serde::{Deserialize, Serialize};
use sha2::Sha256;
use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::time::Instant;
use subtle::ConstantTimeEq;
use tokio_rustls::{rustls, TlsAcceptor};

pub const PORT: u16 = 17644;
const OFFER_TIME: Duration = Duration::from_secs(300);
const ATTEMPTS: u8 = 5;
// Without letters that are easy to misread. 12 characters are 60 bits, too
// many to search in the five minutes before a code expires.
const ALPHABET: &[u8; 32] = b"0123456789ABCDEFGHJKMNPQRSTVWXYZ";
const SCOPES: [&str; 9] = ["read", "apps", "media", "lighting", "display", "audio", "scripts", "sleep", "assistant"];
// What Allow on the PC gives. Scripts are only for a code made for them.
const ALLOWED: [&str; 8] = ["read", "apps", "media", "lighting", "display", "audio", "sleep", "assistant"];
/// How long the question stays on the PC, and how long a device may take to get there.
const QUESTION_TIME: Duration = Duration::from_secs(90);
const CONFIRM_TIME: Duration = Duration::from_secs(10);

/// Marks requests that came in over the network.
#[derive(Clone)]
pub struct Network;

#[derive(Clone, Default, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
struct Config {
    enabled: bool,
    #[serde(default)]
    adapter: Option<String>,
}

#[derive(Clone, Debug, Serialize, PartialEq)]
struct Adapter {
    id: String,
    name: String,
    address: Ipv4Addr,
    broadcast: Ipv4Addr,
    mac: String,
}

struct Offer {
    code: String,
    scopes: Vec<String>,
    until: Instant,
    attempts: u8,
}

struct Question {
    /// Of the secret that only the asking device has.
    key: Vec<u8>,
    name: String,
    commitment: String,
    nonce: String,
    shown: bool,
    until: Instant,
}

/// One question at a time. A refused or ignored one makes the next one wait, longer each time.
#[derive(Default)]
struct Gate {
    open: Option<Question>,
    next: Option<Instant>,
    refused: u32,
}

impl Gate {
    fn tidy(&mut self, at: Instant) {
        if self.open.as_ref().is_some_and(|q| q.until <= at) && self.open.take().unwrap().shown {
            self.refuse(at);
        }
    }

    fn refuse(&mut self, at: Instant) {
        self.open = None;
        self.next = Some(at + Duration::from_secs((30 << self.refused.min(7)).min(3600)));
        self.refused += 1;
    }

    /// Seconds to wait, if it is too early for a question.
    fn wait(&mut self, at: Instant) -> Option<u64> {
        self.tidy(at);
        let until = match &self.open {
            Some(q) => Some(q.until),
            None => self.next.filter(|n| *n > at),
        }?;
        Some((until - at).as_secs() + 1)
    }

    fn mine(&mut self, key: &str, at: Instant) -> Option<&mut Question> {
        self.tidy(at);
        let key = db::digest(key);
        self.open.as_mut().filter(|q| bool::from(q.key.ct_eq(&key)))
    }
}

pub struct Remote {
    gate: Mutex<Gate>,
    tls: Arc<rustls::ServerConfig>,
    fingerprint: String,
    changed: Notify,
    offer: Mutex<Option<Offer>>,
    status: Mutex<Value>,
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn unhex(text: &str) -> Option<Vec<u8>> {
    (text.len() % 2 == 0 && text.bytes().all(|b| b.is_ascii_hexdigit())).then(|| {
        (0..text.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&text[i..i + 2], 16).unwrap())
            .collect()
    })
}

#[derive(Serialize, Deserialize)]
struct Identity {
    certificate: String,
    key: String,
}

impl Remote {
    pub fn load(path: std::path::PathBuf) -> Result<Self> {
        if !path.try_exists()? {
            let key = rcgen::KeyPair::generate()?;
            let mut params = rcgen::CertificateParams::new(vec!["luma-core".into()])?;
            params.distinguished_name = rcgen::DistinguishedName::new();
            params
                .distinguished_name
                .push(rcgen::DnType::CommonName, "Luma Core");
            params.not_before = rcgen::date_time_ymd(2025, 1, 1);
            params.not_after = rcgen::date_time_ymd(2075, 1, 1);
            let certificate = params.self_signed(&key)?;
            let identity = Identity {
                certificate: hex(certificate.der()),
                key: hex(&key.serialize_der()),
            };
            let tmp = path.with_extension("tmp");
            std::fs::write(&tmp, db::dpapi(serde_json::to_vec(&identity)?, true)?)?;
            std::fs::rename(tmp, &path)?;
        }
        let identity: Identity = serde_json::from_slice(&db::dpapi(std::fs::read(path)?, false)?)?;
        let bad = || anyhow::anyhow!("damaged network identity");
        let certificate = unhex(&identity.certificate).ok_or_else(bad)?;
        let key = unhex(&identity.key).ok_or_else(bad)?;
        let fingerprint = hex(&<Sha256 as sha2::Digest>::digest(&certificate));
        // Marked deprecated because it lacks post-quantum key exchange. The alternative
        // needs CMake and NASM to build, for a connection inside one house.
        #[allow(deprecated)]
        let provider = rustls::crypto::ring::default_provider();
        let mut tls = rustls::ServerConfig::builder_with_provider(Arc::new(provider))
        .with_safe_default_protocol_versions()?
        .with_no_client_auth()
        .with_single_cert(
            vec![certificate.into()],
            rustls::pki_types::PrivatePkcs8KeyDer::from(key).into(),
        )?;
        tls.alpn_protocols = vec![b"http/1.1".to_vec()];
        Ok(Self {
            tls: Arc::new(tls),
            fingerprint,
            changed: Notify::new(),
            offer: Mutex::new(None),
            gate: Mutex::default(),
            status: Mutex::new(json!({"listening":null,"error":null})),
        })
    }
}

// Active adapters with a private IPv4 address. A public address is never offered.
fn adapters() -> Vec<Adapter> {
    use windows_sys::Win32::NetworkManagement::IpHelper::{
        GetAdaptersAddresses, GAA_FLAG_SKIP_ANYCAST, GAA_FLAG_SKIP_DNS_SERVER,
        GAA_FLAG_SKIP_MULTICAST, IP_ADAPTER_ADDRESSES_LH,
    };
    use windows_sys::Win32::Networking::WinSock::{AF_INET, SOCKADDR_IN};
    let mut size = 32 * 1024u32;
    let mut found = vec![];
    for _ in 0..4 {
        let mut buffer = vec![0u64; size as usize / 8 + 1];
        let head = buffer.as_mut_ptr().cast::<IP_ADAPTER_ADDRESSES_LH>();
        // The buffer is aligned for the structure and outlives the walk below.
        // Windows only links nodes and strings that lie inside it.
        let code = unsafe {
            GetAdaptersAddresses(
                AF_INET as u32,
                GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                std::ptr::null(),
                head,
                &mut size,
            )
        };
        if code == 111 {
            continue; // Too small. Windows has written the size it needs.
        }
        if code != 0 {
            break;
        }
        let mut next = head;
        while !next.is_null() {
            let a = unsafe { &*next };
            next = a.Next;
            // 1 is IfOperStatusUp. Loopback has no hardware address.
            if a.OperStatus != 1 || a.PhysicalAddressLength != 6 {
                continue;
            }
            let id = unsafe { std::ffi::CStr::from_ptr(a.AdapterName.cast()) }
                .to_string_lossy()
                .into_owned();
            let name = unsafe {
                let len = (0..256).take_while(|i| *a.FriendlyName.add(*i) != 0).count();
                String::from_utf16_lossy(std::slice::from_raw_parts(a.FriendlyName, len))
            };
            let mut unicast = a.FirstUnicastAddress;
            while !unicast.is_null() {
                let u = unsafe { &*unicast };
                unicast = u.Next;
                if u.Address.lpSockaddr.is_null()
                    || unsafe { (*u.Address.lpSockaddr).sa_family } != AF_INET
                {
                    continue;
                }
                let raw = unsafe { (*u.Address.lpSockaddr.cast::<SOCKADDR_IN>()).sin_addr.S_un.S_addr };
                let address = Ipv4Addr::from(u32::from_be(raw));
                if !address.is_private() {
                    continue;
                }
                found.push(Adapter {
                    id: id.clone(),
                    name: name.clone(),
                    address,
                    broadcast: broadcast_of(address, u.OnLinkPrefixLength),
                    mac: hex(&a.PhysicalAddress[..6]),
                });
                break;
            }
        }
        break;
    }
    found
}

fn broadcast_of(address: Ipv4Addr, prefix: u8) -> Ipv4Addr {
    let host = u32::MAX.checked_shr(prefix as u32).unwrap_or(0);
    Ipv4Addr::from(u32::from(address) | host)
}

async fn configured(store: &db::Store) -> Result<Config> {
    store
        .run(|db| {
            use rusqlite::OptionalExtension;
            let raw: Option<String> = db
                .query_row("SELECT value FROM settings WHERE key='remote'", [], |r| {
                    r.get(0)
                })
                .optional()?;
            Ok(match raw {
                Some(text) => serde_json::from_str(&text)?,
                None => Config::default(),
            })
        })
        .await
}

impl Core {
    fn remote_status(&self, module: &str, listening: Option<&Adapter>, error: Option<&str>) {
        *self.remote.status.lock().unwrap() = json!({
            "listening":listening.map(|a| format!("{}:{PORT}", a.address)), "error":error});
        // Enough for a paired device to wake this PC later, while Core is down.
        let wake = listening.map(|a| json!({"mac":a.mac,"broadcast":a.broadcast}));
        let old = self.snapshot();
        if old["state"]["modules"]["remote"] == module && old["state"]["host"]["wake"] == json!(wake) {
            return;
        }
        self.change("remote.changed", json!(module), |s| {
            s["modules"]["remote"] = json!(module);
            s["host"]["wake"] = json!(wake);
        });
    }
}

/// Follows the chosen adapter, also when the router gives it a new address.
pub async fn serve(core: Core) -> Result<()> {
    loop {
        let config = configured(&core.store).await?;
        if !config.enabled {
            core.remote_status("disabled", None, None);
            core.remote.changed.notified().await;
            continue;
        }
        let find = || {
            adapters()
                .into_iter()
                .find(|a| Some(&a.id) == config.adapter.as_ref())
        };
        let Some(adapter) = find() else {
            core.remote_status("waiting", None, Some("adapter_unavailable"));
            wait(&core).await;
            continue;
        };
        let listener = match tokio::net::TcpListener::bind((adapter.address, PORT)).await {
            Ok(l) => l,
            Err(e) => {
                tracing::warn!(error=%e, "network address unavailable");
                core.remote_status("waiting", None, Some("address_unavailable"));
                wait(&core).await;
                continue;
            }
        };
        core.remote_status("ready", Some(&adapter), None);
        tracing::info!("listening for paired devices");
        let mut connections = tokio::task::JoinSet::new();
        let app = router(core.clone());
        let mut check = tokio::time::interval(Duration::from_secs(10));
        let beacon = tokio::net::UdpSocket::bind((adapter.address, 0)).await.ok();
        if let Some(b) = &beacon {
            let _ = b.set_broadcast(true);
        }
        let here = format!("luma-core 1 {}", core.remote.fingerprint);
        loop {
            tokio::select! {
                accepted=listener.accept()=>{
                    let Ok((stream,peer))=accepted else {
                        tokio::time::sleep(Duration::from_millis(200)).await;
                        continue;
                    };
                    // Unknown callers cannot pile up. A tablet needs two or three.
                    if !local(peer) || connections.len()>=32 {continue;}
                    connections.spawn(connection(core.remote.tls.clone(),app.clone(),stream));
                }
                Some(_)=connections.join_next()=>{}
                _=check.tick()=>{
                    if find().as_ref()!=Some(&adapter) {break;}
                    // A device that knocks again and again would wake a sleeping PC. So it listens for this instead.
                    if let Some(b)=&beacon {let _=b.send_to(here.as_bytes(),(adapter.broadcast,PORT)).await;}
                }
                _=core.remote.changed.notified()=>break,
            }
        }
        // Upgraded event streams have left the connection tasks. They end on this event.
        core.change("remote.stopped", Value::Null, |_| {});
    }
}

async fn wait(core: &Core) {
    tokio::select! {
        _=tokio::time::sleep(Duration::from_secs(10))=>{},
        _=core.remote.changed.notified()=>{},
    }
}

fn local(peer: SocketAddr) -> bool {
    matches!(peer.ip(), IpAddr::V4(ip) if ip.is_private())
}

async fn connection(tls: Arc<rustls::ServerConfig>, app: Router, stream: tokio::net::TcpStream) {
    let _ = stream.set_nodelay(true);
    let Ok(Ok(stream)) =
        tokio::time::timeout(Duration::from_secs(8), TlsAcceptor::from(tls).accept(stream)).await
    else {
        return;
    };
    let service = hyper_util::service::TowerToHyperService::new(app);
    let _ = hyper::server::conn::http1::Builder::new()
        .timer(TokioTimer::new())
        .header_read_timeout(Duration::from_secs(60))
        .max_buf_size(32 * 1024)
        .serve_connection(TokioIo::new(stream), service)
        .with_upgrades()
        .await;
}

fn router(core: Core) -> Router {
    Router::new()
        .route("/v1/pair", post(pair))
        .route("/v1/pair/request", post(request))
        .route("/v1/pair/confirm", post(confirm))
        .route("/v1/pair/result", post(result))
        .route("/v1/pair/cancel", post(cancel))
        .layer(axum::extract::DefaultBodyLimit::max(2048))
        .with_state(core.clone())
        .merge(api::router(core))
        .layer(Extension(Network))
}

fn prove(code: &str, parts: &[&str]) -> Vec<u8> {
    let mut mac = Hmac::<Sha256>::new_from_slice(code.as_bytes()).expect("any key length");
    mac.update(parts.join("\n").as_bytes());
    mac.finalize().into_bytes().to_vec()
}

fn new_code() -> Result<String> {
    let mut bytes = [0u8; 12];
    getrandom::fill(&mut bytes).map_err(|_| anyhow::anyhow!("random source unavailable"))?;
    Ok(bytes
        .iter()
        .map(|b| ALPHABET[(b & 31) as usize] as char)
        .collect())
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Pair {
    name: String,
    nonce: String,
    proof: String,
}

fn fail(code: StatusCode, error: &str) -> Response {
    (code, Json(json!({"status":"failed","error":error}))).into_response()
}

// A right proof uses up the code. So do five wrong ones.
fn claim(slot: &mut Option<Offer>, fingerprint: &str, request: &Pair) -> Option<Offer> {
    let offer = slot.as_mut()?;
    if offer.until <= Instant::now() {
        *slot = None;
        return None;
    }
    let expected = prove(
        &offer.code,
        &["luma-pair-device-v1", fingerprint, &request.nonce, &request.name],
    );
    if unhex(&request.proof).is_some_and(|p| bool::from(p.ct_eq(&expected))) {
        return slot.take();
    }
    offer.attempts += 1;
    if offer.attempts >= ATTEMPTS {
        *slot = None;
    }
    None
}

fn valid(name: &str) -> bool {
    !name.is_empty() && name.trim() == name && name.len() <= 64 && !name.chars().any(char::is_control)
}

fn long(hexadecimal: &str) -> bool {
    unhex(hexadecimal).is_some_and(|n| n.len() == 32)
}

async fn pair(State(core): State<Core>, Json(request): Json<Pair>) -> Response {
    if !valid(&request.name) || !long(&request.nonce) {
        return fail(StatusCode::BAD_REQUEST, "invalid_device");
    }
    let claimed = claim(
        &mut core.remote.offer.lock().unwrap(),
        &core.remote.fingerprint,
        &request,
    );
    let Some(offer) = claimed else {
        return fail(StatusCode::FORBIDDEN, "wrong_or_expired_code");
    };
    let Ok((id, token)) = admit(&core, request.name, &offer.scopes).await else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "cannot_pair");
    };
    let proof = prove(
        &offer.code,
        &["luma-pair-core-v1", &core.remote.fingerprint, &request.nonce, &token],
    );
    Json(json!({"id":id,"token":token,"proof":hex(&proof),"scopes":offer.scopes})).into_response()
}

async fn admit(core: &Core, name: String, scopes: &[String]) -> Result<(String, String)> {
    let (token, random) = (db::secret()?, db::secret()?);
    let id = format!("tablet-{}", &random[..12]);
    let (key, hash) = (id.clone(), db::digest(&token));
    let scopes = serde_json::to_string(scopes)?;
    core.store
        .run(move |db| {
            let tx = db.transaction()?;
            tx.execute("INSERT INTO clients VALUES(?,?,?)", (&key, hash, scopes))?;
            tx.execute("INSERT INTO network_clients VALUES(?,?,?)", (&key, name, now()))?;
            tx.commit()?;
            Ok(())
        })
        .await?;
    core.change("device.paired", json!(id), |_| {});
    Ok((id, token))
}

/// The six digits on both screens.
fn number(fingerprint: &str, name: &str, device: &str, core: &str) -> String {
    let mac = prove(device, &["luma-pair-number-v1", fingerprint, core, name]);
    format!("{:06}", u32::from_be_bytes(mac[..4].try_into().unwrap()) % 1_000_000)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Ask {
    name: String,
    commitment: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Step {
    request: String,
    #[serde(default)]
    nonce: Option<String>,
}

async fn request(State(core): State<Core>, Json(ask): Json<Ask>) -> Response {
    if !valid(&ask.name) || !long(&ask.commitment) {
        return fail(StatusCode::BAD_REQUEST, "invalid_device");
    }
    let (Ok(key), Ok(nonce)) = (db::secret(), db::secret()) else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "rng");
    };
    let mut gate = core.remote.gate.lock().unwrap();
    let at = Instant::now();
    if let Some(seconds) = gate.wait(at) {
        return (StatusCode::TOO_MANY_REQUESTS,
            Json(json!({"status":"failed","error":"ask_later","retry_in":seconds}))).into_response();
    }
    // Also between questions that never got as far as the screen. Trying for equal digits takes far too long.
    gate.next = Some(at + Duration::from_secs(2));
    gate.open = Some(Question {
        key: db::digest(&key),
        name: ask.name,
        commitment: ask.commitment.to_ascii_lowercase(),
        nonce: nonce.clone(),
        shown: false,
        until: at + CONFIRM_TIME,
    });
    Json(json!({"request":key,"nonce":nonce})).into_response()
}

async fn confirm(State(core): State<Core>, Json(step): Json<Step>) -> Response {
    let device = step.nonce.unwrap_or_default();
    let (name, digits) = {
        let mut gate = core.remote.gate.lock().unwrap();
        let at = Instant::now();
        let Some(q) = gate.mine(&step.request, at).filter(|q| !q.shown) else {
            return fail(StatusCode::GONE, "request_expired");
        };
        if !long(&device) || hex(&db::digest(&device)) != q.commitment {
            gate.open = None;
            return fail(StatusCode::BAD_REQUEST, "invalid_device");
        }
        q.shown = true;
        q.until = at + QUESTION_TIME;
        (q.name.clone(), number(&core.remote.fingerprint, &q.name, &device, &q.nonce))
    };
    let shown = question(json!({"op":"pairing.ask","id":label(&step.request),"name":name,
        "number":digits,"seconds":QUESTION_TIME.as_secs()})).await;
    if !shown.is_ok_and(|r| r["accepted"] == true) {
        let mut gate = core.remote.gate.lock().unwrap();
        if gate.mine(&step.request, Instant::now()).is_some() {
            gate.open = None;
        }
        return fail(StatusCode::SERVICE_UNAVAILABLE, "agent_unreachable");
    }
    Json(json!({"expires_in":QUESTION_TIME.as_secs()})).into_response()
}

/// Names the question to Agent. The secret itself stays between Core and the device.
fn label(request: &str) -> String {
    hex(&db::digest(request))[..32].into()
}

async fn question(message: Value) -> Result<Value> {
    tokio::time::timeout(Duration::from_secs(4), agent(message)).await?
}

async fn result(State(core): State<Core>, Json(step): Json<Step>) -> Response {
    let mine = |core: &Core| core.remote.gate.lock().unwrap()
        .mine(&step.request, Instant::now()).filter(|q| q.shown).map(|q| q.name.clone());
    if mine(&core).is_none() {
        return fail(StatusCode::GONE, "request_expired");
    }
    let answer = question(json!({"op":"pairing.answer","id":label(&step.request)})).await;
    match answer.as_ref().ok().and_then(|r| r["answer"].as_str()) {
        Some("allowed") => {}
        Some("waiting") => return Json(json!({"status":"waiting"})).into_response(),
        Some(_) => {
            let mut gate = core.remote.gate.lock().unwrap();
            if gate.mine(&step.request, Instant::now()).is_some() {
                gate.refuse(Instant::now());
            }
            return fail(StatusCode::FORBIDDEN, "declined");
        }
        // Agent may be restarting. The question ends by itself.
        None => return Json(json!({"status":"waiting"})).into_response(),
    }
    // Whoever takes the question gets the only token.
    let taken = {
        let mut gate = core.remote.gate.lock().unwrap();
        gate.mine(&step.request, Instant::now()).is_some().then(|| std::mem::take(&mut *gate)).and_then(|g| g.open)
    };
    let Some(q) = taken else {
        return fail(StatusCode::GONE, "request_expired");
    };
    let scopes = ALLOWED.map(String::from);
    match admit(&core, q.name, &scopes).await {
        Ok((id, token)) => Json(json!({"status":"ok","id":id,"token":token,"scopes":scopes})).into_response(),
        Err(_) => fail(StatusCode::INTERNAL_SERVER_ERROR, "cannot_pair"),
    }
}

async fn cancel(State(core): State<Core>, Json(step): Json<Step>) -> StatusCode {
    {
        let mut gate = core.remote.gate.lock().unwrap();
        if gate.mine(&step.request, Instant::now()).is_none() {
            return StatusCode::NO_CONTENT;
        }
        gate.open = None;
        gate.next = Some(Instant::now() + Duration::from_secs(5));
    }
    let _ = question(json!({"op":"pairing.drop","id":label(&step.request)})).await;
    StatusCode::NO_CONTENT
}

async fn status(State(core): State<Core>) -> Response {
    let config = configured(&core.store).await.unwrap_or_default();
    let devices = core
        .store
        .run(|db| {
            let mut q = db.prepare(
                "SELECT id,name,paired_at,scopes FROM network_clients JOIN clients USING(id) ORDER BY paired_at",
            )?;
            let rows = q
                .query_map([], |r| {
                    Ok(json!({"id":r.get::<_,String>(0)?,"name":r.get::<_,String>(1)?,"paired_at":r.get::<_,i64>(2)?,
                        "scopes":serde_json::from_str::<Value>(&r.get::<_,String>(3)?).unwrap_or_default()}))
                })?
                .collect::<rusqlite::Result<Vec<_>>>()?;
            Ok(rows)
        })
        .await;
    let Ok(devices) = devices else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "storage");
    };
    let status = core.remote.status.lock().unwrap().clone();
    let pairing = core
        .remote
        .offer
        .lock()
        .unwrap()
        .as_ref()
        .is_some_and(|o| o.until > Instant::now());
    Json(json!({"enabled":config.enabled,"adapter":config.adapter,"adapters":adapters(),
        "listening":status["listening"],"error":status["error"],"port":PORT,
        "fingerprint":core.remote.fingerprint,"pairing":pairing,"devices":devices}))
    .into_response()
}

async fn configure(State(core): State<Core>, Json(next): Json<Config>) -> StatusCode {
    if next.enabled && !adapters().iter().any(|a| Some(&a.id) == next.adapter.as_ref()) {
        return StatusCode::BAD_REQUEST;
    }
    let saved = core
        .store
        .run(move |db| {
            db.execute(
                "INSERT OR REPLACE INTO settings VALUES('remote',?)",
                [serde_json::to_string(&next)?],
            )?;
            Ok(())
        })
        .await;
    if saved.is_err() {
        return StatusCode::INTERNAL_SERVER_ERROR;
    }
    *core.remote.offer.lock().unwrap() = None;
    let gate = std::mem::take(&mut *core.remote.gate.lock().unwrap());
    if let Some(q) = gate.open.filter(|q| q.shown) {
        let _ = question(json!({"op":"pairing.drop","id":&hex(&q.key)[..32]})).await;
    }
    core.remote.changed.notify_one();
    StatusCode::NO_CONTENT
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Invite {
    scopes: Vec<String>,
}

async fn invite(State(core): State<Core>, Json(invite): Json<Invite>) -> Response {
    // Power is left out: Agent asks for approval at the PC, so it could not work from afar. Sleep alone can be given.
    if !invite.scopes.iter().any(|s| s == "read")
        || invite.scopes.len() > SCOPES.len()
        || !invite.scopes.iter().all(|s| SCOPES.contains(&s.as_str()))
    {
        return fail(StatusCode::BAD_REQUEST, "invalid_scopes");
    }
    if core.remote.status.lock().unwrap()["listening"].is_null() {
        return fail(StatusCode::CONFLICT, "not_listening");
    }
    let Ok(code) = new_code() else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "rng");
    };
    *core.remote.offer.lock().unwrap() = Some(Offer {
        code: code.clone(),
        scopes: invite.scopes,
        until: Instant::now() + OFFER_TIME,
        attempts: 0,
    });
    let shown = format!("{}-{}-{}", &code[..4], &code[4..8], &code[8..]);
    Json(json!({"code":shown,"expires_in":OFFER_TIME.as_secs()})).into_response()
}

async fn withdraw(State(core): State<Core>) -> StatusCode {
    *core.remote.offer.lock().unwrap() = None;
    StatusCode::NO_CONTENT
}

/// Owner only, see `api::authenticate`.
pub fn routes() -> Router<Core> {
    Router::new()
        .route("/v1/remote", get(status).put(configure))
        .route("/v1/remote/pairing", post(invite).delete(withdraw))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn offer(code: &str) -> Option<Offer> {
        Some(Offer {
            code: code.into(),
            scopes: vec!["read".into()],
            until: Instant::now() + OFFER_TIME,
            attempts: 0,
        })
    }

    fn request(code: &str, fingerprint: &str) -> Pair {
        let proof = prove(code, &["luma-pair-device-v1", fingerprint, "ab", "Tablet"]);
        Pair {
            name: "Tablet".into(),
            nonce: "ab".into(),
            proof: hex(&proof),
        }
    }

    #[test]
    fn a_code_works_once_and_only_for_the_real_certificate() {
        let mut slot = offer("0123456789AB");
        // Someone in the middle shows the tablet another certificate.
        assert!(claim(&mut slot, "real", &request("0123456789AB", "fake")).is_none());
        assert!(claim(&mut slot, "real", &request("0123456789AB", "real")).is_some());
        assert!(claim(&mut slot, "real", &request("0123456789AB", "real")).is_none());
    }

    #[test]
    fn guessing_and_waiting_end_a_code() {
        let mut slot = offer("0123456789AB");
        for _ in 0..ATTEMPTS {
            assert!(claim(&mut slot, "real", &request("BBBBBBBBBBBB", "real")).is_none());
        }
        assert!(slot.is_none());
        let mut slot = offer("0123456789AB");
        slot.as_mut().unwrap().until = Instant::now();
        assert!(claim(&mut slot, "real", &request("0123456789AB", "real")).is_none());
    }

    #[test]
    fn known_proof() {
        // Made with openssl, for clients to check their own code against. See docs/CORE.md.
        assert_eq!(
            hex(&prove("0123456789AB", &["luma-pair-device-v1", "aa", "bb", "Tablet"])),
            "5912fc7c981e714f5ab870570feff60781737d53fe3b963d8e65d218e3b599db"
        );
    }

    #[test]
    fn known_number() {
        assert_eq!(number("aa", "Tablet", "bb", "cc"), "609829");
        assert_ne!(number("ab", "Tablet", "bb", "cc"), number("aa", "Tablet", "bb", "cc"));
    }

    #[test]
    fn questions_come_one_at_a_time_and_less_often_after_a_no() {
        let at = Instant::now();
        let later = |s| at + Duration::from_secs(s);
        let open = |shown, until| Some(Question { key: db::digest("key"), name: "Tablet".into(),
            commitment: String::new(), nonce: String::new(), shown, until });
        let mut gate = Gate { open: open(true, later(90)), ..Default::default() };
        assert!(gate.wait(at).is_some());
        assert!(gate.mine("other", at).is_none() && gate.mine("key", at).is_some());
        // Nobody answered.
        assert!(gate.mine("key", later(90)).is_none());
        assert_eq!(gate.wait(later(90)), Some(31));
        assert_eq!(gate.wait(later(121)), None);
        gate.refuse(later(121));
        assert_eq!(gate.wait(later(121)), Some(61));
        // A device that never got to the screen costs nothing.
        let mut gate = Gate { open: open(false, later(10)), ..Default::default() };
        assert_eq!(gate.wait(later(10)), None);
    }

    #[test]
    fn broadcast_addresses() {
        let ip = |s: &str| s.parse::<Ipv4Addr>().unwrap();
        assert_eq!(broadcast_of(ip("192.168.1.20"), 24), ip("192.168.1.255"));
        assert_eq!(broadcast_of(ip("10.1.2.3"), 20), ip("10.1.15.255"));
        assert_eq!(broadcast_of(ip("10.1.2.3"), 32), ip("10.1.2.3"));
    }

    #[test]
    fn identity_is_kept() -> Result<()> {
        let path = std::env::temp_dir().join(format!("{}.dpapi", db::secret()?));
        let first = Remote::load(path.clone())?.fingerprint;
        assert_eq!(Remote::load(path.clone())?.fingerprint, first);
        std::fs::remove_file(path)?;
        Ok(())
    }
}

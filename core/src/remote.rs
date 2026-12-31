//! Encrypted access for paired devices on the home network. Off until the
//! owner turns it on for one network adapter. The loopback API is unchanged.
//!
//! The certificate is self-signed, so pairing has to prove who is on the other
//! end. Core shows a short-lived code. Both sides send an HMAC keyed with that
//! code over the certificate they see. Somebody in the middle has another
//! certificate and cannot produce either proof. Afterwards the device pins it.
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
const SCOPES: [&str; 7] = ["read", "apps", "media", "lighting", "display", "audio", "scripts"];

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

pub struct Remote {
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
        let mut check = tokio::time::interval(Duration::from_secs(20));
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
                _=check.tick()=>if find().as_ref()!=Some(&adapter) {break;},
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

async fn pair(State(core): State<Core>, Json(request): Json<Pair>) -> Response {
    let name = request.name.trim();
    if name.is_empty()
        || name != request.name
        || name.len() > 64
        || name.chars().any(char::is_control)
        || !unhex(&request.nonce).is_some_and(|n| n.len() == 32)
    {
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
    let (Ok(token), Ok(random)) = (db::secret(), db::secret()) else {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "rng");
    };
    let id = format!("tablet-{}", &random[..12]);
    let (key, hash) = (id.clone(), db::digest(&token));
    let (label, scopes) = (request.name.clone(), serde_json::to_string(&offer.scopes).unwrap());
    let saved = core
        .store
        .run(move |db| {
            let tx = db.transaction()?;
            tx.execute("INSERT INTO clients VALUES(?,?,?)", (&key, hash, scopes))?;
            tx.execute("INSERT INTO network_clients VALUES(?,?,?)", (&key, label, now()))?;
            tx.commit()?;
            Ok(())
        })
        .await;
    if saved.is_err() {
        return fail(StatusCode::INTERNAL_SERVER_ERROR, "cannot_pair");
    }
    core.change("device.paired", json!(id), |_| {});
    let proof = prove(
        &offer.code,
        &["luma-pair-core-v1", &core.remote.fingerprint, &request.nonce, &token],
    );
    Json(json!({"id":id,"token":token,"proof":hex(&proof),"scopes":offer.scopes})).into_response()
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
    core.remote.changed.notify_one();
    StatusCode::NO_CONTENT
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Invite {
    scopes: Vec<String>,
}

async fn invite(State(core): State<Core>, Json(invite): Json<Invite>) -> Response {
    // Power is left out: Agent asks for approval at the PC, so it could not work from afar.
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

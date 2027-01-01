use super::*;
use axum::{
    extract::{
        ws::{Message, WebSocket},
        DefaultBodyLimit, Request, State, WebSocketUpgrade,
    },
    http::StatusCode,
    middleware::{self, Next},
    response::{IntoResponse, Response},
    routing::{delete, get, post},
    Extension, Json, Router,
};
use base64::{engine::general_purpose::STANDARD, Engine};
use serde::Deserialize;
use subtle::ConstantTimeEq;

#[derive(Clone)]
pub struct Client {
    pub id: String,
    scopes: Vec<String>,
    digest: Vec<u8>,
    network: bool,
}

impl Client {
    pub fn owner(&self) -> bool {
        self.id == "$owner"
    }

    fn permits(&self, scope: &str) -> bool {
        self.owner() || self.scopes.iter().any(|s| s == scope)
    }
}

fn reject(code: StatusCode, error: &str) -> Response {
    (code, Json(json!({"status":"failed","error":error}))).into_response()
}

async fn authenticate(State(core): State<Core>, mut req: Request, next: Next) -> Response {
    if req.headers().contains_key("origin") {
        return reject(StatusCode::FORBIDDEN, "browser_origin");
    }
    let Some(token) = req
        .headers()
        .get("authorization")
        .and_then(|h| h.to_str().ok())
        .and_then(|v| v.strip_prefix("Bearer "))
        .filter(|s| s.len() == 64)
    else {
        return reject(StatusCode::UNAUTHORIZED, "unauthorized");
    };
    let hash = db::digest(token);
    // The owner credential never leaves this PC. Local clients do not become
    // network clients either: only pairing makes those.
    let network = req.extensions().get::<remote::Network>().is_some();
    let client = if !network && bool::from(core.owner.ct_eq(&hash)) {
        Client {
            id: "$owner".into(),
            scopes: vec![],
            digest: hash,
            network,
        }
    } else {
        let Ok(client) = core
            .store
            .run(move |db| {
                let (id, scopes): (String, String) = db.query_row(
                    "SELECT id,scopes FROM clients WHERE digest=? AND ?=EXISTS(
                        SELECT 1 FROM network_clients n WHERE n.id=clients.id)",
                    (&hash, network),
                    |r| Ok((r.get(0)?, r.get(1)?)),
                )?;
                Ok(Client {
                    id,
                    digest: hash,
                    network,
                    scopes: serde_json::from_str(&scopes)?,
                })
            })
            .await
        else {
            return reject(StatusCode::UNAUTHORIZED, "unauthorized");
        };
        client
    };
    let asks = matches!((req.method().as_str(), req.uri().path()), ("GET", "/v1/assistant") | ("POST", "/v1/assistant/ask" | "/v1/assistant/run"));
    if asks && !client.owner() {
        // What a device may run is decided in assistant::run.
        if !client.permits("assistant") {
            return reject(StatusCode::FORBIDDEN, "missing_scope");
        }
    } else if req.uri().path().starts_with("/v1/settings") || req.uri().path().starts_with("/v1/devices") || req.uri().path().starts_with("/v1/routines") || req.uri().path().starts_with("/v1/remote") || req.uri().path().starts_with("/v1/server") || req.uri().path().starts_with("/v1/setup") || req.uri().path().starts_with("/v1/assistant") {
        if client.id != "$owner" {
            return reject(StatusCode::FORBIDDEN, "owner_required");
        }
    } else if req.method() == "GET" && !client.permits("read") {
        return reject(StatusCode::FORBIDDEN, "read_required");
    }
    req.extensions_mut().insert(client);
    let mut res = next.run(req).await;
    res.headers_mut()
        .insert("cache-control", "no-store".parse().unwrap());
    res
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Pair {
    id: String,
    scopes: Vec<String>,
}

async fn pair(State(core): State<Core>, Json(pair): Json<Pair>) -> Response {
    if !commands::valid_id(&pair.id)
        || pair.scopes.is_empty()
        || pair.scopes.len() > 8
        || !pair
            .scopes
            .iter()
            .all(|s| matches!(s.as_str(), "read" | "apps" | "media" | "lighting" | "power" | "display" | "audio" | "scripts"))
    {
        return reject(StatusCode::BAD_REQUEST, "invalid_device");
    }
    let Ok(token) = db::secret() else {
        return reject(StatusCode::INTERNAL_SERVER_ERROR, "rng");
    };
    let hash = db::digest(&token);
    let result = core
        .store
        .run(move |db| {
            db.execute(
                "INSERT INTO clients VALUES(?,?,?)",
                (pair.id, hash, serde_json::to_string(&pair.scopes)?),
            )?;
            Ok(())
        })
        .await;
    if result.is_err() {
        return reject(StatusCode::CONFLICT, "cannot_pair");
    }
    Json(json!({"token":token})).into_response()
}

async fn revoke(
    State(core): State<Core>,
    axum::extract::Path(id): axum::extract::Path<String>,
) -> Response {
    if !commands::valid_id(&id) {
        return reject(StatusCode::BAD_REQUEST, "invalid_id");
    }
    if !remove(&core, id).await {
        return reject(StatusCode::NOT_FOUND, "unknown_device");
    }
    StatusCode::NO_CONTENT.into_response()
}

/// A device that is unpaired on its own side cleans up here as well.
async fn leave(State(core): State<Core>, Extension(client): Extension<Client>) -> Response {
    if client.id == "$owner" || !remove(&core, client.id).await {
        return reject(StatusCode::BAD_REQUEST, "invalid_id");
    }
    StatusCode::NO_CONTENT.into_response()
}

/// Access to Luma Server for a tablet, so that it sees something while this PC sleeps.
async fn pass(State(core): State<Core>, Extension(client): Extension<Client>) -> Response {
    if !client.network || !client.permits("read") {
        return reject(StatusCode::FORBIDDEN, "read_required");
    }
    server::pass(&core, &client.id).await
}

async fn remove(core: &Core, key: String) -> bool {
    let id = key.clone();
    let gone = matches!(
        core.store
            .run(move |db| {
                let tx = db.transaction()?;
                tx.execute("DELETE FROM network_clients WHERE id=?", [&key])?;
                let gone = tx.execute("DELETE FROM clients WHERE id=?", [&key])?;
                tx.commit()?;
                Ok(gone)
            })
            .await,
        Ok(1)
    );
    if gone {
        core.change("device.revoked", json!(id), |_| {});
        core.server.send_now(); // It is the server's turn to forget the device.
    }
    gone
}

/// The picture of the program in front or of the running game, for a device to show large.
async fn icon(State(core): State<Core>, axum::extract::Path(name): axum::extract::Path<String>) -> Response {
    let state = core.snapshot()["state"].clone();
    let pid = ["game", "foreground"].iter().find(|k| state[**k] == name.as_str())
        .and_then(|k| state[format!("{k}_pid")].as_u64()).filter(|p| *p > 0);
    let Some(pid) = pid else {
        return reject(StatusCode::NOT_FOUND, "not_running");
    };
    match tokio::time::timeout(Duration::from_secs(5), agent(json!({"op":"app.icon","pid":pid}))).await {
        Ok(Ok(reply)) if reply["png"].is_string() => Json(json!({"name":name,"png":reply["png"]})).into_response(),
        _ => reject(StatusCode::NOT_FOUND, "no_icon"),
    }
}

/// What the desktop looks like, for a device to show while nothing runs. Agent makes the picture, the pipe is too small for it.
async fn wallpaper(State(core): State<Core>) -> Response {
    let Ok(Ok(reply)) = tokio::time::timeout(Duration::from_secs(12), agent(json!({"op":"wallpaper"}))).await else {
        return reject(StatusCode::SERVICE_UNAVAILABLE, "agent_unreachable");
    };
    let file = core.root.join("wallpaper.jpg");
    match (reply["id"].as_str(), tokio::task::spawn_blocking(move || std::fs::read(file)).await) {
        (Some(id), Ok(Ok(data))) => Json(json!({"id":id,"jpg":STANDARD.encode(data)})).into_response(),
        _ => reject(StatusCode::NOT_FOUND, "no_wallpaper"),
    }
}

/// A picture of a Steam game from Steam's own store on this PC. Newer games have none at a known web address.
async fn art(axum::extract::Path((game, kind)): axum::extract::Path<(String, String)>) -> Response {
    match tokio::task::spawn_blocking(move || games::art(&game, &kind)).await {
        Ok(Some(data)) => Json(json!({"jpg":STANDARD.encode(data)})).into_response(),
        _ => reject(StatusCode::NOT_FOUND, "no_picture"),
    }
}

/// What a lamp can show apart from a colour. Asked for once, as the list hardly changes.
async fn effects() -> Response {
    match tokio::time::timeout(Duration::from_secs(5), agent(json!({"op":"lighting.effects"}))).await {
        Ok(Ok(reply)) if reply["effects"].is_array() => Json(reply["effects"].clone()).into_response(),
        _ => reject(StatusCode::SERVICE_UNAVAILABLE, "agent_unreachable"),
    }
}

/// What can be set about the effect a lamp shows now.
async fn effect(axum::extract::Path(id): axum::extract::Path<String>) -> Response {
    if !commands::lamp(&id) {
        return reject(StatusCode::NOT_FOUND, "unknown_light_or_effect");
    }
    match tokio::time::timeout(Duration::from_secs(5), agent(json!({"op":"lighting.effect","id":id}))).await {
        Ok(Ok(reply)) if reply["settings"].is_array() => Json(reply).into_response(),
        Ok(Ok(reply)) if reply["error"] == "unknown_light_or_effect" => reject(StatusCode::NOT_FOUND, "unknown_light_or_effect"),
        _ => reject(StatusCode::SERVICE_UNAVAILABLE, "agent_unreachable"),
    }
}

async fn command(
    State(core): State<Core>,
    Extension(client): Extension<Client>,
    Json(mut cmd): Json<commands::Command>,
) -> Response {
    // Sleep loses nothing, so it can be given on its own. Everybody else is asked about at the PC.
    cmd.approved = cmd.op == commands::Op::Sleep && client.scopes.iter().any(|s| s == "sleep");
    if !cmd.approved && !client.permits(cmd.op.info().1) {
        return reject(StatusCode::FORBIDDEN, "missing_scope");
    }
    if !cmd.valid() {
        return reject(
            StatusCode::BAD_REQUEST,
            "invalid_parameters_or_confirmation",
        );
    }
    if cmd.op == commands::Op::Sleep {
        // The last chance to say what this PC looked like. It does not keep it awake for long.
        let _ = tokio::time::timeout(Duration::from_millis(1500), server::say_goodbye(&core)).await;
    }
    Json(commands::execute(&core, cmd, true).await).into_response()
}

async fn stream(
    State(core): State<Core>,
    Extension(client): Extension<Client>,
    ws: WebSocketUpgrade,
) -> Response {
    ws.max_message_size(1024)
        .max_frame_size(1024)
        .on_upgrade(move |socket| subscribe(core, client, socket))
}

struct Connected(Core, String);
impl Drop for Connected {
    fn drop(&mut self) {
        self.0.change("client.disconnected", json!(self.1), |s| {
            if let Some(list) = s["clients"].as_array_mut() {
                if let Some(i) = list.iter().position(|v| v == &self.1) {
                    list.remove(i);
                }
            }
        });
    }
}

async fn subscribe(core: Core, client: Client, mut socket: WebSocket) {
    // Subscribe before checking the credential again. A revocation racing
    // the HTTP upgrade must either fail this check or arrive as an event.
    let mut rx = core.events.subscribe();
    if client.id != "$owner" {
        let hash = client.digest.clone();
        let valid = core.store.run(move |db| {
            Ok(db.query_row("SELECT EXISTS(SELECT 1 FROM clients WHERE digest=?)", [hash], |r| r.get::<_,bool>(0))?)
        }).await;
        if !matches!(valid, Ok(true)) { return; }
    }
    core.change("client.connected", json!(client.id), |s| {
        s["clients"].as_array_mut().unwrap().push(json!(client.id))
    });
    core.wake.0.notify_one();
    core.wake.1.notify_one();
    let _guard = Connected(core.clone(), client.id.clone());
    let mut message = core.snapshot();
    let mut revision = message["revision"].as_u64().unwrap();
    loop {
        if !matches!(
            tokio::time::timeout(
                Duration::from_secs(5),
                socket.send(Message::Text(message.to_string().into()))
            )
            .await,
            Ok(Ok(()))
        ) {
            break;
        }
        message = loop {
            tokio::select! {
                input=socket.recv()=>match input {
                    Some(Ok(Message::Ping(_)|Message::Pong(_)))=>continue,
                    _=>return,
                },
                event=rx.recv()=>match event {
                    Ok(e)=>{
                        if e["event"]=="device.revoked" && e["data"]==client.id {return;}
                        if client.network && e["event"]=="remote.stopped" {return;}
                        let next=e["revision"].as_u64().unwrap();
                        if next<=revision {continue;}
                        revision=next;
                        break e;
                    }
                    Err(broadcast::error::RecvError::Lagged(_))=>{
                        if client.id!="$owner" {return;}
                        let snapshot=core.snapshot();
                        revision=snapshot["revision"].as_u64().unwrap();
                        break snapshot;
                    }
                    Err(_)=>return,
                }
            }
        };
    }
}

pub fn router(core: Core) -> Router {
    Router::new()
        .route("/v1/state",get(|State(c):State<Core>|async move{Json(c.snapshot())}))
        .route("/v1/modules",get(|State(c):State<Core>|async move{Json(c.snapshot()["state"]["modules"].clone())}))
        .route("/v1/commands",get(||async{Json(commands::catalog())}).post(command))
        .route("/v1/devices",post(pair))
        .route("/v1/devices/{id}",delete(revoke))
        .route("/v1/self",delete(leave))
        .route("/v1/pass",post(pass))
        .route("/v1/icon/{name}",get(icon))
        .route("/v1/wallpaper",get(wallpaper))
        .route("/v1/art/{game}/{kind}",get(art))
        .route("/v1/lights/effects",get(effects))
        .route("/v1/lights/{id}/effect",get(effect))
        .route("/v1/events",get(stream))
        .route("/v1/games",get(||async{
            tokio::task::spawn_blocking(games::list).await.map(Json).map_err(|_|StatusCode::INTERNAL_SERVER_ERROR)
        }))
        .route("/v1/scripts",get(|State(c):State<Core>|async move{
            scripts::list(&c).map(Json).map_err(|_|StatusCode::INTERNAL_SERVER_ERROR)
        }))
        .merge(activity::routes())
        .merge(settings::routes())
        .merge(setup::routes())
        .merge(journal::routes())
        .merge(remote::routes())
        .merge(server::routes())
        .merge(automation::routes())
        .merge(assistant::routes())
        .layer(DefaultBodyLimit::max(16384))
        .layer(middleware::from_fn_with_state(core.clone(),authenticate))
        .with_state(core)
}

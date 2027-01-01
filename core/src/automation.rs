use super::*;
use axum::{
    extract::{Path, State},
    http::StatusCode,
    routing::{delete, get, post},
    Json, Router,
};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;

pub type Jobs = Arc<Mutex<HashMap<String, Arc<Notify>>>>;

#[derive(Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Routine {
    id: String,
    trigger: String,
    #[serde(default)]
    game: Option<String>,
    #[serde(default)]
    scene: Option<String>,
    #[serde(default)]
    profile: Option<String>,
    /// What people call it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    name: Option<String>,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    off: bool,
    /// For the trigger "time", as 18:30.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    time: Option<String>,
    /// Only on these days, 1 for Monday.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    days: Vec<u8>,
    /// Only between these times, also over midnight.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    from: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    to: Option<String>,
    /// With game.started: put back what the steps changed once the game is over.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    back: bool,
    steps: Vec<commands::Command>,
}

/// The game that began or ended. id is the one from the list of games, if it is in there.
#[derive(Clone)]
struct Game {
    name: String,
    id: Value,
}

fn minutes(time: &str) -> Option<u16> {
    let (h, m) = time.split_once(':').filter(|(h, m)| h.len() == 2 && m.len() == 2)?;
    let (h, m): (u16, u16) = (h.parse().ok()?, m.parse().ok()?);
    (h < 24 && m < 60).then_some(h * 60 + m)
}

impl Routine {
    fn valid(&self) -> bool {
        commands::valid_id(&self.id)
            && matches!(
                self.trigger.as_str(),
                "manual" | "game.started" | "game.ended" | "system.resume" | "time" | "unusual"
            )
            // One without steps does nothing yet.
            && self.steps.len() <= 16
            && self.name.as_ref().is_none_or(|n| !n.is_empty() && n.len() <= 128 && !n.chars().any(char::is_control))
            && self.time.is_some() == (self.trigger == "time")
            && self.from.is_some() == self.to.is_some()
            && [&self.time, &self.from, &self.to].into_iter().flatten().all(|t| minutes(t).is_some())
            && self.days.len() <= 7 && self.days.iter().all(|d| (1..=7).contains(d))
            && (!self.back || self.trigger == "game.started")
            && self.game.as_ref().is_none_or(|s| s.len() <= 128)
            && self.profile.as_deref().is_none_or(commands::valid_profile)
            && self.scene.as_deref().is_none_or(commands::valid_id)
            && self
                .steps
                .iter()
                .all(|c| c.valid() && !c.op.info().3 && !matches!(c.op, commands::Op::Settings | commands::Op::Light) && c.op.info().1 != "owner")
    }

    fn wants(&self, game: Option<&Game>) -> bool {
        self.game.as_ref().is_none_or(|want| game.is_some_and(|g| g.name.eq_ignore_ascii_case(want) || g.id == **want))
    }

    /// Day and time. After midnight a window still belongs to the day on which it is.
    fn fits(&self, (minute, day): (u16, u8)) -> bool {
        let within = match (self.from.as_deref().and_then(minutes), self.to.as_deref().and_then(minutes)) {
            (Some(from), Some(to)) if from <= to => (from..to).contains(&minute),
            (Some(from), Some(to)) => minute >= from || minute < to,
            _ => true,
        };
        within && (self.days.is_empty() || self.days.contains(&day))
    }
}

async fn list(core: &Core) -> Result<Vec<Routine>> {
    core.store
        .run(|db| {
            let mut q = db.prepare("SELECT spec FROM routines ORDER BY id LIMIT 128")?;
            let specs = q
                .query_map([], |r| r.get::<_, String>(0))?
                .collect::<rusqlite::Result<Vec<_>>>()?;
            specs
                .into_iter()
                .map(|s| Ok(serde_json::from_str(&s)?))
                .collect()
        })
        .await
}

/// For a copy of the setup.
pub async fn specs(store: &db::Store) -> Result<Vec<Value>> {
    store.run(|db| {
        let mut q = db.prepare("SELECT spec FROM routines ORDER BY id LIMIT 128")?;
        let specs = q.query_map([], |r| r.get::<_, String>(0))?.collect::<rusqlite::Result<Vec<_>>>()?;
        Ok(specs.iter().filter_map(|s| serde_json::from_str(s).ok()).collect())
    }).await
}

/// Those of a copy in place of the ones there are. What is not valid here is left out.
pub async fn replace(store: &db::Store, specs: &Value) -> Result<()> {
    let Some(specs) = specs.as_array() else { return Ok(()) };
    let good: Vec<Routine> = specs.iter().filter_map(|s| serde_json::from_value(s.clone()).ok()).filter(Routine::valid).take(128).collect();
    store.run(move |db| {
        let tx = db.transaction()?;
        tx.execute("DELETE FROM routines", [])?;
        for r in good { tx.execute("INSERT OR REPLACE INTO routines VALUES(?,?)", (&r.id, serde_json::to_string(&r)?))?; }
        Ok(tx.commit()?)
    }).await
}

async fn save(State(c): State<Core>, Json(r): Json<Routine>) -> StatusCode {
    if !r.valid() {
        return StatusCode::BAD_REQUEST;
    }
    match c
        .store
        .run(move |db| {
            let spec = serde_json::to_string(&r)?;
            ensure!(
                db.execute(
                    "INSERT OR REPLACE INTO routines SELECT ?1,?2 WHERE
            (SELECT count(*) FROM routines)<128 OR EXISTS(SELECT 1 FROM routines WHERE id=?1)",
                    (r.id, spec)
                )? == 1
            );
            Ok(())
        })
        .await
    {
        Ok(_) => StatusCode::NO_CONTENT,
        Err(_) => StatusCode::CONFLICT,
    }
}

fn launch(core: Core, r: Routine, game: Option<Game>) -> StatusCode {
    let snapshot = core.snapshot();
    let state = &snapshot["state"];
    let game = game.or_else(|| state["game"].as_str().map(|name| Game { name: name.into(), id: state["playing"]["id"].clone() }));
    if !r.valid()
        || state["quality"] != "confirmed"
        || state["settings"]["automation"]!=true
        || r.profile.as_ref().is_some_and(|p|state["display"]["quality"]!="confirmed" || state["display"]["active"]!=*p || now()-state["outputs_at"].as_i64().unwrap_or(0)>125000)
        || !r.wants(game.as_ref())
        || r.scene.as_ref().is_some_and(|s| {
            state["lighting"]["scene"] != *s || state["lighting"]["dirty"] != false
        })
    {
        return StatusCode::PRECONDITION_FAILED;
    }
    let cancel = Arc::new(Notify::new());
    {
        let mut jobs = core.jobs.lock().unwrap();
        if jobs.contains_key(&r.id) {
            return StatusCode::CONFLICT;
        }
        jobs.insert(r.id.clone(), cancel.clone());
    }
    tokio::spawn(async move {
        let mut status = "completed";
        let mut pairs = vec![];
        for step in r.steps {
            if core.snapshot()["state"]["settings"]["automation"]!=true { status="cancelled";break; }
            if r.back && step.op == commands::Op::Volume { hardware::listen_again(&core).await }
            let back = if r.back { undo(&core.snapshot()["state"], &step) } else { None };
            // Before the step, so that nothing is lost if Core ends during it.
            if let (Some(back), Some(game)) = (back, &game) {
                pairs.push((step.clone(), back));
                keep(&core, &r.id, &game.name, &pairs).await;
            }
            // Cancellation never attempts to undo or replay a dispatched operation.
            let result = tokio::select! {
                biased;
                _=cancel.notified()=>{status="cancelled";break;},
                _=tokio::task::yield_now()=>commands::execute(&core,step,false).await,
            };
            if result["status"] != "ok" {
                status = "failed";
                break;
            }
        }
        core.jobs.lock().unwrap().remove(&r.id);
        core.change(
            "routine.finished",
            json!({"id":r.id,"status":status}),
            |_| {},
        );
        let _ = core
            .store
            .run(move |db| {
                db.execute(
                    "INSERT INTO executions VALUES(?,?,?)",
                    (now(), r.id, status),
                )?;
                db.execute(
                    "DELETE FROM executions WHERE rowid <= (SELECT max(rowid)-500 FROM executions)",
                    [],
                )?;
                Ok(())
            })
            .await;
    });
    StatusCode::ACCEPTED
}

/// What a step is about to change, as the command that brings it back and the place in the state to watch.
/// Nothing for steps that leave nothing behind, and where it is not known how things are now.
fn undo(state: &Value, step: &commands::Command) -> Option<commands::Command> {
    use commands::Op;
    let text = |v: &Value| v.as_str().map(str::to_owned);
    let mut back = commands::Command { op: step.op, id: None, audio_id: None, value: None, places: None, light: None, confirm: false, approved: false };
    match step.op {
        Op::Display => back.id = Some(text(&state["display"]["active"])?),
        Op::Audio => back.id = Some(text(&state["audio"]["defaults"]["multimedia"])?),
        Op::Scene if state["lighting"]["dirty"] == false => back.id = Some(text(&state["lighting"]["scene"])?),
        Op::Volume => back.value = Some(state["volume"]["level"].as_f64()?.round().clamp(0., 100.) as u8),
        _ => return None,
    }
    (back.valid() && !holds(state, step)).then_some(back)
}

/// Whether things are as this command left them. Whoever changed something during the game keeps it.
fn holds(state: &Value, step: &commands::Command) -> bool {
    use commands::Op;
    match step.op {
        Op::Display => state["display"]["active"].as_str() == step.id.as_deref(),
        Op::Audio => state["audio"]["defaults"]["multimedia"].as_str() == step.id.as_deref(),
        Op::Scene => state["lighting"]["scene"].as_str() == step.id.as_deref() && state["lighting"]["dirty"] == false,
        Op::Volume => state["volume"]["level"].as_f64().is_some_and(|v| (v - step.value.unwrap_or(0) as f64).abs() < 1.5),
        _ => false,
    }
}

/// Kept in the database, so that a restart of the PC during a game does not leave its settings behind.
async fn keep(core: &Core, routine: &str, game: &str, pairs: &[(commands::Command, commands::Command)]) {
    let (routine, game, pairs) = (routine.to_owned(), game.to_owned(), serde_json::to_string(pairs).unwrap_or_default());
    let saved = core.store.run(move |db| Ok(db.execute("INSERT OR REPLACE INTO put_back VALUES(?,?,?)", [routine, game, pairs])?)).await;
    if let Err(e) = saved { tracing::warn!(error=%e, "what to put back is not saved") }
}

/// Puts back what rules changed for games that no longer run.
async fn put_back(core: &Core) -> Result<()> {
    let playing = core.snapshot()["state"]["game"].as_str().unwrap_or("").to_owned();
    let all: Vec<(String, String)> = core.store.run(move |db| {
        let mut q = db.prepare("SELECT routine,pairs FROM put_back WHERE game<>?")?;
        let rows = q.query_map([playing], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
        Ok(rows)
    }).await?;
    for (routine, pairs) in all {
        // A game that closed at once: its rule may still be at work.
        for _ in 0..240 {
            if !core.jobs.lock().unwrap().contains_key(&routine) { break }
            tokio::time::sleep(Duration::from_millis(500)).await;
        }
        let pairs: Vec<(commands::Command, commands::Command)> = serde_json::from_str(&pairs).unwrap_or_default();
        for (step, back) in pairs.into_iter().rev() {
            if step.op == commands::Op::Volume { hardware::listen_again(core).await }
            if holds(&core.snapshot()["state"], &step) {
                let done = commands::execute(core, back, false).await;
                if done["status"] != "ok" { tracing::warn!(%done, "not put back") }
            }
        }
        core.store.run(move |db| Ok(db.execute("DELETE FROM put_back WHERE routine=?", [routine])?)).await?;
    }
    Ok(())
}

/// Minutes since midnight and the day of the week, 1 for Monday, by the clock of this PC.
async fn clock(core: &Core) -> Result<(u16, u8)> {
    core.store.run(|db| Ok(db.query_row("SELECT strftime('%H','now','localtime')*60+strftime('%M','now','localtime'), strftime('%u','now','localtime')+0",
        [], |r| Ok((r.get(0)?, r.get(1)?)))?)).await
}

/// One thing at a time and in order: when one game follows another, the first one's settings are gone before the second one's come.
async fn work(core: Core, mut inbox: tokio::sync::mpsc::Receiver<(String, Value)>) {
    let mut last = HashMap::new();
    let mut ids: HashMap<String, Value> = HashMap::new();
    let mut before = None;
    let mut tidy = true;
    let mut tick = tokio::time::interval(Duration::from_secs(15));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    loop {
        let (trigger, data) = tokio::select! {
            next = inbox.recv() => match next { Some(next) => next, None => return },
            _ = tick.tick() => {
                let known = core.snapshot()["state"]["quality"] == "confirmed";
                // Left over from before the last restart.
                if tidy && known {
                    tidy = false;
                    if let Err(e) = put_back(&core).await { tracing::warn!(error=%e, "nothing put back") }
                }
                match clock(&core).await {
                    // The minute in which Core starts is not repeated.
                    Ok(at) if before.replace(at).is_some_and(|b| b != at) => ("time".to_owned(), Value::Null),
                    _ => continue,
                }
            }
        };
        let mut game = data.as_str().map(|name| Game { name: name.into(), id: Value::Null });
        if let (Some(game), true) = (&mut game, trigger.starts_with("game.")) {
            if trigger == "game.started" { ids.insert(game.name.clone(), core.snapshot()["state"]["playing"]["id"].clone()); }
            game.id = ids.get(&game.name).cloned().unwrap_or_default();
            if let Err(e) = put_back(&core).await { tracing::warn!(error=%e, "nothing put back") }
        }
        let (Ok(routines), Ok(at)) = (list(&core).await, clock(&core).await) else { continue };
        for r in routines.into_iter().filter(|r| r.trigger == trigger && !r.off && (trigger != "time" || r.time.as_deref().and_then(minutes) == Some(at.0))) {
            let began = now();
            if began - last.get(&r.id).copied().unwrap_or(0) < 30000 { continue }
            if !r.fits(at) || launch(core.clone(), r.clone(), game.clone()) != StatusCode::ACCEPTED { continue }
            last.insert(r.id, began);
        }
    }
}

pub async fn listen(core: Core) -> Result<()> {
    let mut rx = core.events.subscribe();
    let (tell, inbox) = tokio::sync::mpsc::channel(64);
    let mut worker = tokio::task::JoinSet::new();
    worker.spawn(work(core, inbox));
    loop {
        let frame = match rx.recv().await {
            Ok(f) => f,
            Err(broadcast::error::RecvError::Lagged(_)) => continue,
            Err(_) => return Ok(()),
        };
        let trigger = match frame["event"].as_str().unwrap_or("") {
            "activity.unusual" => "unusual",
            known @ ("game.started" | "game.ended" | "system.resume") => known,
            _ => continue,
        };
        ensure!(tell.try_send((trigger.to_owned(), frame["data"].clone())).is_ok(), "rules are stuck");
    }
}

pub fn routes() -> Router<Core> {
    Router::new()
        .route(
            "/v1/routines",
            get(|State(c): State<Core>| async move {
                list(&c)
                    .await
                    .map(Json)
                    .map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
            })
            .post(save),
        )
        .route(
            "/v1/routines/history",
            get(|State(c): State<Core>| async move {
                c.store
                    .run(|db| {
                        let mut q = db.prepare("SELECT at,routine,status FROM executions ORDER BY rowid DESC LIMIT 100")?;
                        let rows = q
                            .query_map([], |r| Ok(json!({"at":r.get::<_,i64>(0)?,"id":r.get::<_,String>(1)?,"status":r.get::<_,String>(2)?})))?
                            .collect::<rusqlite::Result<Vec<_>>>()?;
                        Ok(rows)
                    })
                    .await
                    .map(Json)
                    .map_err(|_| StatusCode::INTERNAL_SERVER_ERROR)
            }),
        )
        .route(
            "/v1/routines/{id}",
            delete(|State(c): State<Core>, Path(id): Path<String>| async move {
                match c
                    .store
                    .run(move |db| Ok(db.execute("DELETE FROM routines WHERE id=?", [id])?))
                    .await
                {
                    Ok(1) => StatusCode::NO_CONTENT,
                    _ => StatusCode::NOT_FOUND,
                }
            }),
        )
        .route(
            "/v1/routines/{id}/run",
            post(|State(c): State<Core>, Path(id): Path<String>| async move {
                match list(&c)
                    .await
                    .unwrap_or_default()
                    .into_iter()
                    .find(|r| r.id == id)
                {
                    Some(r) => launch(c, r, None),
                    None => StatusCode::NOT_FOUND,
                }
            }),
        )
        .route(
            "/v1/routines/{id}/cancel",
            post(|State(c): State<Core>, Path(id): Path<String>| async move {
                if let Some(cancel) = c.jobs.lock().unwrap().get(&id) {
                    cancel.notify_one();
                    StatusCode::ACCEPTED
                } else {
                    StatusCode::NOT_FOUND
                }
            }),
        )
}

#[test]
fn rules_of_a_game() {
    let rule = |v: Value| serde_json::from_value::<Routine>(v).ok().filter(Routine::valid);
    let steps = json!([{"op":"display.apply","id":"TV"},{"op":"volume.set","value":40}]);
    let game = rule(json!({"id":"a","trigger":"game.started","game":"steam-620","back":true,"steps":steps})).unwrap();
    assert!(serde_json::to_value(&game).unwrap().get("off").is_none());
    let named = |name: &str, id: Value| Game { name: name.into(), id };
    assert!(game.wants(Some(&named("portal2.exe", json!("steam-620")))) && !game.wants(Some(&named("other.exe", Value::Null))) && !game.wants(None));
    assert!(rule(json!({"id":"a","trigger":"time","steps":steps})).is_none() && rule(json!({"id":"a","trigger":"time","time":"25:00","steps":steps})).is_none());
    assert!(rule(json!({"id":"a","trigger":"manual","back":true,"steps":steps})).is_none());
    let night = rule(json!({"id":"a","trigger":"time","time":"23:30","from":"22:00","to":"07:00","days":[6,7],"steps":[]})).unwrap();
    assert!(night.fits((23 * 60, 6)) && night.fits((60, 7)) && !night.fits((12 * 60, 6)) && !night.fits((23 * 60, 1)));
}

#[test]
fn only_what_the_rule_left_is_put_back() {
    let step = |v: Value| serde_json::from_value::<commands::Command>(v).unwrap();
    let state = json!({"display":{"active":"Desk"},"volume":{"level":25},"lighting":{"scene":"abc","dirty":true},"audio":{"defaults":{"multimedia":null}}});
    let back = undo(&state, &step(json!({"op":"display.apply","id":"TV"}))).unwrap();
    assert_eq!(back.id.as_deref(), Some("Desk"));
    assert_eq!(undo(&state, &step(json!({"op":"volume.set","value":40}))).unwrap().value, Some(25));
    // It is like that already, it is not known, or nothing stays behind.
    for v in [json!({"op":"display.apply","id":"Desk"}), json!({"op":"audio.select","id":"x"}), json!({"op":"lighting.apply","id":"d"}), json!({"op":"app.launch","id":"d"})] {
        assert!(undo(&state, &step(v)).is_none());
    }
    assert!(holds(&json!({"display":{"active":"TV"}}), &step(json!({"op":"display.apply","id":"TV"}))) && !holds(&state, &step(json!({"op":"display.apply","id":"TV"}))));
}

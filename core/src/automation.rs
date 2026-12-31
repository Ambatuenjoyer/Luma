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
    steps: Vec<commands::Command>,
}

impl Routine {
    fn valid(&self) -> bool {
        commands::valid_id(&self.id)
            && matches!(
                self.trigger.as_str(),
                "manual" | "game.started" | "game.ended" | "system.resume"
            )
            && (1..=16).contains(&self.steps.len())
            && self.game.as_ref().is_none_or(|s| s.len() <= 128)
            && self.profile.as_deref().is_none_or(commands::valid_profile)
            && self.scene.as_deref().is_none_or(commands::valid_id)
            && self
                .steps
                .iter()
                .all(|c| c.valid() && !c.op.info().3 && c.op != commands::Op::Settings && c.op.info().1 != "owner")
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

fn launch(core: Core, r: Routine) -> StatusCode {
    let snapshot = core.snapshot();
    let state = &snapshot["state"];
    if !r.valid()
        || state["quality"] != "confirmed"
        || state["settings"]["automation"]!=true
        || r.profile.as_ref().is_some_and(|p|state["display"]["quality"]!="confirmed" || state["display"]["active"]!=*p || now()-state["outputs_at"].as_i64().unwrap_or(0)>125000)
        || r.game.as_ref().is_some_and(|g| state["game"] != *g)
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
        for step in r.steps {
            if core.snapshot()["state"]["settings"]["automation"]!=true { status="cancelled";break; }
            // Cancellation never attempts to undo or replay a dispatched operation.
            let result = tokio::select! {
                biased;
                _=cancel.notified()=>{status="cancelled";break;},
                _=tokio::task::yield_now()=>commands::execute(&core,step).await,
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

pub async fn listen(core: Core) -> Result<()> {
    let mut rx = core.events.subscribe();
    {
        let mut last = HashMap::new();
        loop {
            let frame = match rx.recv().await {
                Ok(f) => f,
                Err(broadcast::error::RecvError::Lagged(_)) => continue,
                Err(_) => return Ok(()),
            };
            let trigger = frame["event"].as_str().unwrap_or("");
            if !matches!(trigger, "game.started" | "game.ended" | "system.resume") {
                continue;
            }
            if let Ok(routines) = list(&core).await {
                for r in routines.into_iter().filter(|r| r.trigger == trigger) {
                    let at = now();
                    if at - last.get(&r.id).copied().unwrap_or(0) < 30000 {
                        continue;
                    }
                    last.insert(r.id.clone(), at);
                    launch(core.clone(), r);
                }
            }
        }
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
                    Some(r) => launch(c, r),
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

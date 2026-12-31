use super::*;
use axum::{extract::State, http::StatusCode, routing::get, Json, Router};
use serde::{Deserialize,Serialize};

#[derive(Serialize,Deserialize,Clone,Debug)]
#[serde(deny_unknown_fields)]
pub struct Settings {
    pub keep_profile: bool,
    pub profile_hotkeys: bool,
    pub automation: bool,
    pub output_interval_secs: u64,
}

impl Default for Settings {
    fn default() -> Self {
        Self {keep_profile:true,profile_hotkeys:true,automation:true,output_interval_secs:15}
    }
}

impl Settings {
    fn valid(&self)->bool { (5..=120).contains(&self.output_interval_secs) }
}

pub async fn load(store:&db::Store)->Result<Settings> {
    store.run(|db|{
        use rusqlite::OptionalExtension;
        let raw:Option<String>=db.query_row("SELECT value FROM settings WHERE key='modules'",[],|r|r.get(0)).optional()?;
        match raw {
            None=>Ok(Settings::default()),
            Some(text)=> {
                let settings:Settings=serde_json::from_str(&text)?;
                ensure!(settings.valid(),"invalid module settings");
                Ok(settings)
            }
        }
    }).await
}

async fn update(State(core):State<Core>,Json(next):Json<Settings>)->StatusCode {
    if !next.valid() {return StatusCode::BAD_REQUEST;}
    if put(&core,next).await.is_ok() {StatusCode::NO_CONTENT} else {StatusCode::INTERNAL_SERVER_ERROR}
}

pub async fn put(core:&Core,next:Settings)->Result<()> {
    ensure!(next.valid(),"invalid module settings");
    let c=core.clone();
    core.store.run(move |db|{
        let _lock=c.settings_write.lock().unwrap();
        db.execute("INSERT OR REPLACE INTO settings VALUES('modules',?)",[serde_json::to_string(&next)?])?;
        c.change("settings.changed",json!(next),|s|{
            s["settings"]=json!(next);
            s["modules"]["automation"]=json!(if next.automation {"ready"} else {"disabled"});
        });
        c.output_refresh.notify_one();
        c.refresh.notify_one();
        Ok(())
    }).await
}

pub fn routes()->Router<Core>{
    Router::new().route("/v1/settings",get(|State(c):State<Core>|async move{
        Json(c.snapshot()["state"]["settings"].clone())
    }).put(update))
}

#[test]
fn settings_are_bounded_and_closed() {
    let mut config=Settings::default();
    assert!(config.valid());
    config.output_interval_secs=0;
    assert!(!config.valid());
    assert!(serde_json::from_value::<Settings>(json!({"host":"0.0.0.0"})).is_err());
}

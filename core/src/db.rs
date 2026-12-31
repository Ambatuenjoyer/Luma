use anyhow::{ensure, Result};
use rusqlite::{params, Connection};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::path::PathBuf;
use windows_sys::Win32::{
    Foundation::LocalFree,
    Security::Cryptography::{
        CryptProtectData, CryptUnprotectData, CRYPTPROTECT_UI_FORBIDDEN, CRYPT_INTEGER_BLOB,
    },
};

#[derive(Clone)]
pub struct Store(pub PathBuf);

impl Store {
    pub fn init(&self) -> Result<()> {
        let db = Connection::open(&self.0)?;
        db.execute_batch("
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS clients(id TEXT PRIMARY KEY, digest BLOB UNIQUE, scopes TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS network_clients(id TEXT PRIMARY KEY, name TEXT NOT NULL, paired_at INTEGER NOT NULL);
            CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS sessions(kind TEXT, name TEXT, pid INTEGER, start INTEGER, end INTEGER);
            CREATE TABLE IF NOT EXISTS samples(at INTEGER, name TEXT, cpu REAL, bytes INTEGER);
            CREATE INDEX IF NOT EXISTS by_sample ON samples(at);
            CREATE TABLE IF NOT EXISTS routines(id TEXT PRIMARY KEY, spec TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS executions(at INTEGER, routine TEXT, status TEXT);
            DELETE FROM samples WHERE at < (unixepoch()-604800)*1000;
            DELETE FROM sessions WHERE end < (unixepoch()-7776000)*1000;
        ")?;
        Ok(())
    }

    pub async fn run<T: Send + 'static>(
        &self,
        work: impl FnOnce(&mut Connection) -> Result<T> + Send + 'static,
    ) -> Result<T> {
        let path = self.0.clone();
        tokio::task::spawn_blocking(move || work(&mut Connection::open(path)?)).await?
    }

    pub async fn history(&self) -> Result<Value> {
        self.run(|db| {
            let mut query = db.prepare("SELECT kind,name,pid,start,end FROM sessions ORDER BY rowid DESC LIMIT 100")?;
            let rows = query.query_map([], |r| Ok(json!({
                "kind":r.get::<_,String>(0)?, "name":r.get::<_,String>(1)?, "pid":r.get::<_,i64>(2)?,
                "start":r.get::<_,i64>(3)?, "end":r.get::<_,i64>(4)?
            })))?.collect::<rusqlite::Result<Vec<_>>>()?;
            let mut samples = db.prepare("SELECT at,name,cpu,bytes FROM samples ORDER BY at DESC LIMIT 100")?;
            let recent = samples.query_map([], |r| Ok(json!({"at":r.get::<_,i64>(0)?, "name":r.get::<_,String>(1)?,
                "cpu":r.get::<_,Option<f64>>(2)?, "bytes":r.get::<_,i64>(3)?})))?.collect::<rusqlite::Result<Vec<_>>>()?;
            Ok(json!({"sessions":rows,"samples":recent}))
        }).await
    }
}

// One transaction for a whole Agent batch, including the replay cursor.
// No process handles, window titles, executable paths or raw API tokens on disk.
pub fn record(db: &mut Connection, activity: Value, mut cursor: Value, now: i64) -> Result<Value> {
    let tx = db.transaction()?;
    let same = cursor["epoch"] == activity["epoch"];
    let gap =
        !same || cursor["sequence"].as_i64().unwrap_or(0) < activity["first"].as_i64().unwrap_or(0);
    if gap {
        cursor = json!({});
    }
    for event in activity["records"].as_array().into_iter().flatten() {
        let at = event["at"].as_i64().unwrap_or(now);
        let name = event["name"].as_str();
        match event["kind"].as_str().unwrap_or("") {
            "sample" => {
                tx.execute(
                    "INSERT INTO samples VALUES(?,?,?,?)",
                    params![at, name, event["cpu"].as_f64(), event["bytes"].as_i64()],
                )?;
            }
            kind @ ("foreground" | "game") => {
                if let Some(row) = cursor[kind].as_i64() {
                    tx.execute(
                        "UPDATE sessions SET end=max(start,?) WHERE rowid=?",
                        (at, row),
                    )?;
                }
                cursor[kind] = Value::Null;
                if let Some(name) = name {
                    tx.execute(
                        "INSERT INTO sessions VALUES(?,?,?,?,?)",
                        params![kind, name, event["pid"].as_i64(), at, at],
                    )?;
                    cursor[kind] = json!(tx.last_insert_rowid());
                }
            }
            _ => {}
        }
    }
    for kind in ["foreground", "game"] {
        if let Some(row) = cursor[kind].as_i64() {
            tx.execute(
                "UPDATE sessions SET end=max(start,?) WHERE rowid=?",
                (now, row),
            )?;
        } else if let Some(name) = activity[kind].as_str() {
            tx.execute(
                "INSERT INTO sessions VALUES(?,?,?,?,?)",
                params![
                    kind,
                    name,
                    activity[format!("{kind}_pid")].as_i64(),
                    now,
                    now
                ],
            )?;
            cursor[kind] = json!(tx.last_insert_rowid());
        }
    }
    cursor["epoch"] = activity["epoch"].clone();
    cursor["sequence"] = activity["sequence"].clone();
    tx.execute(
        "INSERT OR REPLACE INTO settings VALUES('cursor',?)",
        [cursor.to_string()],
    )?;
    tx.commit()?;
    Ok(cursor)
}

pub fn secret() -> Result<String> {
    let mut bytes = [0u8; 32];
    getrandom::fill(&mut bytes).map_err(|_| anyhow::anyhow!("random source unavailable"))?;
    Ok(bytes.iter().map(|b| format!("{b:02x}")).collect())
}

pub fn digest(text: &str) -> Vec<u8> {
    Sha256::digest(text.as_bytes()).to_vec()
}

pub fn dpapi(mut data: Vec<u8>, encrypt: bool) -> Result<Vec<u8>> {
    use std::ptr::{null, null_mut};
    ensure!(data.len() < 16384);
    let input = CRYPT_INTEGER_BLOB {
        cbData: data.len() as u32,
        pbData: data.as_mut_ptr(),
    };
    let mut output = CRYPT_INTEGER_BLOB {
        cbData: 0,
        pbData: null_mut(),
    };
    // Input stays alive for the synchronous DPAPI call. Windows owns the
    // output buffer until LocalFree, so copy it before releasing it.
    unsafe {
        let ok = if encrypt {
            CryptProtectData(
                &input,
                null(),
                null(),
                null(),
                null(),
                CRYPTPROTECT_UI_FORBIDDEN,
                &mut output,
            )
        } else {
            CryptUnprotectData(
                &input,
                null_mut(),
                null(),
                null(),
                null(),
                CRYPTPROTECT_UI_FORBIDDEN,
                &mut output,
            )
        };
        ensure!(ok != 0 && !output.pbData.is_null(), "DPAPI failed");
        let copy = std::slice::from_raw_parts(output.pbData, output.cbData as usize).to_vec();
        LocalFree(output.pbData.cast());
        Ok(copy)
    }
}

pub fn owner(path: PathBuf) -> Result<Vec<u8>> {
    if !path.try_exists()? {
        let tmp = path.with_extension("tmp");
        std::fs::write(&tmp, dpapi(secret()?.into_bytes(), true)?)?;
        std::fs::rename(tmp, &path)?;
    }
    let raw = String::from_utf8(dpapi(std::fs::read(path)?, false)?)?;
    ensure!(raw.len() == 64);
    Ok(digest(&raw))
}

#[test]
fn protected_credentials_roundtrip() {
    let token = secret().unwrap();
    let enc = dpapi(token.as_bytes().to_vec(), true).unwrap();
    assert_ne!(enc, token.as_bytes());
    assert_eq!(dpapi(enc, false).unwrap(), token.as_bytes());
}

#[test]
fn session_batches_survive_reconnect_and_restart() -> Result<()> {
    let path = std::env::temp_dir().join(format!("luma-{}.sqlite", secret()?));
    let store = Store(path.clone());
    store.init()?;
    {
        let mut db = Connection::open(&path)?;
        let first = json!({"epoch":"one","first":0,"sequence":1,"foreground":"game",
            "foreground_pid":81,"records":[{"at":100,"kind":"foreground","name":"game","pid":81}]});
        let cursor = record(&mut db, first, json!({}), 110)?;
        let next = json!({"epoch":"one","first":0,"sequence":2,"foreground":null,
            "records":[{"at":125,"kind":"foreground","name":null,"pid":0}]});
        let cursor = record(&mut db, next, cursor, 150)?;
        let restarted = json!({"epoch":"two","first":0,"sequence":1,"foreground":"editor",
            "foreground_pid":12,"records":[{"at":500,"kind":"foreground","name":"editor","pid":12}]});
        record(&mut db, restarted, cursor, 520)?;
        let seconds: i64 = db.query_row("SELECT SUM(end-start) FROM sessions", [], |r| r.get(0))?;
        assert_eq!(seconds, 45);
    }
    std::fs::remove_file(path)?;
    Ok(())
}

//! Programs with fixed arguments that the owner wrote into scripts.json.
//! A request only names one. It cannot add or change an argument.
use super::*;
use serde::Deserialize;
use std::collections::BTreeMap;
use std::path::PathBuf;
use std::process::Stdio;

pub const LONGEST: u64 = 600;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Script {
    path: PathBuf,
    #[serde(default)]
    args: Vec<String>,
    #[serde(default = "minute")]
    timeout_secs: u64,
}

fn minute() -> u64 {
    60
}

impl Script {
    fn valid(&self) -> bool {
        // A drive path and an .exe. Batch files would parse arguments again.
        let path = self.path.to_string_lossy();
        path.as_bytes().get(1..3) == Some(b":\\")
            && path.to_lowercase().ends_with(".exe")
            && (1..=LONGEST).contains(&self.timeout_secs)
    }
}

fn read(path: &std::path::Path) -> Result<BTreeMap<String, Script>> {
    if !path.try_exists()? {
        return Ok(BTreeMap::new());
    }
    let mut all: BTreeMap<String, Script> = serde_json::from_slice(&std::fs::read(path)?)?;
    all.retain(|id, script| commands::valid_id(id) && script.valid());
    Ok(all)
}

pub fn list(core: &Core) -> Result<Vec<String>> {
    Ok(read(&core.root.join("scripts.json"))?.into_keys().collect())
}

pub async fn run(core: &Core, id: &str) -> Value {
    let Ok(mut all) = read(&core.root.join("scripts.json")) else {
        return json!({"error":"scripts_unreadable"});
    };
    let Some(script) = all.remove(id) else {
        return json!({"error":"not_approved"});
    };
    let child = tokio::process::Command::new(&script.path)
        .args(&script.args)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .creation_flags(0x0800_0000) // No console window.
        .kill_on_drop(true)
        .spawn();
    let Ok(mut child) = child else {
        return json!({"error":"cannot_start"});
    };
    match tokio::time::timeout(Duration::from_secs(script.timeout_secs), child.wait()).await {
        Ok(Ok(status)) if status.success() => json!({"exit_code":0}),
        Ok(Ok(status)) => json!({"error":"script_failed","detail":status.code()}),
        Ok(Err(_)) => json!({"error":"script_failed"}),
        Err(_) => json!({"error":"stopped_after_timeout"}),
    }
}

#[test]
fn only_fixed_local_programs() {
    let script = |v: Value| serde_json::from_value::<Script>(v).is_ok_and(|s| s.valid());
    assert!(script(json!({"path":"C:\\Windows\\System32\\whoami.exe","args":["/all"]})));
    for v in [
        json!({"path":"whoami.exe"}),
        json!({"path":"\\\\server\\share\\a.exe"}),
        json!({"path":"C:\\a.bat"}),
        json!({"path":"C:\\a.exe","timeout_secs":0}),
        json!({"path":"C:\\a.exe","shell":true}),
    ] {
        assert!(!script(v));
    }
}

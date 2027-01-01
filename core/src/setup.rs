//! Copies of how Luma is set up on this PC, kept by Luma Server, and putting one back after Windows was installed again.
//! What goes in and what comes out is the list below and nothing else, whatever a copy says. Keys, paired devices
//! and the access to the server are not in it. A new Windows could not read them anyway.
use super::*;
use anyhow::{bail, Context};
use axum::{extract::{Path as Part, State}, http::StatusCode, response::{IntoResponse, Response}, routing::{get, post}, Json, Router};
use base64::{engine::general_purpose::STANDARD, Engine};
use serde::Deserialize;
use sha2::Digest;
use std::path::{Path, PathBuf};
use std::time::Instant;

const FILES: [&str; 17] = [
    "luma/dock.txt", "luma/tray.txt", "luma/shelf.txt", "luma/start.txt", "luma/games.txt", "luma/weather.txt", "luma/calendar.json",
    "lights/config.ini", "lights/lights.json", "lights/effects.json", "lights/oled.gif",
    "core/displays/profiles.json", "core/displays/monitor_geometry.json", "core/displays/always.json", "core/apps.json", "core/scripts.json",
    "core/hotkeys.json",
];
const FOLDERS: [(&str, &[&str]); 2] = [("luma/plugins", &["json"]), ("lights/effects", &["html", "htm"])];
/// These name programs that others can start: a tablet, a click in the shelf. So the owner has to ask for them.
const PROGRAMS: [&str; 4] = ["core/apps.json", "core/scripts.json", "core/hotkeys.json", "luma/plugins/"];
const PROFILES: &str = "core/displays/profiles.json";
const FILE: u64 = 1 << 20;
const ALL: usize = 2_500_000;

fn programs(name: &str) -> bool {
    PROGRAMS.iter().any(|p| name.starts_with(p))
}

struct Place {
    luma: PathBuf,
    lights: PathBuf,
}

impl Place {
    fn here(core: &Core) -> Self {
        let luma = core.root.parent().unwrap_or(&core.root).to_owned();
        Self { lights: luma.parent().unwrap_or(&luma).join("GoveeDreamView"), luma }
    }

    fn folder(&self, name: &str) -> PathBuf {
        match name.split_once('/') {
            Some(("lights", rest)) => self.lights.join(rest),
            Some(("core", rest)) => self.luma.join("core").join(rest),
            _ => self.luma.join(name.trim_start_matches("luma/")),
        }
    }

    /// Where a file of a copy belongs, if it may be in one at all.
    fn of(&self, name: &str) -> Option<PathBuf> {
        if FILES.contains(&name) {
            return Some(self.folder(name));
        }
        let (folder, file) = name.rsplit_once('/')?;
        let kinds = FOLDERS.iter().find(|f| f.0 == folder)?.1;
        let plain = file.len() <= 120 && !file.starts_with('.') && !file.chars().any(|c| c.is_control() || r#"\/:*?"<>|"#.contains(c));
        (plain && fits(file, kinds)).then(|| self.folder(folder).join(file))
    }
}

fn fits(file: &str, kinds: &[&str]) -> bool {
    file.rsplit_once('.').is_some_and(|(name, kind)| !name.is_empty() && kinds.contains(&kind.to_ascii_lowercase().as_str()))
}

fn read(place: &Place) -> Value {
    let mut names: Vec<String> = FILES.iter().map(|f| f.to_string()).collect();
    for (folder, kinds) in FOLDERS {
        let mut inside: Vec<_> = std::fs::read_dir(place.folder(folder)).into_iter().flatten().flatten()
            .filter_map(|e| e.file_name().into_string().ok()).filter(|n| fits(n, kinds)).collect();
        inside.sort();
        names.extend(inside.into_iter().take(300).map(|n| format!("{folder}/{n}")));
    }
    let (mut files, mut left_out, mut size) = (json!({}), vec![], 0);
    for name in names {
        let Some(path) = place.of(&name) else { continue };
        let Ok(about) = path.metadata() else { continue };
        let data = if about.is_file() && about.len() <= FILE { std::fs::read(&path).ok() } else { None };
        let Some(value) = data.map(|d| match String::from_utf8(d) {
            Ok(text) => json!(text),
            Err(e) => json!({"base64":STANDARD.encode(e.as_bytes())}),
        }) else { left_out.push(name); continue };
        let long = value.to_string().len();
        if size + long > ALL { left_out.push(name); continue }
        size += long;
        files[name] = value;
    }
    json!({"files":files,"left_out":left_out})
}

fn data(value: &Value) -> Option<Vec<u8>> {
    match value {
        Value::String(text) => Some(text.clone().into_bytes()),
        other => STANDARD.decode(other["base64"].as_str()?).ok(),
    }
}

/// The number that the maker of the mainboard gave it. It is the same in a new Windows, so the server's history goes on
/// for the same PC and not for another one that takes over its setup. Only a hash of it leaves the PC.
fn board() -> Option<String> {
    use windows_sys::Win32::System::SystemInformation::GetSystemFirmwareTable;
    const SMBIOS: u32 = u32::from_be_bytes(*b"RSMB");
    let raw = unsafe {
        let long = GetSystemFirmwareTable(SMBIOS, 0, std::ptr::null_mut(), 0);
        let mut raw = vec![0u8; long as usize];
        let got = GetSystemFirmwareTable(SMBIOS, 0, raw.as_mut_ptr(), long) as usize;
        raw.truncate(got);
        raw
    };
    board_in(raw.get(8..)?)
}

fn board_in(mut table: &[u8]) -> Option<String> {
    while table.len() >= 4 {
        let (kind, long) = (table[0], table[1] as usize);
        if kind == 1 {
            let id = table.get(8..24).filter(|_| long >= 24)?;
            let known = id.iter().any(|b| *b != id[0]);
            return known.then(|| sha2::Sha256::digest([b"luma-board-v1".as_slice(), id].concat()).iter().map(|b| format!("{b:02x}")).collect());
        }
        // The texts after a part end with two zeros.
        let texts = table.get(long.max(4)..)?;
        table = &texts[texts.windows(2).position(|w| w == [0, 0])? + 2..];
    }
    None
}

async fn collect(core: &Core) -> Result<Value> {
    let place = Place::here(core);
    let mut copy = tokio::task::spawn_blocking(move || read(&place)).await?;
    copy["version"] = json!(1);
    copy["board"] = json!(board());
    copy["settings"] = core.snapshot()["state"]["settings"].clone();
    copy["routines"] = json!(automation::specs(&core.store).await?);
    Ok(copy)
}

/// Called every few minutes. Most of the time nothing has changed, and then nothing is sent.
pub async fn keep(core: &Core, link: &server::Link) -> Result<()> {
    let copy = collect(core).await?;
    let digest = db::digest(&copy.to_string());
    let key = Some((link.address.clone(), digest));
    if *core.server.copied.lock().unwrap() == key {
        return Ok(());
    }
    let (status, _) = server::Line::to(link).await?.ask("POST", "/v1/backups", Some(&copy)).await?;
    match status {
        201 | 204 => *core.server.copied.lock().unwrap() = key,
        404 | 405 => core.server.status.lock().unwrap().old = true,
        413 => tracing::warn!("the server finds the copy of the setup too large"),
        _ => bail!("the server answers {status}"),
    }
    Ok(())
}

// ---- What is in one

fn inside(copy: &Value) -> Value {
    let files = &copy["files"];
    let json = |name: &str| files[name].as_str().and_then(|t| serde_json::from_str::<Value>(t).ok()).unwrap_or_default();
    let many = |v: &Value| v.as_array().map_or(0, Vec::len);
    let lines = |name: &str| files[name].as_str().map_or(0, |t| t.lines().filter(|l| !l.trim().is_empty()).count());
    let names = |start: &str| files.as_object().map_or(vec![], |f| f.keys().filter_map(|k| k.strip_prefix(start)).map(str::to_owned).collect::<Vec<_>>());
    let lights = json("lights/lights.json");
    let keys = |v: Value| v.as_object().map_or(vec![], |o| o.iter().map(|(k, v)| {
        let path = v.as_str().or(v["path"].as_str()).or(v["keys"].as_str()).unwrap_or_default();
        let args = v["args"].as_array().into_iter().flatten().filter_map(Value::as_str).collect::<Vec<_>>().join(" ");
        json!({"name":v["name"].as_str().unwrap_or(k),"does":format!("{path} {args}").trim_end()})
    }).collect());
    let mut programs: Vec<Value> = keys(json("core/scripts.json"));
    programs.extend(keys(json("core/apps.json")));
    programs.extend(keys(json("core/hotkeys.json")));
    programs.extend(names("luma/plugins/").into_iter().map(|n| json!({"name":n,"does":"Plugin"})));
    json!({
        "pinned_apps": lines("luma/dock.txt"), "calendar_entries": many(&json("luma/calendar.json")),
        "lights": many(&lights["Devices"]), "scenes": many(&lights["Scenes"]), "effects": names("lights/effects/").len(),
        "display_profiles": many(&json(PROFILES)["profiles"]), "routines": many(&copy["routines"]),
        "programs": programs, "left_out": copy["left_out"],
    })
}

// ---- Putting it back

struct Desk {
    shell: Option<PathBuf>,
    agent: Option<PathBuf>,
}

fn quiet(program: impl AsRef<std::ffi::OsStr>) -> std::process::Command {
    use std::os::windows::process::CommandExt;
    let mut c = std::process::Command::new(program);
    c.creation_flags(0x0800_0000).stdin(std::process::Stdio::null()).stdout(std::process::Stdio::null()).stderr(std::process::Stdio::null());
    c
}

fn tool(name: &str) -> std::process::Command {
    let windows = std::env::var_os("SystemRoot").unwrap_or_else(|| r"C:\Windows".into());
    quiet(Path::new(&windows).join("System32").join(name))
}

impl Desk {
    fn find() -> Self {
        let home = std::env::current_exe().ok().and_then(|p| Some(p.parent()?.parent()?.to_owned()));
        let part = |n: &str| home.as_ref().map(|h| h.join(n).join(format!("luma-{n}.exe"))).filter(|p| p.is_file());
        Self { shell: part("shell"), agent: part("agent") }
    }

    fn runs(name: &str) -> Result<bool> {
        let list = tool("tasklist.exe").args(["/NH", "/FO", "CSV", "/FI", &format!("IMAGENAME eq {name}")]).stdout(std::process::Stdio::piped()).output()?;
        Ok(String::from_utf8_lossy(&list.stdout).to_lowercase().contains(name))
    }

    fn gone(name: &str, seconds: u64) -> Result<bool> {
        let until = Instant::now() + Duration::from_secs(seconds);
        while Self::runs(name)? {
            if Instant::now() > until { return Ok(false); }
            std::thread::sleep(Duration::from_millis(300));
        }
        Ok(true)
    }

    /// Both keep their settings in memory and would write over what is put back.
    fn close(&self) -> Result<()> {
        if let Some(shell) = &self.shell {
            quiet(shell).args(["--exit", "--updating"]).status()?;
            ensure!(Self::gone("luma-shell.exe", 8)?, "Luma did not close");
        }
        if self.agent.is_some() {
            tool("taskkill.exe").args(["/F", "/IM", "luma-agent.exe"]).status()?;
            ensure!(Self::gone("luma-agent.exe", 8)?, "Luma Agent did not close");
        }
        Ok(())
    }

    fn open(&self) {
        for (path, name, task, arguments) in [(&self.agent, "luma-agent.exe", "Luma Agent", None), (&self.shell, "luma-shell.exe", "Luma", Some("--dock"))] {
            let Some(path) = path else { continue };
            let _ = tool("schtasks.exe").args(["/Run", "/TN", task]).status();
            let until = Instant::now() + Duration::from_secs(4);
            while !Self::runs(name).unwrap_or(false) {
                if Instant::now() > until {
                    if let Err(e) = quiet(path).args(arguments).spawn() { tracing::error!(error=%e, name, "does not start again"); }
                    break;
                }
                std::thread::sleep(Duration::from_millis(300));
            }
        }
    }
}

/// All files are looked at before the first one is written, and one that is replaced is there in full or not at all.
fn plan(place: &Place, copy: &Value, with_programs: bool) -> Result<Vec<(String, PathBuf, Vec<u8>)>> {
    ensure!(copy["version"] == 1, "a copy from a newer Luma");
    let mut out = vec![];
    for (name, value) in copy["files"].as_object().context("no files in the copy")? {
        if name == PROFILES || programs(name) && !with_programs { continue }
        let path = place.of(name).with_context(|| format!("{name} does not belong in a copy"))?;
        let data = data(value).with_context(|| format!("{name} is damaged"))?;
        ensure!(!name.ends_with(".json") || serde_json::from_slice::<Value>(&data).is_ok(), "{name} is damaged");
        out.push((name.clone(), path, data));
    }
    Ok(out)
}

fn write(files: &[(String, PathBuf, Vec<u8>)]) -> Result<()> {
    for (_, path, data) in files {
        std::fs::create_dir_all(path.parent().context("no folder")?)?;
        let next = path.with_extension("restored");
        std::fs::write(&next, data)?;
        std::fs::rename(next, path)?;
    }
    Ok(())
}

async fn put_back(core: &Core, copy: Value, with_programs: bool) -> Result<()> {
    let place = Place::here(core);
    let files = plan(&place, &copy, with_programs)?;
    let settings: Option<settings::Settings> = serde_json::from_value(copy["settings"].clone()).ok();
    let profiles = copy["files"].get(PROFILES).and_then(data);
    let c = core.clone();
    tokio::task::spawn_blocking(move || {
        let desk = Desk::find();
        let done = desk.close().and_then(|_| write(&files)).and_then(|_| match profiles {
            Some(p) => displays::replace(&c, &p),
            None => Ok(()),
        });
        desk.open();
        done
    }).await??;
    if let Some(settings) = settings { settings::put(core, settings).await?; }
    automation::replace(&core.store, &copy["routines"]).await?;
    core.output_refresh.notify_one();
    core.refresh.notify_one();
    Ok(())
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Wish {
    /// Also the list of programs, the scripts and the plugins.
    programs: bool,
}

fn fail(code: StatusCode, error: &str) -> Response {
    (code, Json(json!({"status":"failed","error":error}))).into_response()
}

async fn fetch(core: &Core, path: String) -> std::result::Result<(server::Link, Value), Response> {
    let Some(link) = core.server.link() else { return Err(fail(StatusCode::NOT_FOUND, "no_server")) };
    let work = async { server::Line::to(&link).await?.ask("GET", &path, None).await };
    // Shorter than the time Luma Agent waits for this answer.
    match tokio::time::timeout(Duration::from_millis(2200), work).await {
        Ok(Ok((200, reply))) => Ok((link, reply)),
        Ok(Ok((404, reply))) if reply["error"] == "no_such_copy" => Err(fail(StatusCode::NOT_FOUND, "no_such_copy")),
        Ok(Ok((404 | 405, _))) => Err(fail(StatusCode::BAD_GATEWAY, "server_too_old")),
        _ => Err(fail(StatusCode::BAD_GATEWAY, "server_unreachable")),
    }
}

async fn list(State(core): State<Core>) -> Response {
    match fetch(&core, "/v1/backups".into()).await {
        Ok((_, all)) => {
            let last = core.server.restored.lock().unwrap().clone();
            Json(json!({"copies":all,"restored":last})).into_response()
        }
        Err(e) => e,
    }
}

async fn show(State(core): State<Core>, Part(id): Part<i64>) -> Response {
    match fetch(&core, format!("/v1/backups/{id}")).await {
        Ok((_, copy)) => Json(inside(&copy)).into_response(),
        Err(e) => e,
    }
}

async fn save_now(State(core): State<Core>) -> Response {
    let Some(link) = core.server.link() else { return fail(StatusCode::NOT_FOUND, "no_server") };
    match tokio::time::timeout(Duration::from_millis(2200), keep(&core, &link)).await {
        Ok(Ok(())) => StatusCode::NO_CONTENT.into_response(),
        _ => fail(StatusCode::BAD_GATEWAY, "server_unreachable"),
    }
}

/// Answers first: what asks is part of what has to be started again. How it went is in the list afterwards.
async fn restore(State(core): State<Core>, Part(id): Part<i64>, Json(wish): Json<Wish>) -> Response {
    let (link, copy) = match fetch(&core, format!("/v1/backups/{id}")).await { Ok(found) => found, Err(e) => return e };
    if let Err(e) = plan(&Place::here(&core), &copy, wish.programs) {
        tracing::warn!(error=%e, "copy refused");
        return fail(StatusCode::UNPROCESSABLE_ENTITY, "unusable_copy");
    }
    {
        let mut state = core.server.restored.lock().unwrap();
        if state["status"] == "running" { return fail(StatusCode::CONFLICT, "already_running"); }
        *state = json!({"status":"running","at":now()});
    }
    tokio::spawn(async move {
        let work = async {
            keep(&core, &link).await.context("what is there now could not be saved")?; // The way back.
            tokio::time::sleep(Duration::from_millis(800)).await;
            put_back(&core, copy.clone(), wish.programs).await
        };
        let result = work.await;
        if result.is_ok() && copy["board"].is_string() && copy["board"] == json!(board()) {
            if let Err(e) = server::go_on_as(&core, &link, id).await { tracing::warn!(error=%e, "the history starts anew"); }
        }
        if let Err(e) = &result { tracing::error!(error=format!("{e:#}"), "setup not put back"); }
        *core.server.restored.lock().unwrap() = json!({"status":if result.is_ok() {"done"} else {"failed"},"at":now(),"error":result.as_ref().err().map(|e| format!("{e:#}"))});
        core.change("setup.restored", json!(result.is_ok()), |_| {});
        core.server.send_now();
    });
    StatusCode::ACCEPTED.into_response()
}

pub fn routes() -> Router<Core> {
    Router::new()
        .route("/v1/setup", get(list).post(save_now))
        .route("/v1/setup/{id}", get(show))
        .route("/v1/setup/{id}/restore", post(restore))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_known_files_come_back() {
        let root = std::env::temp_dir().join(format!("luma-{}", db::secret().unwrap()));
        let place = Place { luma: root.join("Luma"), lights: root.join("GoveeDreamView") };
        let copy = |files: Value| json!({"version":1,"files":files});
        for name in ["luma/../../x.json", "luma/plugins/..\\x.json", "luma/plugins/a/b.json", "luma/plugins/c:x.json", "luma/plugins/.json", "luma/plugins/x.exe",
            "lights/effects/x.js", "core/owner.dpapi", "core/server.dpapi", "luma/update/now", "lights/camera-cert.pfx", "x"] {
            assert!(plan(&place, &copy(json!({name:"{}"})), true).is_err(), "{name}");
        }
        assert!(plan(&place, &copy(json!({"core/apps.json":"{"})), true).is_err());
        assert!(plan(&place, &json!({"version":2,"files":{}}), true).is_err());

        let files = json!({"luma/dock.txt":"a\r\nb\r\n","luma/plugins/My tools.json":"{}","core/scripts.json":r#"{"x":{"path":"C:\\a.exe","args":["1"]}}"#,
            "lights/effects/Glow.html":"<html>","lights/oled.gif":{"base64":STANDARD.encode([0xff, 0, 1])}});
        write(&plan(&place, &copy(files.clone()), false).unwrap()).unwrap();
        assert!(place.luma.join("dock.txt").is_file() && !place.luma.join("plugins").exists() && !place.luma.join("core").exists());
        write(&plan(&place, &copy(files.clone()), true).unwrap()).unwrap();
        assert_eq!(read(&place), json!({"files":files,"left_out":[]}));
        let seen = inside(&read(&place));
        assert_eq!((&seen["pinned_apps"], &seen["effects"]), (&json!(2), &json!(1)));
        assert_eq!(seen["programs"], json!([{"name":"x","does":"C:\\a.exe 1"},{"name":"My tools.json","does":"Plugin"}]));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn number_of_the_mainboard() {
        let table = |id: [u8; 16]| [&[0, 5, 0, 0, 9, b'a', 0, b'b', 0, 0, 1, 27, 1, 0, 1, 2, 3, 4][..], &id, &[6, 1, 2, 0, 0]].concat();
        let mut id = [7u8; 16];
        assert_eq!(board_in(&table(id)), None);
        id[3] = 1;
        assert_eq!(board_in(&table(id)).unwrap().len(), 64);
        assert_eq!(board_in(&[1, 200, 0]), None);
    }
}

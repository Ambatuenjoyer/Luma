//! Luma AI: a language model on this PC turns a request into one PowerShell command.
//! What only reads may run at once. Everything else is shown first, and Core refuses it without that confirmation.
//! The model sees the request and the names of a few folders. It gets no files, no results and no network.
//! For things on the web it writes an address for the browser, which opens after a yes.
//! A paired device with the scope "assistant" can ask as well. It can only run what was just written for it,
//! so its token is no way to send commands of one's own.
use super::*;
use anyhow::Context;
use axum::{extract::{Extension, State}, http::StatusCode, response::{IntoResponse, Response}, routing::{get, post}, Json, Router};
use http_body_util::{BodyExt, Full, Limited};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::time::Instant;
use tokio::process::{Child, Command};

/// Exactly these files or none. The program runs on any graphics card (Vulkan).
struct Part { url: &'static str, name: &'static str, size: u64, sha256: &'static str }
const ENGINE: Part = Part {
    url: "https://github.com/ggml-org/llama.cpp/releases/download/b9222/llama-b9222-bin-win-vulkan-x64.zip",
    name: "llama-b9222.zip",
    size: 32_674_762,
    sha256: "71d896955c0ae3576f6fd147f4ca197aa6a839ed7693651c14fe74014cef954e",
};
const MODEL: Part = Part {
    url: "https://huggingface.co/unsloth/Qwen3.5-9B-GGUF/resolve/46c7e1df907ca15264d495d74c1205136a0ef746/Qwen3.5-9B-Q6_K.gguf",
    name: "Qwen3.5-9B-Q6_K.gguf",
    size: 7_458_301_152,
    sha256: "91898433cf5ce0a8f45516a4cc3e9343b6e01d052d01f684309098c66a326c59",
};
const ENGINE_FOLDER: &str = "llama-b9222";

#[derive(Clone, Serialize, Deserialize)]
#[serde(default)]
struct Settings {
    /// Another model in llama.cpp's format (.gguf). Empty: the one Luma downloads.
    model: Option<PathBuf>,
    context: u32,
    /// The model is loaded for a question and goes this long after the latest answer. It loads in a few seconds.
    idle_seconds: u64,
}

impl Default for Settings {
    fn default() -> Self { Self { model: None, context: 8192, idle_seconds: 30 } }
}

struct Engine { child: Child, port: u16, key: String, model: PathBuf, used: Instant }

pub struct Assistant {
    folder: PathBuf,
    engine: Mutex<Option<Engine>>,
    /// One request at a time.
    turn: Semaphore,
    fetching: Mutex<Option<tokio::task::JoinHandle<()>>>,
    trouble: Mutex<Option<String>>,
    /// The latest command written for each device.
    offered: Mutex<std::collections::HashMap<String, String>>,
    leash: frames::Leash,
}

fn quiet(program: impl AsRef<std::ffi::OsStr>) -> Command {
    let mut command = Command::new(program);
    command.creation_flags(0x0800_0000).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).kill_on_drop(true);
    command
}

fn system(name: &str) -> PathBuf {
    PathBuf::from(std::env::var_os("SystemRoot").unwrap_or_else(|| r"C:\Windows".into())).join("System32").join(name)
}

fn length(path: &Path) -> u64 { path.metadata().map_or(0, |m| m.len()) }

impl Assistant {
    pub fn new(root: &Path) -> Self {
        Self { folder: root.join("ai"), engine: Default::default(), turn: Semaphore::new(1), fetching: Default::default(), trouble: Default::default(), offered: Default::default(), leash: frames::Leash::new() }
    }

    fn settings(&self) -> Settings {
        std::fs::read(self.folder.join("settings.json")).ok().and_then(|data| serde_json::from_slice(&data).ok()).unwrap_or_default()
    }

    fn program(&self) -> PathBuf { self.folder.join(ENGINE_FOLDER).join("llama-server.exe") }
    fn model(&self) -> PathBuf { self.settings().model.unwrap_or_else(|| self.folder.join(MODEL.name)) }
    fn installed(&self) -> bool { self.program().is_file() && self.model().is_file() }
    fn fetching(&self) -> bool { self.fetching.lock().unwrap().as_ref().is_some_and(|t| !t.is_finished()) }

    fn parts(&self) -> Vec<&'static Part> {
        let mut parts = vec![];
        if !self.program().is_file() { parts.push(&ENGINE); }
        if self.settings().model.is_none() && !self.model().is_file() { parts.push(&MODEL); }
        parts
    }

    fn status(&self, core: &Core) -> Value {
        let parts = self.parts();
        let have: u64 = parts.iter().map(|p| length(&self.folder.join(p.name)).max(length(&self.folder.join(format!("{}.part", p.name))))).sum();
        json!({
            "installed": self.installed(), "downloading": self.fetching(), "size": parts.iter().map(|p| p.size).sum::<u64>(), "have": have,
            "error": *self.trouble.lock().unwrap(), "loaded": self.engine.lock().unwrap().is_some(), "game": playing(core),
            "model": self.model().file_stem().map(|n| n.to_string_lossy().into_owned()), "folder": self.folder,
        })
    }

    /// Ends the program, which is what surely gives the graphics memory back.
    fn unload(&self, why: &str) {
        if let Some(mut engine) = self.engine.lock().unwrap().take() {
            let _ = engine.child.start_kill();
            tracing::info!(why, "assistant unloaded");
        }
    }

    async fn fetch(&self, part: &Part) -> Result<()> {
        std::fs::create_dir_all(&self.folder)?;
        let (file, unfinished) = (self.folder.join(part.name), self.folder.join(format!("{}.part", part.name)));
        // Windows' own curl. It goes on where an earlier try ended.
        if length(&unfinished) < part.size {
            let mut child = quiet(system("curl.exe"))
                .args(["--fail", "--location", "--silent", "--proto", "=https", "--proto-redir", "=https", "--retry", "5", "--speed-limit", "1000", "--speed-time", "60", "--continue-at", "-", "--output"])
                .arg(&unfinished).arg(part.url).spawn().context("curl")?;
            self.leash.hold(&child);
            anyhow::ensure!(child.wait().await?.success(), "download_failed");
        }
        let (path, wanted) = (unfinished.clone(), part.sha256);
        let right = tokio::task::spawn_blocking(move || -> Result<bool> {
            let mut hash = Sha256::new();
            std::io::copy(&mut std::fs::File::open(path)?, &mut hash)?;
            Ok(hash.finalize().iter().map(|b| format!("{b:02x}")).collect::<String>() == wanted)
        }).await??;
        if !right {
            std::fs::remove_file(&unfinished)?;
            anyhow::bail!("wrong_file");
        }
        std::fs::rename(unfinished, file)?;
        Ok(())
    }

    async fn install(&self) -> Result<()> {
        for part in self.parts() {
            self.fetch(part).await?;
            if part.name != ENGINE.name { continue; }
            let (zip, new) = (self.folder.join(part.name), self.folder.join("new"));
            let _ = std::fs::remove_dir_all(&new);
            std::fs::create_dir_all(&new)?;
            let mut child = quiet(system("tar.exe")).arg("-xf").arg(&zip).arg("-C").arg(&new).spawn().context("tar")?;
            anyhow::ensure!(child.wait().await?.success() && new.join("llama-server.exe").is_file(), "cannot_unpack");
            std::fs::rename(new, self.folder.join(ENGINE_FOLDER))?;
            std::fs::remove_file(zip)?;
        }
        Ok(())
    }

    /// The running program, started if needed. Ready as soon as the model is loaded.
    async fn engine(&self, core: &Core) -> Result<(u16, String)> {
        let model = self.model();
        let settings = self.settings();
        let (port, key) = {
            let mut slot = self.engine.lock().unwrap();
            if slot.as_mut().is_some_and(|e| e.model != model || !matches!(e.child.try_wait(), Ok(None))) { *slot = None; }
            match slot.as_mut() {
                Some(engine) => { engine.used = Instant::now(); (engine.port, engine.key.clone()) }
                None => {
                    let port = std::net::TcpListener::bind(("127.0.0.1", 0))?.local_addr()?.port();
                    let key = db::secret()?;
                    let child = quiet(self.program()).current_dir(self.folder.join(ENGINE_FOLDER)).arg("--model").arg(&model)
                        .args(["--host", "127.0.0.1", "--parallel", "1", "--jinja", "--no-webui", "--offline"])
                        // Otherwise RAM keeps the whole file as a second copy beside the graphics memory, and up to 8 GB of earlier questions.
                        .args(["--no-mmap", "--cache-ram", "0"])
                        .args(["--port", &port.to_string(), "--ctx-size", &settings.context.to_string()])
                        .env("LLAMA_API_KEY", &key).spawn().context("engine")?; // Not on the command line, which every program can read.
                    self.leash.hold(&child);
                    *slot = Some(Engine { child, port, key: key.clone(), model, used: Instant::now() });
                    (port, key)
                }
            }
        };
        let until = Instant::now() + Duration::from_secs(180);
        loop {
            if let Ok((200, _)) = talk(port, &key, "GET", "/health", None, 3).await { return Ok((port, key)); }
            anyhow::ensure!(playing(core).is_null(), "game_running");
            let gone = !self.engine.lock().unwrap().as_mut().is_some_and(|e| matches!(e.child.try_wait(), Ok(None)));
            anyhow::ensure!(!gone && Instant::now() < until, "model_failed");
            tokio::time::sleep(Duration::from_millis(200)).await;
        }
    }

    async fn translate(&self, core: &Core, text: &str) -> Result<Value> {
        let mut talk_so_far = vec![json!({"role":"system","content":brief()}), json!({"role":"user","content":text})];
        for last in [false, true] {
            let (port, key) = self.engine(core).await?;
            let (code, reply) = talk(port, &key, "POST", "/v1/chat/completions", Some(json!({
                "messages": talk_so_far, "temperature": 0, "max_tokens": 700, "chat_template_kwargs": {"enable_thinking": false},
                "response_format": {"type": "json_schema", "json_schema": {"name": "command", "strict": true, "schema": {
                    "type": "object", "additionalProperties": false, "required": ["note", "command"],
                    "properties": {"note": {"type": "string", "maxLength": 200}, "command": {"type": "string", "maxLength": 1500}}}}},
            })), 300).await?; // A second or two on a graphics card, minutes without one.
            anyhow::ensure!(code == 200, "model_failed");
            if let Some(engine) = self.engine.lock().unwrap().as_mut() { engine.used = Instant::now(); }
            let said = reply["choices"][0]["message"]["content"].as_str().unwrap_or_default().to_owned();
            let answer: Value = serde_json::from_str(&said).unwrap_or_default();
            let command = answer["command"].as_str().unwrap_or_default().trim();
            if command.is_empty() {
                return Ok(json!({"command":"", "note":answer["note"]}));
            }
            let mut found = powershell(&self.leash, "check", &json!({"command":command}), 30).await?;
            if found["valid"] == true {
                found["command"] = json!(command);
                found["note"] = answer["note"].clone();
                return Ok(found);
            }
            if last { return Ok(json!({"command":"", "note":"", "error":"no_working_command", "detail":found["error"]})); }
            talk_so_far.push(json!({"role":"assistant","content":said}));
            talk_so_far.push(json!({"role":"user","content":format!("PowerShell refuses this: {} Correct the command.", found["error"].as_str().unwrap_or_default())}));
        }
        unreachable!()
    }
}

fn playing(core: &Core) -> Value { core.snapshot()["state"]["game"].clone() }

async fn talk(port: u16, key: &str, method: &str, path: &str, body: Option<Value>, seconds: u64) -> Result<(u16, Value)> {
    let work = async {
        let stream = tokio::net::TcpStream::connect(("127.0.0.1", port)).await?;
        let (mut send, line) = hyper::client::conn::http1::handshake(hyper_util::rt::TokioIo::new(stream)).await?;
        tokio::spawn(async move { let _ = line.await; });
        let request = hyper::Request::builder().method(method).uri(path).header("host", "127.0.0.1")
            .header("authorization", format!("Bearer {key}")).header("content-type", "application/json")
            .body(Full::new(hyper::body::Bytes::from(body.map(|b| b.to_string()).unwrap_or_default())))?;
        let reply = send.send_request(request).await?;
        let code = reply.status().as_u16();
        let data = Limited::new(reply.into_body(), 1 << 20).collect().await.map_err(|e| anyhow::anyhow!(e))?.to_bytes();
        Ok((code, serde_json::from_slice(&data).unwrap_or_default()))
    };
    tokio::time::timeout(Duration::from_secs(seconds), work).await?
}

/// Runs assistant.ps1, which lies beside Core.
async fn powershell(leash: &frames::Leash, mode: &str, input: &Value, seconds: u64) -> Result<Value> {
    let script = std::env::current_exe()?.with_file_name("assistant.ps1");
    let mut child = quiet(system(r"WindowsPowerShell\v1.0\powershell.exe"))
        .args(["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File"]).arg(script).arg(mode)
        .stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().context("powershell")?;
    leash.hold(&child);
    let mut stdin = child.stdin.take().context("stdin")?;
    stdin.write_all(input.to_string().as_bytes()).await?;
    drop(stdin);
    let mut out = Vec::new();
    let mut stdout = child.stdout.take().context("stdout")?.take(1 << 20);
    tokio::time::timeout(Duration::from_secs(seconds), stdout.read_to_end(&mut out)).await.context("took_too_long")??;
    serde_json::from_slice(&out).context("powershell_failed")
}

fn folder(id: &windows::core::GUID) -> Option<String> {
    use windows::Win32::{System::Com::CoTaskMemFree, UI::Shell::{SHGetKnownFolderPath, KF_FLAG_DEFAULT}};
    unsafe {
        let path = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, None).ok()?;
        let text = path.to_string().ok();
        CoTaskMemFree(Some(path.0.cast()));
        text
    }
}

fn brief() -> String {
    use windows::Win32::UI::Shell::*;
    let places: String = [("Profile", &FOLDERID_Profile), ("Desktop", &FOLDERID_Desktop), ("Documents", &FOLDERID_Documents), ("Downloads", &FOLDERID_Downloads),
        ("Pictures", &FOLDERID_Pictures), ("Videos", &FOLDERID_Videos), ("Music", &FOLDERID_Music)].into_iter()
        .filter_map(|(name, id)| Some(format!("{name}: {}\n", folder(id)?))).collect();
    let profile = folder(&FOLDERID_Profile).unwrap_or_default();
    format!(r#"You turn a request into one command for Windows PowerShell 5.1. Reply with JSON: "note" is one short sentence in the language of the request that says what the command does, "command" is the command.
Rules:
- Do only what was asked for. Never delete, move, overwrite or change anything that the request does not name.
- The person rarely knows exact file names. Never ask for a name or a place: search for the words of the request with wildcards on both sides, such as -Filter '*shopping*'.
- If no place is named, search the whole profile folder with -Recurse -File -ErrorAction SilentlyContinue, whatever kind of file it is. To change, copy or move a file without a named place, search only -Path with the Desktop, Documents, Downloads and Pictures folders.
- Found files are shown by Luma: let the command output the file objects themselves. Do not format them or pick properties.
- Pictures are *.jpg, *.jpeg, *.png, *.gif, *.webp, *.heic, *.bmp. Videos are *.mp4, *.mkv, *.mov, *.avi, *.webm, *.wmv. Music is *.mp3, *.flac, *.wav, *.m4a, *.ogg. They can lie in any folder. Several kinds need -Include together with -Recurse.
- A word that describes some of the files, such as screenshots or invoices, is part of their names: '*screenshot*', not every picture.
- "From the last days, weeks or months" means LastWriteTime -gt that date, "older than" means LastWriteTime -lt that date. Use Get-Date with AddDays or AddMonths, and units such as 10MB for sizes.
- Use the full paths below, in single quotes. Prefer one pipeline without variables.
- Create a file with Set-Content, never with > or .NET methods. To add to a file that exists use Add-Content. Several lines are several values: -Value 'one','two'.
- Questions about the PC have a command too: Get-Process, Get-Volume, Get-CimInstance, Get-Service, Get-NetAdapter, Get-ItemProperty. Win32_OperatingSystem knows LastBootUpTime and the memory. Get-Volume has DriveLetter, Size and SizeRemaining, there is no FreeSpace. IP addresses come from Get-NetIPAddress -AddressFamily IPv4. Show sizes in GB.
- To open a program, a file, a folder or a page of Windows' settings use Start-Process with its name or full path, such as 'notepad' or 'ms-settings:display'.
- First decide where the thing is. Files of the person ("my ...", a folder, a file type, a size, a date, something they wrote, downloaded or photographed) are on this PC. What anybody could look up (funny pictures or gifs, videos to watch, news, weather, recipes, prices, lyrics, how something works, who somebody is) is on the web: open a search in the browser with Start-Process and one 'https://...' address in single quotes, words joined with +. Use https://www.google.com/search?q=, with &udm=2 at the end for pictures and gifs, or the search of a site that was named.
- Never download anything or read web pages in the command. No administrator rights, no programs that Windows does not have.
- The person sees every change before it runs and can say no. So never refuse because a name, a place or a detail is missing: write the most likely command. A folder that is missing is made first with New-Item -ItemType Directory -Force.
- Leave "command" empty and say why in "note" only if no command can do it, or if the request names nothing at all to act on, such as "clean up my pc".
Examples:
where did I put the rental contract -> Get-ChildItem -Path '{profile}' -Recurse -File -ErrorAction SilentlyContinue | Where-Object {{ $_.Name -like '*rental*' -or $_.Name -like '*contract*' }}
read me the recipe file -> Get-ChildItem -Path '{profile}' -Recurse -File -Filter '*recipe*' -ErrorAction SilentlyContinue | Get-Content
note down "call Anna" in my diary -> Get-ChildItem -Path '{profile}\Desktop','{profile}\Documents','{profile}\Downloads' -Recurse -File -Filter '*diary*' | Add-Content -Value 'call Anna'
put the zip files on my desktop into a folder Archives there -> New-Item -Path '{profile}\Desktop\Archives' -ItemType Directory -Force | Out-Null; Get-ChildItem -Path '{profile}\Desktop' -File -Filter '*.zip' | Move-Item -Destination '{profile}\Desktop\Archives'
find me dog gifs -> Start-Process 'https://www.google.com/search?q=dog+gifs&udm=2'
find my dog pictures -> Get-ChildItem -Path '{profile}' -Recurse -File -Include '*dog*.jpg','*dog*.jpeg','*dog*.png','*dog*.gif','*dog*.webp','*dog*.heic' -ErrorAction SilentlyContinue
search youtube for piano lessons -> Start-Process 'https://www.youtube.com/results?search_query=piano+lessons'
free space on D -> Get-Volume -DriveLetter D | Select-Object DriveLetter, @{{n='Free GB';e={{[math]::Round($_.SizeRemaining/1GB,1)}}}}, @{{n='Size GB';e={{[math]::Round($_.Size/1GB,1)}}}}
which programs use the processor most -> Get-Process | Sort-Object CPU -Descending | Select-Object -First 10 Name, CPU
Folders:
{places}"#)
}

fn refuse(code: StatusCode, error: &str) -> Response { tracing::info!(error, "assistant refused"); (code, Json(json!({"error":error}))).into_response() }

fn failed(core: &Core, e: anyhow::Error) -> Response {
    tracing::warn!(error=?e, "assistant");
    if !playing(core).is_null() { return refuse(StatusCode::CONFLICT, "game_running"); }
    let text = e.to_string();
    let known = ["model_failed", "took_too_long", "powershell_failed", "game_running"].into_iter().find(|k| text == *k);
    refuse(StatusCode::BAD_GATEWAY, known.unwrap_or("model_failed"))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request { text: String }

async fn ask(State(core): State<Core>, Extension(client): Extension<api::Client>, Json(request): Json<Request>) -> Response {
    let text = request.text.trim();
    if text.is_empty() || text.chars().count() > 1000 { return refuse(StatusCode::BAD_REQUEST, "invalid_text"); }
    if !core.assistant.installed() { return refuse(StatusCode::CONFLICT, "not_installed"); }
    if !playing(&core).is_null() { return refuse(StatusCode::CONFLICT, "game_running"); }
    let Ok(_turn) = core.assistant.turn.try_acquire() else { return refuse(StatusCode::CONFLICT, "busy"); };
    let began = Instant::now();
    let answer = core.assistant.translate(&core, text).await;
    // Not what was asked. Errors say why below.
    if let Ok(found) = &answer { tracing::info!(seconds = began.elapsed().as_secs(), command = found["command"] != "", safe = found["safe"] == true, here = client.owner(), "assistant answered"); }
    match answer {
        Ok(found) => {
            if !client.owner() {
                let mut offered = core.assistant.offered.lock().unwrap();
                if offered.len() > 50 { offered.clear(); } // Devices that were removed.
                let command = found["command"].as_str().unwrap_or_default().to_owned();
                offered.insert(client.id, command);
            }
            Json(found).into_response()
        }
        Err(e) => failed(&core, e),
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Run {
    command: String,
    /// The person has seen exactly this command and said yes.
    #[serde(default)]
    confirmed: bool,
}

async fn run(State(core): State<Core>, Extension(client): Extension<api::Client>, Json(request): Json<Run>) -> Response {
    // On its own, so that a tablet that loses its connection does not stop a change halfway.
    tokio::spawn(carry_out(core, client, request)).await.unwrap_or_else(|_| refuse(StatusCode::INTERNAL_SERVER_ERROR, "powershell_failed"))
}

async fn carry_out(core: Core, client: api::Client, request: Run) -> Response {
    let assistant = core.assistant.clone();
    let Ok(_turn) = assistant.turn.try_acquire() else { return refuse(StatusCode::CONFLICT, "busy"); };
    if !client.owner() && assistant.offered.lock().unwrap().get(&client.id).is_none_or(|c| c.is_empty() || *c != request.command) {
        return refuse(StatusCode::FORBIDDEN, "not_offered");
    }
    // Looked at again here: what the caller says about it does not count.
    let found = match powershell(&assistant.leash, "check", &json!({"command":request.command}), 30).await {
        Ok(found) => found,
        Err(e) => return failed(&core, e),
    };
    if found["valid"] != true { return refuse(StatusCode::BAD_REQUEST, "invalid_command"); }
    let safe = found["safe"] == true;
    if !safe && !request.confirmed { return refuse(StatusCode::FORBIDDEN, "needs_confirmation"); }
    // Once: a second tap must not do it twice.
    if !client.owner() { assistant.offered.lock().unwrap().remove(&client.id); }
    let kept = assistant.folder.join("kept").join(now().to_string());
    tracing::info!(safe, here = client.owner(), "assistant runs a command"); // Not which one: names of files do not belong in the log.
    match powershell(&assistant.leash, "run", &json!({"command":request.command,"keep":kept}), if safe { 60 } else { 600 }).await {
        Ok(mut done) => { done["keep"] = json!(kept); Json(done).into_response() }
        Err(e) if e.to_string() == "took_too_long" => refuse(StatusCode::GATEWAY_TIMEOUT, if safe { "took_too_long" } else { "stopped_halfway" }),
        Err(e) => { tracing::warn!(error=?e, "assistant"); refuse(StatusCode::BAD_GATEWAY, "powershell_failed") }
    }
}

async fn install(State(core): State<Core>) -> Response {
    let assistant = core.assistant.clone();
    if !assistant.fetching() && !assistant.installed() {
        *assistant.trouble.lock().unwrap() = None;
        let own = assistant.clone();
        *assistant.fetching.lock().unwrap() = Some(tokio::spawn(async move {
            if let Err(e) = own.install().await {
                tracing::warn!(error=?e, "assistant download");
                *own.trouble.lock().unwrap() = Some(if e.to_string() == "wrong_file" { "wrong_file" } else { "download_failed" }.into());
            }
        }));
    }
    (StatusCode::ACCEPTED, Json(assistant.status(&core))).into_response()
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Choice { model: Option<PathBuf> }

async fn choose(State(core): State<Core>, Json(choice): Json<Choice>) -> Response {
    let fits = |p: &PathBuf| p.is_absolute() && p.is_file() && p.extension().is_some_and(|e| e.eq_ignore_ascii_case("gguf"));
    if choice.model.as_ref().is_some_and(|p| !fits(p)) { return refuse(StatusCode::BAD_REQUEST, "not_a_model"); }
    let settings = Settings { model: choice.model, ..core.assistant.settings() };
    let saved = std::fs::create_dir_all(&core.assistant.folder)
        .and_then(|_| std::fs::write(core.assistant.folder.join("settings.json"), serde_json::to_vec_pretty(&settings).unwrap_or_default()));
    if saved.is_err() { return refuse(StatusCode::INTERNAL_SERVER_ERROR, "cannot_save"); }
    core.assistant.unload("another model");
    Json(core.assistant.status(&core)).into_response()
}

/// Removes the download. Copies of overwritten files and the settings stay.
async fn remove(State(core): State<Core>) -> Response {
    let assistant = &core.assistant;
    let task = assistant.fetching.lock().unwrap().take();
    if let Some(task) = task { task.abort(); let _ = task.await; }
    assistant.unload("removed");
    tokio::time::sleep(Duration::from_millis(500)).await; // Windows lets go of the files a moment later.
    for part in [&ENGINE, &MODEL] {
        for name in [part.name.to_owned(), format!("{}.part", part.name)] { let _ = std::fs::remove_file(assistant.folder.join(name)); }
    }
    let _ = std::fs::remove_dir_all(assistant.folder.join(ENGINE_FOLDER));
    Json(assistant.status(&core)).into_response()
}

/// Frees the graphics memory when a game starts or nobody has asked for a while.
pub async fn watch(core: Core) -> Result<()> {
    let kept = core.assistant.folder.join("kept");
    let _ = tokio::task::spawn_blocking(move || {
        for old in std::fs::read_dir(kept).into_iter().flatten().flatten() {
            let made = old.file_name().to_string_lossy().parse::<i64>();
            if made.is_ok_and(|at| now() - at > 30 * 86_400_000) { let _ = std::fs::remove_dir_all(old.path()); }
        }
    }).await;
    loop {
        tokio::time::sleep(Duration::from_secs(1)).await;
        let Some(used) = core.assistant.engine.lock().unwrap().as_ref().map(|e| e.used) else { continue };
        if !playing(&core).is_null() { core.assistant.unload("a game runs"); continue; }
        let free = core.assistant.turn.available_permits() > 0;
        if free && used.elapsed() > Duration::from_secs(core.assistant.settings().idle_seconds) { core.assistant.unload("idle"); }
    }
}

async fn state(State(core): State<Core>, Extension(client): Extension<api::Client>) -> Response {
    let mut now = core.assistant.status(&core);
    if !client.owner() { now["folder"] = Value::Null; }
    Json(now).into_response()
}

pub fn routes() -> Router<Core> {
    Router::new()
        .route("/v1/assistant", get(state).post(install).put(choose).delete(remove))
        .route("/v1/assistant/ask", post(ask))
        .route("/v1/assistant/run", post(run))
}

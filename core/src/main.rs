#![windows_subsystem = "windows"]
use anyhow::{ensure, Result};
use serde_json::{json, Value};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::windows::named_pipe::ClientOptions;
use windows_sys::Win32::System::RemoteDesktop::ProcessIdToSessionId;

fn pipe_name() -> Result<String> {
    let mut session = 0;
    // Windows writes one DWORD to a live local variable.
    ensure!(unsafe { ProcessIdToSessionId(std::process::id(), &mut session) } != 0, "session lookup failed");
    Ok(format!(r"\\.\pipe\Luma.Agent.v1.{session}"))
}

async fn agent(request: Value) -> Result<Value> {
    let mut pipe = ClientOptions::new().open(pipe_name()?)?;
    let data = serde_json::to_vec(&request)?;
    ensure!(data.len() <= 16384, "oversize request");
    ensure!(pipe.write(&data).await? == data.len(), "short message");
    let mut buf = Vec::new();
    pipe.take(512 * 1024).read_to_end(&mut buf).await?;
    ensure!(buf.len() < 512 * 1024, "oversize reply");
    Ok(serde_json::from_slice(&buf)?)
}

#[tokio::main(worker_threads = 2)]
async fn main() -> Result<()> {
    let response = tokio::time::timeout(std::time::Duration::from_secs(5),
        agent(json!({"op":"snapshot","epoch":"","after":0}))).await??;
    ensure!(response["activity"]["epoch"].is_string(), "no session agent");
    Ok(())
}

#[test]
fn session_local_pipe() {
    assert!(pipe_name().unwrap().starts_with(r"\\.\pipe\Luma.Agent.v1."));
}

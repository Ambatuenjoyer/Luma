//! An auto-reset session event lets Search open the lighting panel through
//! the registry. No user text, access token or UI thread wait is involved.
use super::*;
use windows_sys::Win32::System::Threading::{CreateEventW, WaitForSingleObject, INFINITE};
use windows_sys::Win32::Foundation::{CloseHandle, WAIT_OBJECT_0};

pub fn connect(core: Core) -> std::io::Result<()> {
    output_events(core.clone())?;
    let runtime = tokio::runtime::Handle::current();
    std::thread::Builder::new().name("desktop".into()).spawn(move || {
        let name: Vec<_> = "Local\\Luma.Core.v1.LightingSettings\0".encode_utf16().collect();
        // One process-lifetime waiter. Default DACL, local Windows session,
        // fixed action. No pointer crosses the thread boundary.
        let event = unsafe { CreateEventW(std::ptr::null(), 0, 0, name.as_ptr()) };
        if event.is_null() {
            tracing::warn!("Desktop shortcut unavailable");
            return;
        }
        while unsafe { WaitForSingleObject(event, INFINITE) } == WAIT_OBJECT_0 {
            let cmd = commands::Command { op: commands::Op::Settings, id: None, audio_id: None, value: None, confirm: false };
            runtime.block_on(commands::execute(&core, cmd));
        }
        unsafe { CloseHandle(event); }
    })?;
    Ok(())
}

// Agent owns the form and global shortcuts. The wake-up carries no data.
// Only accept a single typed output command from the local session pipe.
fn output_events(core: Core) -> std::io::Result<()> {
    let runtime = tokio::runtime::Handle::current();
    std::thread::Builder::new().name("display-actions".into()).spawn(move || {
        let name: Vec<_> = "Local\\Luma.Core.v1.Displays\0".encode_utf16().collect();
        let event = unsafe { CreateEventW(std::ptr::null(), 0, 0, name.as_ptr()) };
        if event.is_null() {
            tracing::warn!("Display shortcut unavailable");
            return;
        }
        while unsafe { WaitForSingleObject(event, INFINITE) } == WAIT_OBJECT_0 {
            runtime.block_on(async {
                let Ok(Ok(reply))=tokio::time::timeout(Duration::from_secs(3),
                    agent(json!({"op":"outputs.take"}))).await else {return;};
                if !reply["ticket"].is_string() {core.output_refresh.notify_one();return;}
                let result = match serde_json::from_value::<commands::Command>(reply["command"].clone()) {
                    Ok(cmd) if cmd.op.output() && cmd.valid()=>commands::execute(&core,cmd).await,
                    _=>json!({"status":"failed","error":"invalid_action"}),
                };
                let _ = tokio::time::timeout(Duration::from_secs(3),agent(json!({
                    "op":"outputs.done","ticket":reply["ticket"],"result":result
                }))).await;
                core.output_refresh.notify_one();
            });
        }
        unsafe { CloseHandle(event); }
    })?;
    Ok(())
}

//! An auto-reset session event tells Core that Agent's display panel or one of
//! its shortcuts wants something. The wake-up carries no data: Core only accepts
//! a single typed output command from the local session pipe.
use super::*;
use windows_sys::Win32::System::Threading::{CreateEventW, WaitForSingleObject, INFINITE};
use windows_sys::Win32::Foundation::{CloseHandle, WAIT_OBJECT_0};

pub fn connect(core: Core) -> std::io::Result<()> {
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
                    Ok(cmd) if cmd.op.output() && cmd.valid()=>commands::execute(&core,cmd,true).await,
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

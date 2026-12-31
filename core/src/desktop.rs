//! An auto-reset session event lets Search open the lighting panel through
//! the registry. No user text, access token or UI thread wait is involved.
use super::*;
use windows_sys::Win32::System::Threading::{CreateEventW, WaitForSingleObject, INFINITE};
use windows_sys::Win32::Foundation::{CloseHandle, WAIT_OBJECT_0};

pub fn connect(core: Core) -> std::io::Result<()> {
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
            let cmd = commands::Command { op: commands::Op::Settings, id: None, confirm: false };
            runtime.block_on(commands::execute(&core, cmd));
        }
        unsafe { CloseHandle(event); }
    })?;
    Ok(())
}

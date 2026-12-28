//! Loads the Luma module into a XAML process and supervises it.
//! Uses InitializeXamlDiagnosticsEx (documented, xamlom.h) instead of Windhawk.
use super::*;
use std::{
    ptr::{null, null_mut},
    time::{Duration, Instant},
};
use windows_sys::{
    core::{GUID, HRESULT, PCWSTR},
    Win32::{
        Foundation::*,
        System::{
            Diagnostics::ToolHelp::*, LibraryLoader::*, Memory::*, Registry::*, Threading::*,
            WindowsProgramming::GetComputerNameW,
        },
        UI::WindowsAndMessaging::*,
    },
};

const TAP: GUID = GUID::from_u128(0x6d0b6e0c_3c1b_4b0e_9a53_7c1f4e2a8d11);
const TARGET: &str = "luma-xaml-target.exe";
const EXPLORER: &str = "explorer.exe";
const LAB: &str = "LUMA-XAML-LAB";
const BUILDS: [(&str, u32); 2] = [("26300", 9278), ("26300", 10253)];
/// Modules that already modify the taskbar. Two owners of one tree corrupt rollback.
const CONFLICTS: [&str; 4] = [
    "windhawk.dll",
    "startallbackx64.dll",
    "startallbackloaderx64.dll",
    "ep_taskbar.5.dll",
];
const CRASH_WINDOW: Duration = Duration::from_secs(60);
const CRASH_LIMIT: u32 = 2;
const WATCH_STOP: &str = "Local\\Luma.Watch.Stop";

fn w(s: &str) -> Vec<u16> {
    wide(OsStr::new(s))
}
struct Handle(HANDLE);
impl Drop for Handle {
    fn drop(&mut self) {
        unsafe { CloseHandle(self.0) };
    }
}
fn owned(h: HANDLE) -> Result<Handle> {
    if h.is_null() || h == INVALID_HANDLE_VALUE {
        return Err(std::io::Error::last_os_error().into());
    }
    Ok(Handle(h))
}
fn text(buf: &[u16]) -> String {
    String::from_utf16_lossy(&buf[..buf.iter().position(|c| *c == 0).unwrap_or(buf.len())])
}

fn processes() -> Result<Vec<(u32, String)>> {
    let snap = owned(unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) })?;
    let mut e = PROCESSENTRY32W {
        dwSize: size_of::<PROCESSENTRY32W>() as u32,
        ..Default::default()
    };
    let mut out = vec![];
    let mut more = unsafe { Process32FirstW(snap.0, &mut e) };
    while more != 0 {
        out.push((e.th32ProcessID, text(&e.szExeFile).to_lowercase()));
        more = unsafe { Process32NextW(snap.0, &mut e) };
    }
    Ok(out)
}
fn modules(pid: u32) -> Result<Vec<String>> {
    let snap = owned(unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid) })?;
    let mut e = MODULEENTRY32W {
        dwSize: size_of::<MODULEENTRY32W>() as u32,
        ..Default::default()
    };
    let mut out = vec![];
    let mut more = unsafe { Module32FirstW(snap.0, &mut e) };
    while more != 0 {
        out.push(text(&e.szModule).to_lowercase());
        more = unsafe { Module32NextW(snap.0, &mut e) };
    }
    Ok(out)
}
/// explorer.exe also hosts folder windows, so ask which process owns the shell.
fn find(name: &str) -> Result<Option<u32>> {
    if name == EXPLORER {
        let mut pid = 0;
        let shell = unsafe { FindWindowW(w("Shell_TrayWnd").as_ptr(), null()) };
        if !shell.is_null() {
            unsafe { GetWindowThreadProcessId(shell, &mut pid) };
        }
        return Ok((pid != 0).then_some(pid));
    }
    Ok(processes()?.into_iter().find(|p| p.1 == name).map(|p| p.0))
}

#[derive(Debug)]
struct Machine {
    computer: String,
    build: String,
    revision: u32,
    clean_boot: bool,
}
fn machine() -> Result<Machine> {
    let key = w("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
    let read = |name: &str, flags, p: *mut u16, mut size: u32| -> Result<()> {
        let n = w(name);
        match unsafe {
            RegGetValueW(
                HKEY_LOCAL_MACHINE,
                key.as_ptr(),
                n.as_ptr(),
                flags,
                null_mut(),
                p.cast(),
                &mut size,
            )
        } {
            0 => Ok(()),
            e => Err(format!("Cannot read {name}: {e}").into()),
        }
    };
    let mut build = [0u16; 32];
    read("CurrentBuild", RRF_RT_REG_SZ, build.as_mut_ptr(), 64)?;
    let mut revision = 0u32;
    read("UBR", RRF_RT_REG_DWORD, (&mut revision as *mut u32).cast(), 4)?;
    let (mut name, mut n) = ([0u16; 32], 32);
    if unsafe { GetComputerNameW(name.as_mut_ptr(), &mut n) } == 0 {
        return Err(std::io::Error::last_os_error().into());
    }
    Ok(Machine {
        computer: text(&name),
        build: text(&build),
        revision,
        clean_boot: unsafe { GetSystemMetrics(SM_CLEANBOOT) } != 0,
    })
}
/// Refuses before anything is loaded. The module repeats the check in-process.
fn gate(process: &str, m: &Machine, loaded: &[String]) -> Result<()> {
    if process == TARGET {
        return Ok(());
    }
    if process != EXPLORER {
        return Err(format!("{process} is not a supported target").into());
    }
    if let Some(c) = loaded.iter().find(|l| CONFLICTS.contains(&l.as_str())) {
        return Err(format!("{c} already modifies this Explorer").into());
    }
    if m.computer != LAB {
        return Err(format!("Explorer support is limited to the {LAB} guest").into());
    }
    if !BUILDS.contains(&(m.build.as_str(), m.revision)) {
        return Err(format!("Unverified Windows build {}.{}", m.build, m.revision).into());
    }
    if m.clean_boot {
        return Err("Windows is in Safe Mode".into());
    }
    Ok(())
}

fn payload(t: &Theme) -> Result<String> {
    t.validate()?;
    Ok(format!(
        "v1;surface={:06X};accent={:06X};inactive={:06X};alpha={};radius={};border={}",
        rgb(&t.surface)?,
        rgb(&t.accent)?,
        rgb(&t.inactive)?,
        (u32::from(t.opacity) * 255 + 50) / 100,
        t.radius,
        t.border
    ))
}

#[derive(Clone, Copy, Debug, Default, Serialize)]
#[repr(C)]
struct Status {
    state: i32,
    styled: i32,
    errors: i32,
    threads: i32,
}
const ATTACHED: i32 = 2;
const DETACHED: i32 = 4;
fn status(pid: u32) -> Option<Status> {
    unsafe {
        let map = OpenFileMappingW(FILE_MAP_READ, 0, w(&format!("Local\\Luma.Status.{pid}")).as_ptr());
        let map = owned(map).ok()?;
        let view = MapViewOfFile(map.0, FILE_MAP_READ, 0, 0, size_of::<Status>());
        if view.Value.is_null() {
            return None;
        }
        let s = std::ptr::read_volatile(view.Value.cast::<Status>());
        UnmapViewOfFile(view);
        Some(s)
    }
}
fn wait_state(pid: u32, want: i32) -> Result<Status> {
    let start = Instant::now();
    loop {
        let s = status(pid);
        match s {
            Some(s) if s.state == want => return Ok(s),
            Some(s) if s.state == 3 => return Err("The module refused this process".into()),
            Some(s) if s.state == 5 => return Err("The module reported a failure".into()),
            _ if start.elapsed() > Duration::from_secs(10) => {
                return Err(format!("Timed out waiting for the module: {s:?}").into())
            }
            _ => std::thread::sleep(Duration::from_millis(50)),
        }
    }
}

type Initialize =
    unsafe extern "system" fn(PCWSTR, u32, PCWSTR, PCWSTR, GUID, PCWSTR) -> HRESULT;
fn attach(pid: u32, tap: &Path, t: &Theme) -> Result<Status> {
    let name = processes()?
        .into_iter()
        .find(|p| p.0 == pid)
        .ok_or("No such process")?
        .1;
    gate(&name, &machine()?, &modules(pid)?)?;
    if matches!(status(pid), Some(s) if s.state <= ATTACHED) {
        return Err("Already attached. Detach first".into());
    }
    let tap = std::path::absolute(tap)?;
    if !tap.is_file() {
        return Err(format!("Missing module {}", tap.display()).into());
    }
    let init: Initialize = unsafe {
        let xaml = LoadLibraryExW(
            w("Windows.UI.Xaml.dll").as_ptr(),
            null_mut(),
            LOAD_LIBRARY_SEARCH_SYSTEM32,
        );
        if xaml.is_null() {
            return Err(std::io::Error::last_os_error().into());
        }
        std::mem::transmute::<unsafe extern "system" fn() -> isize, Initialize>(
            GetProcAddress(xaml, c"InitializeXamlDiagnosticsEx".as_ptr().cast())
                .ok_or("XAML diagnostics API unavailable")?,
        )
    };
    let data = w(&payload(t)?);
    let path = wide(tap.as_os_str());
    let empty = w("");
    // Each XAML core owns one numbered endpoint. Try until one exists.
    let mut hr = 0;
    for i in 1..=64 {
        let end = w(&format!("VisualDiagConnection{i}"));
        hr = unsafe {
            init(end.as_ptr(), pid, empty.as_ptr(), path.as_ptr(), TAP, data.as_ptr())
        };
        if hr as u32 != 0x8007_0490 {
            break;
        }
    }
    if hr < 0 {
        return Err(format!("XAML diagnostics failed: {hr:#010x}").into());
    }
    wait_state(pid, ATTACHED)
}
fn signal(name: &str) -> bool {
    unsafe {
        match owned(OpenEventW(EVENT_MODIFY_STATE, 0, w(name).as_ptr())) {
            Ok(e) => SetEvent(e.0) != 0,
            Err(_) => false,
        }
    }
}
fn detach(pid: u32) -> Result<Status> {
    if !signal(&format!("Local\\Luma.Stop.{pid}")) {
        return Err("Luma is not attached to this process".into());
    }
    wait_state(pid, DETACHED)
}
/// Ends a running supervisor, which detaches first. Harmless when none runs.
pub fn stop_watch() -> bool {
    signal(WATCH_STOP)
}

/// Consecutive early exits after attaching. A long healthy run clears the count.
fn crashes(previous: u32, lived: Duration) -> u32 {
    if lived < CRASH_WINDOW {
        previous + 1
    } else {
        0
    }
}
fn log(message: &str) {
    let line = format!(
        "{} {message}\n",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_secs())
    );
    print!("{line}");
    if let Ok(mut f) = fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open("local/runtime.log")
    {
        let _ = f.write_all(line.as_bytes());
    }
}
/// Attaches, sleeps until the process exits or a stop is requested, re-attaches
/// after a restart, and turns on safe mode when the shell keeps dying early.
fn watch(name: &str, tap: &Path) -> Result<()> {
    let stop = unsafe { CreateEventW(null(), 1, 0, w(WATCH_STOP).as_ptr()) };
    let existed = unsafe { GetLastError() } == ERROR_ALREADY_EXISTS;
    let stop = owned(stop)?;
    if existed {
        return Err("Another Luma supervisor is running".into());
    }
    let mut failures = 0;
    loop {
        // Explorer takes a moment to return, so poll only while it is missing.
        let begin = Instant::now();
        let pid = loop {
            if let Some(p) = find(name)? {
                break p;
            }
            if begin.elapsed() > Duration::from_secs(60) {
                return Err(format!("{name} did not come back").into());
            }
            if unsafe { WaitForSingleObject(stop.0, 500) } == WAIT_OBJECT_0 {
                return Ok(());
            }
        };
        let process = owned(unsafe { OpenProcess(PROCESS_SYNCHRONIZE, 0, pid) })?;
        let theme = {
            let _lock = lock()?;
            load()?.current()?.clone()
        };
        let since = Instant::now();
        match attach(pid, tap, &theme) {
            Ok(s) => log(&format!("attached pid={pid} styled={}", s.styled)),
            // A process that died during attach counts as a crash below.
            Err(e) if unsafe { WaitForSingleObject(process.0, 1000) } != WAIT_OBJECT_0 => {
                log(&format!("attach refused or failed pid={pid}: {e}"));
                return Err(e);
            }
            Err(e) => log(&format!("process died during attach pid={pid}: {e}")),
        }
        let handles = [stop.0, process.0];
        match unsafe { WaitForMultipleObjects(2, handles.as_ptr(), 0, INFINITE) } {
            WAIT_OBJECT_0 => {
                let s = detach(pid)?;
                log(&format!("detached pid={pid} styled={} errors={}", s.styled, s.errors));
                return Ok(());
            }
            1 => {}
            _ => return Err(std::io::Error::last_os_error().into()),
        }
        failures = crashes(failures, since.elapsed());
        log(&format!("{name} exited pid={pid} early_exits={failures}"));
        if failures >= CRASH_LIMIT {
            let _lock = lock()?;
            let mut s = load()?;
            s.change("safe", None)?;
            save(&s)?;
            log("safe mode enabled after repeated early exits");
            return Err("Safe mode enabled: the shell kept exiting after Luma attached".into());
        }
    }
}

pub fn run(cmd: &str, args: &[String]) -> Result<()> {
    let beside = std::env::current_exe()?.with_file_name("luma-tap.dll");
    let tap = args.get(1).map_or(beside.as_path(), Path::new);
    let target = args.first().map_or(EXPLORER, String::as_str).to_lowercase();
    if cmd == "watch" {
        return watch(&target, tap);
    }
    let pid = match target.parse() {
        Ok(pid) => pid,
        Err(_) => find(&target)?.ok_or("Target is not running")?,
    };
    let s = match cmd {
        "attach" => {
            let theme = {
                let _lock = lock()?;
                load()?.current()?.clone()
            };
            attach(pid, tap, &theme)?
        }
        "detach" => detach(pid)?,
        _ => status(pid).ok_or("Luma has not been loaded into this process")?,
    };
    println!("{}", serde_json::to_string(&s)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn lab() -> Machine {
        Machine {
            computer: LAB.into(),
            build: "26300".into(),
            revision: 9278,
            clean_boot: false,
        }
    }
    #[test]
    fn gate_is_closed_by_default() {
        assert!(gate(EXPLORER, &lab(), &[]).is_ok());
        for bad in [
            Machine { computer: "MAIN".into(), ..lab() },
            Machine { revision: 9279, ..lab() },
            Machine { build: "26200".into(), ..lab() },
            Machine { clean_boot: true, ..lab() },
        ] {
            assert!(gate(EXPLORER, &bad, &[]).is_err());
        }
        assert!(gate(EXPLORER, &lab(), &["windhawk.dll".into()]).is_err());
        assert!(gate("notepad.exe", &lab(), &[]).is_err());
    }
    #[test]
    fn gate_matches_native_module() {
        let native = include_str!("../native/lab.hpp");
        assert!(native.contains(LAB));
        for (build, revision) in BUILDS {
            assert!(native.contains(&format!("build==L\"{build}\"")));
            assert!(native.contains(&format!("revision=={revision}")));
        }
        assert_eq!(native.matches("revision==").count(), BUILDS.len());
    }
    #[test]
    fn crash_policy() {
        let quick = Duration::from_secs(5);
        assert_eq!(crashes(crashes(0, quick), quick), CRASH_LIMIT);
        assert_eq!(crashes(1, CRASH_WINDOW), 0);
    }
}

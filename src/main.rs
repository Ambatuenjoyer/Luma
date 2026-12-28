use serde::{Deserialize, Serialize};
use std::{ffi::OsStr, fs, io::Write, os::windows::ffi::OsStrExt, path::Path};
use windows_sys::Win32::Storage::FileSystem::*;
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
mod dwm;
mod native;
mod runtime;

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
struct Theme {
    schema: u8,
    name: String,
    surface: String,
    text: String,
    accent: String,
    inactive: String,
    wallpaper_accent: bool,
    opacity: u8,
    blur: u8,
    radius: u8,
    border: u8,
    gap: u8,
    padding: u8,
    font: String,
    font_size: u8,
    animation_ms: u16,
}
fn rgb(s: &str) -> Result<u32> {
    if s.len() != 7 || !s.starts_with('#') || !s.as_bytes()[1..].iter().all(u8::is_ascii_hexdigit) {
        return Err("Expected #RRGGBB".into());
    }
    Ok(u32::from_str_radix(&s[1..], 16)?)
}
fn luminance(s: &str) -> Result<f64> {
    let [_, r, g, b] = rgb(s)?.to_be_bytes();
    let f = |v: u8| {
        let v = v as f64 / 255.;
        if v <= 0.04045 {
            v / 12.92
        } else {
            ((v + 0.055) / 1.055).powf(2.4)
        }
    };
    Ok(0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b))
}
impl Theme {
    fn validate(&self) -> Result<()> {
        let a = luminance(&self.text)?;
        let b = luminance(&self.surface)?;
        rgb(&self.accent)?;
        rgb(&self.inactive)?;
        if (a.max(b) + 0.05) / (a.min(b) + 0.05) < 4.5 {
            return Err("Insufficient text contrast".into());
        }
        if self.schema != 1
            || self.opacity > 100
            || self.opacity < 50
            || self.blur > 80
            || self.radius > 40
            || self.border > 8
            || self.gap > 64
            || self.padding > 48
            || !(9..=32).contains(&self.font_size)
            || self.animation_ms > 1000
            || [&self.font, &self.name]
                .iter()
                .any(|s| s.trim().is_empty() || s.len() > 80 || s.chars().any(char::is_control))
        {
            return Err("Unsupported theme or out-of-range token".into());
        }
        Ok(())
    }
    fn resolve(mut self, bytes: &[u8]) -> Result<Self> {
        self.validate()?;
        if self.wallpaper_accent {
            if bytes.len() != 64 * 36 * 3 {
                return Err("Run palette.ps1 first".into());
            }
            let mut bins = [[0u32; 4]; 512];
            for p in bytes.as_chunks::<3>().0 {
                let hi = *p.iter().max().unwrap();
                let lo = *p.iter().min().unwrap();
                if hi < 60 || hi - lo < 24 {
                    continue;
                }
                let i = p.iter().fold(0usize, |v, c| v * 8 + (*c as usize >> 5));
                bins[i][3] += 1;
                for j in 0..3 {
                    bins[i][j] += p[j] as u32;
                }
            }
            if let Some([r, g, b, n]) = bins.into_iter().filter(|v| v[3] > 0).max_by_key(|v| v[3]) {
                let c = |v: u32| (v / n * 4 + 255) / 5;
                let accent = format!("#{:02X}{:02X}{:02X}", c(r), c(g), c(b));
                if (luminance(&accent)? + 0.05) / (luminance(&self.surface)? + 0.05) >= 3. {
                    self.accent = accent;
                }
            }
        }
        Ok(self)
    }
}
#[derive(Default, Serialize, Deserialize, Clone, PartialEq, Debug)]
#[serde(deny_unknown_fields)]
struct State {
    active: Option<Theme>,
    previous: Option<Theme>,
    safe: bool,
}
impl State {
    fn change(&mut self, cmd: &str, t: Option<Theme>) -> Result<()> {
        match cmd {
            "stage" => {
                let t = t.ok_or("Missing theme")?;
                t.validate()?;
                if self.active.as_ref() != Some(&t) {
                    self.previous = self.active.replace(t);
                }
            }
            "rollback" => std::mem::swap(&mut self.active, &mut self.previous),
            "safe" => self.safe = true,
            "resume" => self.safe = false,
            _ => return Err("Unknown state operation".into()),
        }
        Ok(())
    }
    fn current(&self) -> Result<&Theme> {
        if self.safe {
            return Err("Safe mode enabled".into());
        }
        self.active.as_ref().ok_or("No staged theme".into())
    }
}
fn wide(s: &OsStr) -> Vec<u16> {
    s.encode_wide().chain([0]).collect()
}
fn atomic(path: &Path, bytes: &[u8]) -> Result<()> {
    let tmp = path.with_extension(format!("{}.tmp", std::process::id()));
    let mut f = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp)?;
    f.write_all(bytes)?;
    f.sync_all()?;
    drop(f);
    if unsafe {
        MoveFileExW(
            wide(tmp.as_os_str()).as_ptr(),
            wide(path.as_os_str()).as_ptr(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH,
        )
    } == 0
    {
        return Err(std::io::Error::last_os_error().into());
    }
    Ok(())
}
const STATE: &str = "local/state.json";
/// Exclusive while held. The supervisor takes it only for short reads and writes.
fn lock() -> Result<fs::File> {
    fs::create_dir_all("local")?;
    for _ in 0..40 {
        match std::os::windows::fs::OpenOptionsExt::share_mode(
            fs::OpenOptions::new()
                .create(true)
                .write(true)
                .truncate(false),
            0,
        )
        .open("local/state.lock")
        {
            // ERROR_SHARING_VIOLATION
            Err(e) if e.raw_os_error() == Some(32) => {
                std::thread::sleep(std::time::Duration::from_millis(50))
            }
            other => return Ok(other?),
        }
    }
    Err("Luma state is locked by another process".into())
}
fn load() -> Result<State> {
    let path = Path::new(STATE);
    let s: State = if path.try_exists()? {
        serde_json::from_slice(&fs::read(path)?)?
    } else {
        State::default()
    };
    for t in s.active.iter().chain(s.previous.iter()) {
        t.validate()?
    }
    Ok(s)
}
fn save(s: &State) -> Result<()> {
    atomic(Path::new(STATE), &serde_json::to_vec_pretty(s)?)
}
fn main() -> Result<()> {
    let args: Vec<_> = std::env::args().skip(1).collect();
    let cmd = args.first().map(String::as_str).unwrap_or("status");
    match cmd {
        "timing" => return dwm::timing(),
        "attach" | "detach" | "loaded" | "watch" => return runtime::run(cmd, &args[1..]),
        "stop" => {
            println!("supervisor stopped: {}", runtime::stop_watch());
            return Ok(());
        }
        _ => {}
    }
    let _lock = lock()?;
    let mut s = load()?;
    match cmd {
        "stage" | "safe" | "resume" | "rollback" => {
            let t = if cmd == "stage" {
                let t: Theme =
                    serde_json::from_slice(&fs::read(args.get(1).ok_or("stage <file.json>")?)?)?;
                Some(t.resolve(&fs::read("local/wallpaper.rgb").unwrap_or_default())?)
            } else {
                None
            };
            s.change(cmd, t)?;
            save(&s)?;
            if cmd == "safe" {
                runtime::stop_watch();
            }
        }
        "native" => {
            atomic(
                Path::new("local/theme.hpp"),
                native::header(s.current()?)?.as_bytes(),
            )?;
            return Ok(());
        }
        "probe" => return dwm::probe(s.current()?),
        "export" => {
            println!("{}", serde_json::to_string_pretty(s.current()?)?);
            return Ok(());
        }
        "status" => {}
        _ => {
            return Err(
                "Use stage <file>, export, native, status, rollback, safe, resume, probe, timing, attach, detach, loaded, watch or stop"
                    .into(),
            )
        }
    }
    println!("{}", serde_json::to_string_pretty(&s)?);
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    fn theme() -> Theme {
        serde_json::from_str(include_str!("../themes/fjord.json")).unwrap()
    }
    #[test]
    fn recovery() {
        let mut s = State::default();
        s.change("stage", Some(theme())).unwrap();
        s.change("safe", None).unwrap();
        assert!(s.current().is_err());
        s.change("resume", None).unwrap();
        assert_eq!(s.current().unwrap(), &theme());
        s.change("rollback", None).unwrap();
        assert!(s.current().is_err());
    }
    #[test]
    fn invalid() {
        let mut t = theme();
        t.opacity = 101;
        assert!(t.validate().is_err());
        t.opacity = 80;
        t.text = t.surface.clone();
        assert!(t.validate().is_err());
        assert!(rgb("#zzabcd").is_err());
    }
    #[test]
    fn palette() {
        let mut t = theme();
        t.wallpaper_accent = true;
        assert_eq!(t.clone().resolve(&[0; 6912]).unwrap(), t);
        assert_eq!(
            t.resolve(&[0, 200, 255].repeat(2304)).unwrap().accent,
            "#33D3FF"
        );
    }
    #[test]
    fn replace() {
        let p = std::env::temp_dir().join(format!(
            "luma-{}-{}.json",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        atomic(&p, b"first").unwrap();
        atomic(&p, b"second").unwrap();
        assert_eq!(fs::read(&p).unwrap(), b"second");
        fs::remove_file(p).unwrap();
    }
}

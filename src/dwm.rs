use super::*;
use std::ptr::null_mut;
use windows_sys::Win32::{Graphics::Dwm::*, UI::WindowsAndMessaging::*};
fn check(hr: i32) -> Result<()> {
    if hr < 0 {
        return Err(format!("DWM HRESULT {hr:#x}").into());
    }
    Ok(())
}
fn sample() -> Result<DWM_TIMING_INFO> {
    let mut t = DWM_TIMING_INFO {
        cbSize: std::mem::size_of::<DWM_TIMING_INFO>() as u32,
        ..Default::default()
    };
    check(unsafe { DwmGetCompositionTimingInfo(null_mut(), &mut t) })?;
    Ok(t)
}
pub fn timing() -> Result<()> {
    let a = sample()?;
    let start = std::time::Instant::now();
    std::thread::sleep(std::time::Duration::from_secs(5));
    let b = sample()?;
    println!(
        "{}",
        serde_json::json!({"seconds":start.elapsed().as_secs_f64(),"refresh_delta":b.cRefresh.checked_sub(a.cRefresh),"frame_delta":b.cFrame.checked_sub(a.cFrame),"dropped_delta":b.cFramesDropped.checked_sub(a.cFramesDropped),"missed_delta":b.cFramesMissed.checked_sub(a.cFramesMissed)})
    );
    Ok(())
}
struct Window(windows_sys::Win32::Foundation::HWND);
impl Drop for Window {
    fn drop(&mut self) {
        unsafe {
            DestroyWindow(self.0);
        }
    }
}
impl Window {
    fn read(&self, id: i32) -> Result<u32> {
        let mut v = 0u32;
        check(unsafe { DwmGetWindowAttribute(self.0, id as u32, (&mut v as *mut u32).cast(), 4) })?;
        Ok(v)
    }
    fn set(&self, id: i32, v: u32) -> Result<()> {
        check(unsafe { DwmSetWindowAttribute(self.0, id as u32, (&v as *const u32).cast(), 4) })
    }
}
fn color(s: &str) -> Result<u32> {
    let [_, r, g, b] = rgb(s)?.to_be_bytes();
    Ok(u32::from_le_bytes([r, g, b, 0]))
}
pub fn probe(t: &Theme) -> Result<()> {
    let h = unsafe {
        CreateWindowExW(
            WS_EX_TOOLWINDOW,
            wide(OsStr::new("STATIC")).as_ptr(),
            wide(OsStr::new("Luma DWM test")).as_ptr(),
            WS_OVERLAPPEDWINDOW,
            100,
            100,
            480,
            320,
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
        )
    };
    if h.is_null() {
        return Err(std::io::Error::last_os_error().into());
    }
    let w = Window(h);
    for (id, new) in [
        (DWMWA_BORDER_COLOR, color(&t.accent)?),
        (DWMWA_CAPTION_COLOR, color(&t.surface)?),
        (DWMWA_TEXT_COLOR, color(&t.text)?),
        (
            DWMWA_WINDOW_CORNER_PREFERENCE,
            match t.radius {
                0 => 1,
                1..=6 => 3,
                _ => 2,
            },
        ),
        (DWMWA_USE_IMMERSIVE_DARK_MODE, 1),
    ] {
        let Ok(old) = w.read(id) else {
            w.set(id, new)?;
            println!("Attribute {id}: setter accepted, no readback. Test HWND will be destroyed.");
            continue;
        };
        w.set(id, new)?;
        let observed = w.read(id);
        w.set(id, old)?;
        if observed? != new || w.read(id)? != old {
            return Err(format!("Attribute {id} failed verification").into());
        }
        println!("Attribute {id}: applied, verified, restored");
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn win32_order() {
        assert_eq!(color("#10A0FF").unwrap(), 0xFFA010);
    }
}

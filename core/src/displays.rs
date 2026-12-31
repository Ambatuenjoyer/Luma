use std::path::PathBuf;

pub fn directory() -> PathBuf {
    PathBuf::from(std::env::var_os("LOCALAPPDATA").expect("checked by Core at launch"))
        .join("Luma/core/displays")
}

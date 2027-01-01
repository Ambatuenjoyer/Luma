//! Installed Steam games, read from Steam's own library files. Launching goes
//! through steam.exe with a number that has to be in that list.
use super::*;
use std::collections::HashSet;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, PartialEq, serde::Serialize)]
pub struct Game {
    pub id: String,
    pub name: String,
    pub source: &'static str,
}

// Steam's text format: quoted strings, one pair per line. Enough for flat values.
fn pairs(text: &str) -> impl Iterator<Item = (String, String)> + '_ {
    text.lines().filter_map(|line| {
        let mut parts = vec![];
        let mut current: Option<String> = None;
        let mut chars = line.chars();
        while let Some(c) = chars.next() {
            match (c, current.as_mut()) {
                ('"', None) => current = Some(String::new()),
                ('"', Some(_)) => parts.push(current.take().unwrap()),
                ('\\', Some(s)) => s.extend(chars.next()),
                (c, Some(s)) => s.push(c),
                _ => {}
            }
        }
        match <[String; 2]>::try_from(parts) {
            Ok([key, value]) => Some((key.to_lowercase(), value)),
            Err(_) => None,
        }
    })
}

fn manifest(text: &str) -> Option<Game> {
    let (mut id, mut name, mut flags) = (None, None, 0u32);
    for (key, value) in pairs(text) {
        match key.as_str() {
            "appid" if id.is_none() => id = value.parse::<u32>().ok(),
            "name" if name.is_none() => name = Some(value),
            "stateflags" => flags = value.parse().unwrap_or(0),
            _ => {}
        }
    }
    let (id, name) = (id?, name?);
    // 4 is fully installed. 228980 holds shared redistributables, not a game.
    let tool = id == 228980 || name.starts_with("Proton ") || name.starts_with("Steam Linux Runtime");
    (flags & 4 != 0 && !tool).then(|| Game {
        id: format!("steam-{id}"),
        name,
        source: "steam",
    })
}

#[derive(Debug)]
pub struct Build {
    pub id: String,
    pub name: String,
    pub build: String,
    /// In seconds since 1970, 0 when Steam does not say.
    pub updated: i64,
}

/// Which version of each game is installed.
pub fn builds() -> Vec<Build> {
    let Some(root) = steam("SteamPath") else { return vec![] };
    let mut all = vec![];
    manifests(&root, |text| {
        let Some(game) = manifest(text) else { return };
        let value = |k: &str| pairs(text).find(|p| p.0 == k).map(|p| p.1);
        if let Some(build) = value("buildid") {
            all.push(Build { id: game.id, name: game.name, build, updated: value("lastupdated").and_then(|v| v.parse().ok()).unwrap_or(0) });
        }
    });
    all
}

fn installed(root: &Path) -> Vec<Game> {
    let mut seen = HashSet::new();
    let mut games = vec![];
    manifests(root, |text| {
        if let Some(game) = manifest(text) {
            if seen.insert(game.id.clone()) {
                games.push(game);
            }
        }
    });
    games.sort_by_key(|g| g.name.to_lowercase());
    games
}

fn manifests(root: &Path, mut take: impl FnMut(&str)) {
    let mut libraries = vec![root.to_path_buf()];
    if let Ok(text) = std::fs::read_to_string(root.join("steamapps/libraryfolders.vdf")) {
        libraries.extend(pairs(&text).filter(|(k, _)| k == "path").map(|(_, v)| PathBuf::from(v)));
    }
    for library in libraries {
        let Ok(files) = std::fs::read_dir(library.join("steamapps")) else {
            continue; // A drive that is not plugged in.
        };
        for file in files.flatten() {
            let name = file.file_name().to_string_lossy().into_owned();
            if !name.starts_with("appmanifest_") || !name.ends_with(".acf") {
                continue;
            }
            // Names can hold bytes of an older code page. One of those must not hide a game.
            let Ok(bytes) = std::fs::read(file.path()) else {
                continue;
            };
            take(&String::from_utf8_lossy(&bytes));
        }
    }
}

/// What a person calls the game at this path: Steam's name for it with its id, else its folder in a shop's library.
pub fn find(path: &str) -> Option<(String, Option<String>)> {
    let flat = path.replace('/', "\\");
    let small = flat.to_ascii_lowercase();
    for library in [r"\steamapps\common\", r"\gog galaxy\games\", r"\gog games\", r"\epic games\", r"\xboxgames\", r"\ea games\",
        r"\origin games\", r"\riot games\", r"\rockstar games\", r"\ubisoft game launcher\games\", r"\amazon games\library\", r"\itch\apps\"] {
        let Some(at) = small.find(library) else { continue };
        let folder = flat[at + library.len()..].split('\\').next().filter(|f| !f.is_empty() && !f.to_lowercase().ends_with(".exe"))?;
        if library.starts_with(r"\steamapps") {
            for file in std::fs::read_dir(&flat[..at + r"\steamapps".len()]).into_iter().flatten().flatten() {
                let name = file.file_name().to_string_lossy().into_owned();
                if !name.starts_with("appmanifest_") || !name.ends_with(".acf") {
                    continue;
                }
                let text = String::from_utf8_lossy(&std::fs::read(file.path()).unwrap_or_default()).into_owned();
                let value = |key: &str| pairs(&text).find(|(k, _)| k == key).map(|(_, v)| v);
                if value("installdir").is_some_and(|dir| dir.eq_ignore_ascii_case(folder)) {
                    let id = value("appid").and_then(|id| id.parse::<u32>().ok()).map(|id| format!("steam-{id}"));
                    return value("name").map(|name| (name, id));
                }
            }
        }
        return Some((folder.to_string(), None));
    }
    // Minecraft is a program for Java, which would give its own name.
    let java = small.ends_with(r"\javaw.exe") || small.ends_with(r"\java.exe");
    let minecraft = [r"\.minecraft\", r"\minecraft launcher\", r"\microsoft.4297127d64ec6"].iter().any(|p| small.contains(p));
    (java && minecraft).then(|| ("Minecraft".into(), None))
}

fn steam(value: &str) -> Option<PathBuf> {
    use windows::core::HSTRING;
    use windows::Win32::System::Registry::{RegGetValueW, HKEY_CURRENT_USER, RRF_RT_REG_SZ};
    let mut buffer = [0u16; 1024];
    let mut size = std::mem::size_of_val(&buffer) as u32;
    // Windows writes at most `size` bytes and ends the text with a zero.
    let result = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            &HSTRING::from(r"Software\Valve\Steam"),
            &HSTRING::from(value),
            RRF_RT_REG_SZ,
            None,
            Some(buffer.as_mut_ptr().cast()),
            Some(&mut size),
        )
    };
    let end = buffer.iter().position(|c| *c == 0)?;
    (result.is_ok() && end > 0).then(|| PathBuf::from(String::from_utf16_lossy(&buffer[..end]).replace('/', "\\")))
}

pub fn list() -> Vec<Game> {
    steam("SteamPath").map(|root| installed(&root)).unwrap_or_default()
}

/// Steam's own copy of a game's picture: "wide" or "tall". Its place has changed over the years.
pub fn art(id: &str, kind: &str) -> Option<Vec<u8>> {
    art_in(&steam("SteamPath")?.join("appcache").join("librarycache"), id, kind)
}

fn art_in(cache: &Path, id: &str, kind: &str) -> Option<Vec<u8>> {
    let number = id.strip_prefix("steam-")?.parse::<u32>().ok()?;
    let names: &[&str] = match kind {
        "wide" => &["library_hero.jpg"],
        "tall" => &["library_600x900.jpg", "library_capsule.jpg"],
        _ => return None,
    };
    let own = cache.join(number.to_string());
    let deeper = std::fs::read_dir(&own).into_iter().flatten().flatten().map(|e| e.path()).filter(|p| p.is_dir());
    let folders: Vec<_> = std::iter::once(own.clone()).chain(deeper).collect();
    let mut places = folders.iter().flat_map(|f| names.iter().map(|n| f.join(n))).chain(names.iter().map(|n| cache.join(format!("{number}_{n}"))));
    let file = places.find(|p| p.metadata().is_ok_and(|m| m.is_file() && m.len() > 0 && m.len() < 8 << 20))?;
    std::fs::read(file).ok()
}

pub fn launch(id: &str) -> Value {
    let Some(number) = id.strip_prefix("steam-").and_then(|n| n.parse::<u32>().ok()) else {
        return json!({"error":"unknown_game"});
    };
    if !list().iter().any(|g| g.id == id) {
        return json!({"error":"unknown_game"});
    }
    let Some(program) = steam("SteamExe").filter(|p| p.is_absolute() && p.is_file()) else {
        return json!({"error":"steam_missing"});
    };
    match std::process::Command::new(&program)
        .args(["-applaunch", &number.to_string()])
        .current_dir(program.parent().unwrap())
        .spawn()
    {
        // Steam decides from here. The game.started event tells when it really runs.
        Ok(_) => json!({"requested":true}),
        Err(_) => json!({"error":"steam_failed"}),
    }
}

#[test]
fn reads_steam_libraries() {
    let root = std::env::temp_dir().join(format!("luma-steam-{}", db::secret().unwrap()));
    let other = root.join("other");
    std::fs::create_dir_all(root.join("steamapps")).unwrap();
    std::fs::create_dir_all(other.join("steamapps")).unwrap();
    let escaped = other.to_string_lossy().replace('\\', "\\\\");
    std::fs::write(
        root.join("steamapps/libraryfolders.vdf"),
        format!("\"libraryfolders\"\n{{\n\t\"0\"\n\t{{\n\t\t\"path\"\t\t\"{escaped}\"\n\t\t\"label\"\t\"\"\n\t}}\n}}"),
    )
    .unwrap();
    let app = |id: u32, name: &str, flags: u32| {
        format!("\"AppState\"\n{{\n\t\"appid\"\t\"{id}\"\n\t\"name\"\t\"{name}\"\n\t\"StateFlags\"\t\"{flags}\"\n}}")
    };
    for (folder, id, name, flags) in [
        (&root, 10, "Zed \\\"Quoted\\\"", 4),
        (&other, 20, "alpha", 6),
        (&other, 30, "Half downloaded", 1026),
        (&root, 228980, "Steamworks Common Redistributables", 4),
    ] {
        std::fs::write(folder.join(format!("steamapps/appmanifest_{id}.acf")), app(id, name, flags)).unwrap();
    }
    let names: Vec<_> = installed(&root).into_iter().map(|g| (g.id, g.name)).collect();
    std::fs::remove_dir_all(&root).unwrap();
    assert_eq!(names, [("steam-20".into(), "alpha".into()), ("steam-10".to_string(), "Zed \"Quoted\"".to_string())]);
}

#[test]
fn finds_steams_pictures() {
    let root = std::env::temp_dir().join(format!("luma-art-{}", db::secret().unwrap()));
    std::fs::create_dir_all(root.join("20/abcdef")).unwrap();
    std::fs::write(root.join("10_library_hero.jpg"), "old").unwrap();
    std::fs::write(root.join("20/abcdef/library_hero.jpg"), "new").unwrap();
    std::fs::write(root.join("20/library_600x900.jpg"), "tall").unwrap();
    let get = |id: &str, kind: &str| art_in(&root, id, kind).map(|d| String::from_utf8(d).unwrap());
    let found = [get("steam-10", "wide"), get("steam-20", "wide"), get("steam-20", "tall"), get("steam-10", "tall"), get("steam-..", "wide"), get("steam-20", "logo")];
    std::fs::remove_dir_all(&root).unwrap();
    assert_eq!(found, [Some("old".into()), Some("new".into()), Some("tall".into()), None, None, None]);
}

#[test]
fn names_a_game_by_its_folder() {
    let root = std::env::temp_dir().join(format!("luma-title-{}", db::secret().unwrap()));
    let apps = root.join("steamapps");
    std::fs::create_dir_all(&apps).unwrap();
    std::fs::write(apps.join("appmanifest_5.acf"), "\"AppState\"\n{\n\t\"appid\"\t\"5\"\n\t\"name\"\t\"Half: The Game\"\n\t\"installdir\"\t\"halfgame\"\n}").unwrap();
    let at = |folder: &str| find(&format!("{}\\steamapps\\common\\{folder}\\bin\\win64.exe", root.display()));
    let found = (at("HalfGame"), at("Other"));
    std::fs::remove_dir_all(&root).unwrap();
    assert_eq!(found, (Some(("Half: The Game".into(), Some("steam-5".into()))), Some(("Other".into(), None))));
    assert_eq!(find(r"D:\XboxGames\Some Game\Content\game.exe"), Some(("Some Game".into(), None)));
    assert_eq!(find(r"C:\Users\a\.minecraft\runtime\bin\javaw.exe").unwrap().0, "Minecraft");
    assert_eq!(find(r"C:\Windows\notepad.exe"), None);
}

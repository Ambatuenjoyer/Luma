//! Processor, memory, graphics and volume, from what Windows itself measures.
//! No driver is installed, so there is no processor temperature.
use super::*;
use windows::core::PCWSTR;
use windows::Wdk::Graphics::Direct3D::{
    D3DKMTCloseAdapter, D3DKMTOpenAdapterFromLuid, D3DKMTQueryAdapterInfo,
    D3DKMT_ADAPTER_PERFDATA, D3DKMT_CLOSEADAPTER, D3DKMT_OPENADAPTERFROMLUID,
    D3DKMT_QUERYADAPTERINFO, KMTQAITYPE_ADAPTERPERFDATA,
};
use windows::Win32::Foundation::{FILETIME, LUID};
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIFactory1};
use windows::Win32::Media::Audio::{
    eMultimedia, eRender, Endpoints::IAudioEndpointVolume, IMMDeviceEnumerator, MMDeviceEnumerator,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CLSCTX_ALL, COINIT_MULTITHREADED,
};
use windows::Win32::System::Performance::*;
use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
use windows::Win32::System::Threading::GetSystemTimes;

struct Card {
    luid: LUID,
    name: String,
    memory: u64,
}

// The card with the most memory of its own. The other one drives a screen at best.
fn card() -> Option<Card> {
    unsafe {
        let factory: IDXGIFactory1 = CreateDXGIFactory1().ok()?;
        (0..16)
            .map_while(|i| factory.EnumAdapters1(i).ok())
            .filter_map(|a| a.GetDesc1().ok())
            .filter(|d| d.Flags & 2 == 0) // Not the software renderer.
            .max_by_key(|d| d.DedicatedVideoMemory)
            .map(|d| Card {
                luid: d.AdapterLuid,
                name: String::from_utf16_lossy(&d.Description)
                    .trim_end_matches('\0')
                    .to_string(),
                memory: d.DedicatedVideoMemory as u64,
            })
    }
}

fn temperature(luid: LUID) -> Option<f64> {
    let mut open = D3DKMT_OPENADAPTERFROMLUID {
        AdapterLuid: luid,
        ..Default::default()
    };
    let mut data = D3DKMT_ADAPTER_PERFDATA::default();
    // The query writes one structure of exactly this size, then the handle is closed.
    unsafe {
        D3DKMTOpenAdapterFromLuid(&mut open).ok().ok()?;
        let mut query = D3DKMT_QUERYADAPTERINFO {
            hAdapter: open.hAdapter,
            Type: KMTQAITYPE_ADAPTERPERFDATA,
            pPrivateDriverData: (&mut data as *mut D3DKMT_ADAPTER_PERFDATA).cast(),
            PrivateDriverDataSize: size_of::<D3DKMT_ADAPTER_PERFDATA>() as u32,
        };
        let result = D3DKMTQueryAdapterInfo(&mut query);
        let _ = D3DKMTCloseAdapter(&D3DKMT_CLOSEADAPTER {
            hAdapter: open.hAdapter,
        });
        result.ok().ok()?;
    }
    // Tenths of a degree. Drivers without a sensor leave zero.
    (data.Temperature > 0 && data.Temperature < 2000).then(|| data.Temperature as f64 / 10.0)
}

struct Counters {
    query: PDH_HQUERY,
    engines: PDH_HCOUNTER,
    memory: PDH_HCOUNTER,
    owned: PDH_HCOUNTER, // Graphics memory per program. Not there on every Windows.
}

impl Counters {
    fn new() -> Option<Self> {
        let wide = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<_>>();
        let mut c = Self {
            query: Default::default(),
            engines: Default::default(),
            memory: Default::default(),
            owned: Default::default(),
        };
        unsafe {
            if PdhOpenQueryW(PCWSTR::null(), 0, &mut c.query) != 0 {
                return None;
            }
            let engines = wide(r"\GPU Engine(*)\Utilization Percentage");
            let memory = wide(r"\GPU Adapter Memory(*)\Dedicated Usage");
            if PdhAddEnglishCounterW(c.query, PCWSTR(engines.as_ptr()), 0, &mut c.engines) != 0
                || PdhAddEnglishCounterW(c.query, PCWSTR(memory.as_ptr()), 0, &mut c.memory) != 0
            {
                return None; // Drop closes the query.
            }
            let owned = wide(r"\GPU Process Memory(*)\Dedicated Usage");
            PdhAddEnglishCounterW(c.query, PCWSTR(owned.as_ptr()), 0, &mut c.owned);
            PdhCollectQueryData(c.query);
        }
        Some(c)
    }

    fn read(&self, counter: PDH_HCOUNTER) -> Vec<(String, f64)> {
        let (mut size, mut count) = (0u32, 0u32);
        unsafe {
            if PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &mut size, &mut count, None)
                != PDH_MORE_DATA
            {
                return vec![];
            }
            // Items first, their names behind them in the same aligned buffer.
            let mut buffer = vec![0u64; size as usize / 8 + 1];
            let items = buffer.as_mut_ptr().cast::<PDH_FMT_COUNTERVALUE_ITEM_W>();
            if PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &mut size, &mut count, Some(items)) != 0 {
                return vec![];
            }
            std::slice::from_raw_parts(items, count as usize)
                .iter()
                .filter(|i| i.FmtValue.CStatus == 0)
                .filter_map(|i| Some((i.szName.to_string().ok()?, i.FmtValue.Anonymous.doubleValue)))
                .collect()
        }
    }
}

impl Drop for Counters {
    fn drop(&mut self) {
        unsafe { PdhCloseQuery(self.query) };
    }
}

// As in Task Manager: add up the programs on each engine, show the busiest engine.
fn busiest(values: &[(String, f64)], card: &str) -> Option<f64> {
    let mut engines = std::collections::HashMap::<&str, f64>::new();
    for (name, value) in values {
        if let Some(at) = name.find(card) {
            *engines.entry(&name[at..]).or_default() += value;
        }
    }
    engines.into_values().reduce(f64::max).map(|v| v.min(100.0))
}

fn luid_name(luid: LUID) -> String {
    format!("luid_0x{:08X}_0x{:08X}", luid.HighPart, luid.LowPart)
}

struct Sampler {
    card: Option<Card>,
    counters: Option<Counters>,
    times: Option<(u64, u64)>,
    engines: activity::Rows,
    owned: activity::Rows,
    drives: Drives,
}

impl Sampler {
    fn new() -> Self {
        Self {
            card: card(),
            counters: Counters::new(),
            times: None,
            engines: vec![],
            owned: vec![],
            drives: Drives::default(),
        }
    }

    fn processor(&mut self) -> Option<f64> {
        let ticks = |t: FILETIME| (t.dwHighDateTime as u64) << 32 | t.dwLowDateTime as u64;
        let (mut idle, mut kernel, mut user) = Default::default();
        unsafe { GetSystemTimes(Some(&mut idle), Some(&mut kernel), Some(&mut user)) }.ok()?;
        // Kernel time includes idle time.
        let now = (ticks(idle), ticks(kernel) + ticks(user));
        let before = self.times.replace(now)?;
        let all = now.1.saturating_sub(before.1);
        let idle = now.0.saturating_sub(before.0);
        (all > 0).then(|| 100.0 * all.saturating_sub(idle) as f64 / all as f64)
    }

    fn read(&mut self) -> Value {
        let round = |v: Option<f64>| v.map(|v| (v * 10.0).round() / 10.0);
        let mut memory = MEMORYSTATUSEX {
            dwLength: size_of::<MEMORYSTATUSEX>() as u32,
            ..Default::default()
        };
        let memory = unsafe { GlobalMemoryStatusEx(&mut memory) }
            .ok()
            .map(|_| json!({"used":memory.ullTotalPhys-memory.ullAvailPhys,"total":memory.ullTotalPhys}));
        let gpu = self.card.as_ref().map(|card| {
            let name = luid_name(card.luid);
            let (mut percent, mut used) = (None, None);
            if let Some(c) = &self.counters {
                unsafe { PdhCollectQueryData(c.query) };
                self.engines = c.read(c.engines);
                self.owned = c.read(c.owned);
                percent = busiest(&self.engines, &name);
                used = c
                    .read(c.memory)
                    .into_iter()
                    .filter(|(n, _)| n.contains(&name))
                    .map(|(_, v)| v as u64)
                    .reduce(|a, b| a + b);
            }
            json!({"name":card.name,"percent":round(percent),"temperature":round(temperature(card.luid)),
                "memory_used":used,"memory_total":card.memory})
        });
        json!({"at":now(),"cpu":{"percent":round(self.processor()),"temperature":null},"memory":memory,"gpu":gpu,"drives":self.drives.look()})
    }
}

/// The same card's name and its driver, as its maker counts: Nvidia hides 566.36 in 32.0.15.6636.
pub fn driver() -> Option<(String, String)> {
    use windows::core::Interface;
    let name = card()?.name;
    let raw = unsafe {
        let factory: IDXGIFactory1 = CreateDXGIFactory1().ok()?;
        (0..16).map_while(|i| factory.EnumAdapters1(i).ok())
            .find(|a| a.GetDesc1().is_ok_and(|d| String::from_utf16_lossy(&d.Description).trim_end_matches('\0') == name))?
            .CheckInterfaceSupport(&windows::Win32::Graphics::Dxgi::IDXGIDevice::IID).ok()? as u64
    };
    Some((name.clone(), driver_version(&name, raw)))
}

fn driver_version(card: &str, raw: u64) -> String {
    let [a, b, c, d] = [48, 32, 16, 0].map(|s| raw >> s & 0xFFFF);
    let short = (c % 10) * 10_000 + d;
    if card.to_lowercase().contains("nvidia") { format!("{}.{:02}", short / 100, short % 100) } else { format!("{a}.{b}.{c}.{d}") }
}

#[test]
fn version_of_the_driver() {
    let raw = 32 << 48 | 15 << 16 | 6636;
    assert_eq!((driver_version("NVIDIA GeForce", raw), driver_version("Radeon", raw)), ("566.36".into(), "32.0.15.6636".into()));
}

/// The space on the drives that are built in. Asking does not wake a disk, but once a minute is plenty.
#[derive(Default)]
struct Drives(Option<std::time::Instant>, Value);

impl Drives {
    fn look(&mut self) -> Value {
        use windows_sys::Win32::Storage::FileSystem::{GetDiskFreeSpaceExW, GetDriveTypeW, GetLogicalDrives};
        const BUILT_IN: u32 = 3;
        if self.0.is_none_or(|t| t.elapsed() >= Duration::from_secs(50)) {
            let there = unsafe { GetLogicalDrives() };
            let all: Vec<Value> = (0..26u8).filter(|i| there & (1 << i) != 0).filter_map(|i| {
                let name = format!("{}:", (b'A' + i) as char);
                let path: Vec<u16> = format!("{name}\\\0").encode_utf16().collect();
                let (mut free, mut total) = (0u64, 0u64);
                let known = unsafe { GetDriveTypeW(path.as_ptr()) == BUILT_IN && GetDiskFreeSpaceExW(path.as_ptr(), std::ptr::null_mut(), &mut total, &mut free) != 0 };
                (known && total > 0).then(|| json!({"name":name,"free":free,"total":total}))
            }).collect();
            *self = Self(Some(std::time::Instant::now()), json!(all));
        }
        self.1.clone()
    }
}

fn endpoint() -> windows::core::Result<IAudioEndpointVolume> {
    unsafe {
        // Balanced by the end of the thread or, on a pool thread, kept for reuse.
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let devices: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
        devices
            .GetDefaultAudioEndpoint(eRender, eMultimedia)?
            .Activate(CLSCTX_ALL, None)
    }
}

fn volume() -> Option<Value> {
    let end = endpoint().ok()?;
    unsafe {
        Some(json!({"level":(end.GetMasterVolumeLevelScalar().ok()? * 100.0).round() as u8,
            "muted":end.GetMute().ok()?.as_bool()}))
    }
}

/// Replies with the volume that Windows reports afterwards, not the one asked for.
pub fn set_volume(core: &Core, cmd: &commands::Command) -> Value {
    use commands::Op;
    let work = || -> windows::core::Result<()> {
        let end = endpoint()?;
        unsafe {
            match cmd.op {
                Op::Louder => end.VolumeStepUp(std::ptr::null()),
                Op::Quieter => end.VolumeStepDown(std::ptr::null()),
                Op::Mute => end.SetMute(!end.GetMute()?.as_bool(), std::ptr::null()),
                _ => end.SetMasterVolumeLevelScalar(
                    cmd.value.unwrap_or(0) as f32 / 100.0,
                    std::ptr::null(),
                ),
            }
        }
    };
    if work().is_err() {
        return json!({"error":"no_audio_output"});
    }
    let level = volume();
    publish_volume(core, level.clone());
    level.unwrap_or_else(|| json!({"error":"no_audio_output"}))
}

/// The volume of the output in use now. The state may still have that of the one before.
pub async fn listen_again(core: &Core) {
    let core = core.clone();
    let _ = tokio::task::spawn_blocking(move || publish_volume(&core, volume())).await;
}

fn publish_volume(core: &Core, level: Option<Value>) {
    let level = json!(level);
    if core.snapshot()["state"]["volume"] != level {
        core.change("volume.changed", level.clone(), |s| s["volume"] = level);
    }
}

/// Every three seconds while someone listens to events, every ten during a game, otherwise twice a minute.
pub async fn watch(core: Core) -> Result<()> {
    let thread = core.clone();
    modules::on_thread("hardware", move |alive| {
        let mut sampler = Sampler::new();
        let _ = sampler.processor();
        std::thread::sleep(Duration::from_millis(300));
        let mut recorder = activity::Recorder::new();
        while alive() {
            let sample = sampler.read();
            let measured = sample.clone();
            thread.change("hardware.updated", Value::Null, |s| {
                s["modules"]["hardware"] = json!("ready");
                s["hardware"] = sample;
            });
            publish_volume(&thread, volume());
            let card = sampler.card.as_ref().filter(|_| sampler.counters.is_some()).map(|c| luid_name(c.luid));
            recorder.sample(&thread, &measured, card.as_deref().map(|c| (c, &sampler.engines, &sampler.owned)));
            let game = thread.snapshot()["state"]["game"].is_string();
            thread.pause(&thread.wake.0, 3, if game { 10 } else { 30 });
        }
    })
    .await
}

#[test]
fn busiest_engine_of_the_right_card() {
    let row = |s: &str, v| (s.to_string(), v);
    let values = [
        row("pid_1_luid_0x00000000_0x0000AAAA_phys_0_eng_0_engtype_3D", 40.0),
        row("pid_2_luid_0x00000000_0x0000AAAA_phys_0_eng_0_engtype_3D", 25.0),
        row("pid_2_luid_0x00000000_0x0000AAAA_phys_0_eng_1_engtype_Copy", 50.0),
        row("pid_3_luid_0x00000000_0x0000BBBB_phys_0_eng_0_engtype_3D", 99.0),
    ];
    let name = luid_name(LUID { LowPart: 0xAAAA, HighPart: 0 });
    assert_eq!(busiest(&values, &name), Some(65.0));
    assert_eq!(busiest(&[], &name), None);
}

#[test]
fn measures_this_machine() {
    let mut sampler = Sampler::new();
    sampler.read();
    std::thread::sleep(Duration::from_millis(200));
    let sample = sampler.read();
    assert!(sample["memory"]["total"].as_u64().unwrap() > 0);
    assert!((0.0..=100.0).contains(&sample["cpu"]["percent"].as_f64().unwrap()));
}

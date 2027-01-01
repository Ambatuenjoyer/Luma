//! Supervise the Agent link, automation and the embedded display manager independently.
use super::*;

#[derive(Clone, Copy)]
pub enum Module {
    Session,
    Automation,
    Displays,
    Remote,
    Hardware,
    Playback,
    Frames,
    Server,
    Journal,
    Assistant,
}

impl Module {
    fn name(self) -> &'static str {
        match self {
            Self::Session => "agent",
            Self::Automation => "automation",
            Self::Displays => "monarch",
            Self::Remote => "remote",
            Self::Hardware => "hardware",
            Self::Playback => "playback",
            Self::Frames => "frames",
            Self::Server => "server",
            Self::Journal => "journal",
            Self::Assistant => "assistant",
        }
    }

    async fn run(self, core: Core) -> Result<()> {
        match self {
            Self::Session => core.observe().await,
            Self::Automation => automation::listen(core).await,
            Self::Displays => displays::watch(core).await,
            Self::Remote => remote::serve(core).await,
            Self::Hardware => hardware::watch(core).await,
            Self::Playback => playback::watch(core).await,
            Self::Frames => frames::watch(core).await,
            // Lamps are handed over every few seconds, whatever else is being sent.
            Self::Server => tokio::select! { end = server::watch(core.clone()) => end, end = lamps::watch(core) => end },
            Self::Journal => journal::watch(core).await,
            Self::Assistant => assistant::watch(core).await,
        }
    }

    fn supervise(self, core: Core) -> tokio::task::JoinHandle<()> {
        tokio::spawn(async move {
            let name = self.name();
            let mut failures = 0;
            loop {
                core.change("module.started", json!(name), |state| {
                    let status = match self {
                        Self::Session | Self::Displays | Self::Remote | Self::Hardware | Self::Playback | Self::Frames | Self::Server | Self::Journal => "starting",
                        Self::Assistant => "ready",
                        Self::Automation => if state["settings"]["automation"]==true {"ready"} else {"disabled"},
                    };
                    state["modules"][name]=json!(status);
                });
                let mut worker = tokio::task::JoinSet::new();
                worker.spawn(self.run(core.clone()));
                let result = worker.join_next().await;
                tracing::warn!(name, ?result, "restarting provider");
                match self {
                    Self::Session => core.unavailable(),
                    _ => core.change("module.failed", json!(name), |state| {
                        state["modules"][name] = json!("offline");
                    }),
                }
                // An old reading must not pass for a current one.
                match self {
                    Self::Hardware => core.change("hardware.updated", Value::Null, |s| {
                        s["hardware"] = Value::Null;
                        s["volume"] = Value::Null;
                    }),
                    Self::Playback => core.change("media.changed", Value::Null, |s| s["media"] = Value::Null),
                    Self::Frames => core.change("play.changed", Value::Null, |s| s["play"] = Value::Null),
                    _ => {}
                }
                failures += 1;
                tokio::time::sleep(Duration::from_secs(if failures < 5 { 5 } else { 300 })).await;
            }
        })
    }
}

pub struct Providers(Vec<tokio::task::JoinHandle<()>>);

impl Providers {
    pub fn start(core: &Core) -> Self {
        Self([Module::Automation, Module::Session, Module::Displays, Module::Remote, Module::Hardware, Module::Playback, Module::Frames, Module::Server, Module::Journal, Module::Assistant]
            .into_iter()
            .map(|module| module.supervise(core.clone()))
            .collect())
    }
}

impl Drop for Providers {
    fn drop(&mut self) {
        for task in self.0.drain(..) {
            task.abort();
        }
    }
}

/// For Windows interfaces that have to stay on one thread. Ends with an error when
/// the thread does, so that the supervisor above starts it again.
pub async fn on_thread(
    name: &'static str,
    work: impl FnOnce(&dyn Fn() -> bool) + Send + 'static,
) -> Result<()> {
    let (alive, ended) = tokio::sync::oneshot::channel::<()>();
    std::thread::Builder::new()
        .name(name.into())
        .spawn(move || work(&|| !alive.is_closed()))?;
    let _ = ended.await;
    anyhow::bail!("{name} thread ended")
}

impl Core {
    /// Sleeps on such a thread. Shorter while a client follows the events.
    pub fn pause(&self, wake: &Notify, followed: u64, alone: u64) {
        let alone_now = self.snapshot()["state"]["clients"].as_array().is_none_or(Vec::is_empty);
        let time = Duration::from_secs(if alone_now { alone } else { followed });
        self.runtime.block_on(async {
            let _ = tokio::time::timeout(time, wake.notified()).await;
        });
    }
}

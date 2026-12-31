//! Static providers. Desktop features stay inside the Agent process,
//! so one supervisor covers their transport and lifecycle.
use super::*;

#[derive(Clone, Copy)]
pub enum Module {
    Session,
    Automation,
    Displays,
}

impl Module {
    fn name(self) -> &'static str {
        match self {
            Self::Session => "agent",
            Self::Automation => "automation",
            Self::Displays => "monarch",
        }
    }

    async fn run(self, core: Core) -> Result<()> {
        match self {
            Self::Session => core.observe().await,
            Self::Automation => automation::listen(core).await,
            Self::Displays => displays::watch(core).await,
        }
    }

    fn supervise(self, core: Core) -> tokio::task::JoinHandle<()> {
        tokio::spawn(async move {
            let name = self.name();
            loop {
                core.change("module.started", json!(name), |state| {
                    let status = match self {
                        Self::Session | Self::Displays => "starting",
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
                    Self::Displays | Self::Automation => core.change("module.failed", json!(name), |state| {
                        state["modules"][name] = json!("offline");
                    }),
                }
                tokio::time::sleep(Duration::from_secs(5)).await;
            }
        })
    }
}

pub struct Providers(Vec<tokio::task::JoinHandle<()>>);

impl Providers {
    pub fn start(core: &Core) -> Self {
        Self([Module::Automation, Module::Session, Module::Displays]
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

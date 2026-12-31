use super::*;
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Command {
    pub op: Op,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub id: Option<String>,
    #[serde(default)]
    pub confirm: bool,
}

macro_rules! registry {
    ($($kind:ident => ($name:literal,$scope:literal,$argument:literal,$confirm:literal)),+ $(,)?) => {
        #[derive(Debug, Copy, Clone, Deserialize, Serialize, PartialEq)]
        pub enum Op {
            $(#[serde(rename=$name)] $kind),+
        }
        impl Op {
            pub fn info(self) -> (&'static str,&'static str,bool,bool) {
                match self { $(Self::$kind => ($name,$scope,$argument,$confirm)),+ }
            }
        }
        pub fn catalog() -> Vec<Value> {
            vec![$(json!({"op":$name,"scope":$scope,"requires_id":$argument,
                "confirmation":$confirm,"timeout_ms":if $confirm {18000} else {4500}})),+]
        }
    };
}

registry! {
    Launch => ("app.launch","apps",true,false),
    Close => ("app.close","apps",true,true),
    Scene => ("lighting.apply","lighting",true,false),
    Settings => ("lighting.settings","lighting",false,false),
    Play => ("media.toggle","media",false,false),
    Next => ("media.next","media",false,false),
    Previous => ("media.previous","media",false,false),
    Sleep => ("system.sleep","power",false,true),
    Restart => ("system.restart","power",false,true),
    Shutdown => ("system.shutdown","power",false,true),
}

pub fn valid_id(s: &str) -> bool {
    (1..=64).contains(&s.len())
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'))
}

impl Command {
    pub fn valid(&self) -> bool {
        let (_, _, needs, danger) = self.op.info();
        self.id.is_some() == needs
            && self.id.as_deref().is_none_or(valid_id)
            && (!danger || self.confirm)
    }
}

pub async fn execute(core: &Core, command: Command) -> Value {
    let (name, _, _, sensitive) = command.op.info();
    if !command.valid() {
        return json!({"status":"failed","error":"invalid_parameters_or_confirmation"});
    }
    let Ok(_permit) = core.dispatch.try_acquire() else {
        return json!({"status":"failed","error":"busy"});
    };
    let request = serde_json::to_value(&command).unwrap();
    core.change("command.started", request.clone(), |s| {
        s["requested"] = request.clone()
    });
    let result = match tokio::time::timeout(
        Duration::from_millis(if sensitive { 18000 } else { 4500 }),
        agent(request),
    )
    .await
    {
        Err(_) => json!({"status":"timeout","error":"outcome_unknown"}),
        Ok(Err(_)) => json!({"status":"failed","error":"agent_unreachable"}),
        Ok(Ok(reply)) if reply.get("error").is_some() => {
            json!({"status":"failed","error":reply["error"]})
        }
        Ok(Ok(reply)) => json!({"status":"ok","result":reply}),
    };
    tracing::info!(command=name,status=?result["status"],"command finished");
    core.change(
        "command.finished",
        json!({"op":name,"outcome":result}),
        |s| s["requested"] = Value::Null,
    );
    core.refresh.notify_one();
    result
}

#[test]
fn rejects_shell_paths_and_unconfirmed_power() {
    for v in [
        json!({"op":"shell"}),
        json!({"op":"app.launch","id":"cmd","args":"/c"}),
        json!({"op":"app.launch","id":"../x"}),
        json!({"op":"system.shutdown"}),
        json!({"op":"media.next","id":"x"}),
    ] {
        assert!(!serde_json::from_value::<Command>(v).is_ok_and(|c| c.valid()));
    }
    for entry in catalog() {
        let op: Op = serde_json::from_value(entry["op"].clone()).unwrap();
        assert_eq!(entry["scope"], op.info().1);
    }
}

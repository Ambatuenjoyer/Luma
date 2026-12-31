use super::*;
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Command {
    pub op: Op,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub id: Option<String>,
    #[serde(default, skip_serializing_if="Option::is_none")]
    pub audio_id: Option<String>,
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
                "confirmation":$confirm,"requires_audio_id":Op::$kind==Op::Bind,"timeout_ms":Op::$kind.timeout_ms()})),+]
        }
    };
}

registry! {
    Display => ("display.apply","display",true,false),
    Bind => ("display.bind_audio","owner",true,false),
    Clear => ("display.clear_audio","owner",true,false),
    Save => ("display.save","owner",true,false),
    Delete => ("display.delete","owner",true,true),
    Restore => ("display.restore","display",false,true),
    Release => ("display.release","display",false,false),
    Audio => ("audio.select","audio",true,false),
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

pub fn valid_profile(id:&str)->bool {
    !id.is_empty() && id.trim()==id && id.len()<=256 && !id.chars().any(char::is_control)
}

impl Op {
    pub fn output(self)->bool {
        matches!(self,Self::Display|Self::Bind|Self::Clear|Self::Save|Self::Delete|Self::Restore|Self::Release|Self::Audio)
    }

    fn timeout_ms(self)->u64 {
        if self==Self::Display {100000} else if self.output() {90000} else if self.info().3 {18000} else {4500}
    }
}

impl Command {
    pub fn valid(&self) -> bool {
        let (_, _, needs, danger) = self.op.info();
        self.id.is_some() == needs
            && self.audio_id.is_some()==(self.op==Op::Bind)
            && self.audio_id.as_deref().is_none_or(|id|!id.is_empty() && id.len()<=1024 && !id.chars().any(char::is_control))
            && self.id.as_deref().is_none_or(|id|match self.op {
                Op::Audio=>!id.is_empty() && id.len()<=1024 && !id.chars().any(char::is_control),
                Op::Display|Op::Bind|Op::Clear|Op::Save|Op::Delete=>valid_profile(id),
                _=>valid_id(id)
            })
            && (!danger || self.confirm)
    }
}

pub async fn execute(core: &Core, command: Command) -> Value {
    let (name, _, _, _) = command.op.info();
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
    let deadline=Duration::from_millis(command.op.timeout_ms());
    let result = match tokio::time::timeout(deadline,async {
        if command.op.output() {displays::execute(core.clone(),command).await}
        else {agent(request).await}
    })
    .await
    {
        Err(_) => json!({"status":"timeout","error":"outcome_unknown"}),
        Ok(Err(_)) => json!({"status":"failed","error":"agent_unreachable"}),
        Ok(Ok(reply)) if reply.get("error").is_some() => {
            json!({"status":"failed","error":reply["error"],"detail":reply["detail"]})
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

#[test]
fn accepts_named_profiles_and_opaque_audio_ids_only_in_the_right_context() {
    for value in [json!({"op":"display.apply","id":"TV Gaming"}),
                  json!({"op":"audio.select","id":"{0.0.0.00000000}.{device}"})] {
        assert!(serde_json::from_value::<Command>(value).unwrap().valid());
    }
    for value in [json!({"op":"display.delete","id":"TV Gaming"}),
                  json!({"op":"display.restore"}),
                  json!({"op":"display.apply","id":" TV "}),
                  json!({"op":"display.apply","id":"a\nb"})] {
        assert!(!serde_json::from_value::<Command>(value).unwrap().valid());
    }
}

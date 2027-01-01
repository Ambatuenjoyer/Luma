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
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub value: Option<u8>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub light: Option<Light>,
    /// Where the screens of a profile should stand.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub places: Option<Vec<Spot>>,
    #[serde(default)]
    pub confirm: bool,
    /// Set by Core alone: the owner gave this device the right, so Agent does not ask again.
    #[serde(skip_deserializing, skip_serializing_if = "std::ops::Not::not")]
    pub approved: bool,
}

#[derive(Debug, Clone, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Spot {
    pub id: String,
    pub x: i32,
    pub y: i32,
}

/// What to change about a lamp. The rest stays as it is.
#[derive(Debug, Clone, Default, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Light {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub on: Option<bool>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub brightness: Option<u8>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kelvin: Option<u16>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub effect: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub ambient: Option<bool>,
    /// Settings of the effect it shows then, for this lamp alone.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub settings: Option<serde_json::Map<String, Value>>,
    /// Gives up this lamp's own settings of the effect for those it shares with the others.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub shared: bool,
}

/// What a setting can be: a number, a switch, a short text, or a few colours.
fn plain(v: &Value) -> bool {
    match v {
        Value::Bool(_) | Value::Number(_) => true,
        Value::String(s) => s.len() <= 200 && !s.chars().any(char::is_control),
        Value::Array(a) => a.len() <= 8 && a.iter().all(|c| c.as_str().is_some_and(|c| c.len() <= 9)),
        _ => false,
    }
}

impl Light {
    fn valid(&self) -> bool {
        *self != Self::default()
            && self.brightness.is_none_or(|v| (1..=100).contains(&v))
            && self.kelvin.is_none_or(|v| (2000..=9000).contains(&v))
            && self.color.as_deref().is_none_or(|c| c.len() == 7 && c.starts_with('#') && c[1..].bytes().all(|b| b.is_ascii_hexdigit()))
            && self.effect.as_deref().is_none_or(|e| e.len() <= 256 && !e.chars().any(char::is_control))
            && self.settings.as_ref().is_none_or(|s| (1..=60).contains(&s.len()) && s.iter().all(|(k, v)| (1..=64).contains(&k.len()) && plain(v)))
    }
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
                "confirmation":$confirm,"requires_audio_id":Op::$kind==Op::Bind,"requires_value":Op::$kind==Op::Volume,"requires_light":Op::$kind==Op::Light,"requires_places":Op::$kind.places(),"timeout_ms":Op::$kind.timeout_ms()})),+]
        }
    };
}

registry! {
    Display => ("display.apply","display",true,false),
    Bind => ("display.bind_audio","owner",true,false),
    Clear => ("display.clear_audio","owner",true,false),
    Save => ("display.save","owner",true,false),
    Delete => ("display.delete","owner",true,true),
    Update => ("display.update","owner",true,false),
    Arrange => ("display.arrange","owner",true,false),
    Move => ("display.move","owner",false,false),
    Always => ("display.always","owner",true,false),
    Sometimes => ("display.not_always","owner",true,false),
    Restore => ("display.restore","display",false,true),
    Release => ("display.release","display",false,false),
    Dark => ("display.sleep","display",false,false),
    Audio => ("audio.select","audio",true,false),
    Launch => ("app.launch","apps",true,false),
    Close => ("app.close","apps",true,true),
    Scene => ("lighting.apply","lighting",true,false),
    Light => ("lighting.set","lighting",true,false),
    Settings => ("lighting.settings","lighting",false,false),
    Play => ("media.toggle","media",false,false),
    Next => ("media.next","media",false,false),
    Previous => ("media.previous","media",false,false),
    Louder => ("volume.up","audio",false,false),
    Quieter => ("volume.down","audio",false,false),
    Mute => ("volume.mute","audio",false,false),
    Volume => ("volume.set","audio",false,false),
    Game => ("game.launch","apps",true,false),
    Hotkey => ("hotkey.press","apps",true,false),
    Script => ("script.run","scripts",true,false),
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
        matches!(self,Self::Display|Self::Bind|Self::Clear|Self::Save|Self::Delete|Self::Update|Self::Arrange|Self::Move|Self::Always|Self::Sometimes|Self::Restore|Self::Release|Self::Audio)
    }

    /// Commands in different lanes do not wait for each other. A display switch
    /// takes up to a minute, and "next song" should work meanwhile.
    fn lane(self)->usize {
        if self.output() {1} else if self==Self::Script {2} else {0}
    }

    fn places(self)->bool {
        matches!(self,Self::Arrange|Self::Move)
    }

    fn volume(self)->bool {
        matches!(self,Self::Louder|Self::Quieter|Self::Mute|Self::Volume)
    }

    fn timeout_ms(self)->u64 {
        if self==Self::Script {return scripts::LONGEST*1000+5000;}
        if matches!(self,Self::Display|Self::Arrange|Self::Move) {100000} else if self.output() {90000} else if self.info().3 {18000} else {4500}
    }
}

impl Command {
    pub fn valid(&self) -> bool {
        let (_, _, needs, danger) = self.op.info();
        self.id.is_some() == needs
            && self.audio_id.is_some()==(self.op==Op::Bind)
            && self.value.is_some()==(self.op==Op::Volume)
            && self.value.is_none_or(|v| v<=100)
            && self.light.is_some()==(self.op==Op::Light)
            && self.light.as_ref().is_none_or(|l| l.valid())
            && self.places.is_some()==self.op.places()
            && self.places.as_ref().is_none_or(|p|(1..=16).contains(&p.len())
                && p.iter().all(|s|valid_id(&s.id) && s.x.unsigned_abs()<=100_000 && s.y.unsigned_abs()<=100_000))
            && self.audio_id.as_deref().is_none_or(|id|!id.is_empty() && id.len()<=1024 && !id.chars().any(char::is_control))
            && self.id.as_deref().is_none_or(|id|match self.op {
                Op::Audio=>!id.is_empty() && id.len()<=1024 && !id.chars().any(char::is_control),
                // A lamp's own name for itself, such as "1F:80:C5:32:32:36:72:4E" or "usb:apex".
                Op::Light=>lamp(id),
                Op::Display|Op::Bind|Op::Clear|Op::Save|Op::Update|Op::Arrange|Op::Delete=>valid_profile(id),
                _=>valid_id(id)
            })
            && (!danger || self.confirm)
    }
}

pub fn lamp(id: &str) -> bool {
    (1..=64).contains(&id.len()) && id.bytes().all(|b| b.is_ascii_graphic())
}

/// `hand`: somebody asks for it right now, and not a rule.
pub async fn execute(core: &Core, command: Command, hand: bool) -> Value {
    let (name, _, _, _) = command.op.info();
    if !command.valid() {
        return json!({"status":"failed","error":"invalid_parameters_or_confirmation"});
    }
    // Two quick taps on a button run one after the other. A long queue does not build up.
    let lane = &core.lanes[command.op.lane()];
    let about = command.id.clone().filter(|_| command.op.output());
    let wait = Duration::from_millis(if command.op.lane() == 0 { 3000 } else { 0 });
    let Ok(Ok(_permit)) = tokio::time::timeout(wait, lane.acquire()).await else {
        return json!({"status":"failed","error":"busy"});
    };
    let execution = core.executions.fetch_add(1, Ordering::Relaxed) + 1;
    let mut request = serde_json::to_value(&command).unwrap();
    let mut started = request.clone();
    started["execution"] = json!(execution);
    core.change("command.started", started.clone(), |s| {
        s["requested"] = started
    });
    request["hand"] = json!(hand);
    let deadline=Duration::from_millis(command.op.timeout_ms());
    let mut result = match tokio::time::timeout(deadline,async {
        if command.op.output() {displays::execute(core.clone(),command).await}
        else if command.op.volume() {
            let core=core.clone();
            Ok(tokio::task::spawn_blocking(move||hardware::set_volume(&core,&command)).await?)
        }
        else if command.op==Op::Game {
            Ok(tokio::task::spawn_blocking(move||games::launch(command.id.as_deref().unwrap_or(""))).await?)
        }
        else if command.op==Op::Script {Ok(scripts::run(core,command.id.as_deref().unwrap_or("")).await)}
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
    result["execution"] = json!(execution);
    if result["error"].is_null() {tracing::info!(command=name,status=?result["status"],"command finished");}
    else {tracing::info!(command=name,?about,status=?result["status"],error=?result["error"],detail=?result["detail"],"command finished");}
    core.change(
        "command.finished",
        json!({"op":name,"outcome":result}),
        |s| {
            if s["requested"]["execution"] == execution {
                s["requested"] = Value::Null
            }
        },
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
        json!({"op":"hotkey.press"}),
        json!({"op":"hotkey.press","id":"Ctrl+V"}),
        json!({"op":"hotkey.press","id":"mute","keys":"Ctrl+V"}),
        json!({"op":"volume.set"}),
        json!({"op":"volume.set","value":101}),
        json!({"op":"volume.up","value":5}),
        json!({"op":"system.sleep","confirm":true,"approved":true}),
        json!({"op":"display.arrange","id":"Desk"}),
        json!({"op":"display.move"}),
        json!({"op":"display.move","id":"Desk","places":[{"id":"1-2","x":0,"y":0}]}),
        json!({"op":"display.arrange","id":"Desk","places":[]}),
        json!({"op":"display.arrange","id":"Desk","places":[{"id":"1-2","x":100001,"y":0}]}),
        json!({"op":"display.apply","id":"Desk","places":[{"id":"1-2","x":0,"y":0}]}),
    ] {
        assert!(!serde_json::from_value::<Command>(v).is_ok_and(|c| c.valid()));
    }
    for entry in catalog() {
        let op: Op = serde_json::from_value(entry["op"].clone()).unwrap();
        assert_eq!(entry["scope"], op.info().1);
    }
}

#[test]
fn a_lamp_takes_known_changes_only() {
    let set = |id: &str, light: Value| serde_json::from_value::<Command>(json!({"op":"lighting.set","id":id,"light":light})).is_ok_and(|c| c.valid());
    for light in [json!({"on":false}), json!({"brightness":1}), json!({"color":"#ff8000"}), json!({"kelvin":2700}), json!({"effect":"html:Rain & fog.html"}), json!({"ambient":true}),
                  json!({"settings":{"speed":40,"palette":["#FF0000"],"wrap":true,"mode":"Left"}}), json!({"shared":true})] {
        assert!(set("1F:80:C5:32:32:36:72:4E", light));
    }
    for light in [json!({}), json!({"brightness":0}), json!({"color":"#ff80é"}), json!({"color":"red"}), json!({"kelvin":100}), json!({"own":false}), json!({"shared":false}), json!({"settings":{}}), json!({"settings":{"a":{"b":1}}}), json!({"settings":{"a":null}}), Value::Null] {
        assert!(!set("usb:apex", light));
    }
    assert!(!set("", json!({"on":true})));
    assert!(!serde_json::from_value::<Command>(json!({"op":"media.next","light":{"on":true}})).unwrap().valid());
}

#[test]
fn accepts_named_profiles_and_opaque_audio_ids_only_in_the_right_context() {
    for value in [json!({"op":"display.apply","id":"TV Gaming"}),
                  json!({"op":"display.sleep"}),
                  json!({"op":"display.move","places":[{"id":"69071-45312","x":-1440,"y":0}]}),
                  json!({"op":"display.arrange","id":"TV Gaming","places":[{"id":"69071-45312","x":-1440,"y":0}]}),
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

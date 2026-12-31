//! What is playing, from the media controls that Windows keeps for all programs.
use super::*;
use windows::core::HSTRING;
use windows::Foundation::TypedEventHandler;
use windows::Media::Control::{
    GlobalSystemMediaTransportControlsSession as Session,
    GlobalSystemMediaTransportControlsSessionManager as Manager,
    GlobalSystemMediaTransportControlsSessionPlaybackStatus as Status,
};
use windows::Win32::System::Com::{CoInitializeEx, COINIT_MULTITHREADED};

fn text(value: windows::core::Result<HSTRING>) -> Option<String> {
    value.ok().map(|v| v.to_string()).filter(|v| !v.is_empty())
}

fn describe(session: &Session) -> windows::core::Result<Value> {
    let media = session.TryGetMediaPropertiesAsync()?.get()?;
    let playback = session.GetPlaybackInfo()?;
    let can = playback.Controls()?;
    let time = session.GetTimelineProperties()?;
    let millis = |t: windows::core::Result<windows::Foundation::TimeSpan>| t.map(|t| t.Duration / 10_000).unwrap_or(0);
    let (start, end) = (millis(time.StartTime()), millis(time.EndTime()));
    Ok(json!({
        "app":text(session.SourceAppUserModelId()),
        "title":text(media.Title()),"artist":text(media.Artist()),"album":text(media.AlbumTitle()),
        "playing":playback.PlaybackStatus()? == Status::Playing,
        "position_ms":(end > start).then(|| millis(time.Position()) - start),
        "duration_ms":(end > start).then_some(end - start),
        // When the program last told its position. Add the time since then while it plays.
        "position_at":time.LastUpdatedTime().ok().map(|t| t.UniversalTime / 10_000 - 11_644_473_600_000),
        "can_next":can.IsNextEnabled()?,"can_previous":can.IsPreviousEnabled()?,
    }))
}

// The handlers end with the session object they are attached to.
fn follow(session: &Session, core: &Core) -> windows::core::Result<()> {
    let wake = core.wake.clone();
    session.MediaPropertiesChanged(&TypedEventHandler::new(move |_, _| {
        wake.1.notify_one();
        Ok(())
    }))?;
    let wake = core.wake.clone();
    session.PlaybackInfoChanged(&TypedEventHandler::new(move |_, _| {
        wake.1.notify_one();
        Ok(())
    }))?;
    Ok(())
}

pub async fn watch(core: Core) -> Result<()> {
    let c = core.clone();
    modules::on_thread("playback", move |alive| {
        let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
        let manager = match Manager::RequestAsync().and_then(|r| r.get()) {
            Ok(m) => m,
            Err(e) => {
                tracing::warn!(error=%e, "media controls unavailable");
                return;
            }
        };
        let wake = c.wake.clone();
        let _ = manager.CurrentSessionChanged(&TypedEventHandler::new(move |_, _| {
            wake.1.notify_one();
            Ok(())
        }));
        let mut current: Option<Session> = None;
        while alive() {
            // No session is an error here as well: nothing plays.
            let session = manager.GetCurrentSession().ok();
            if session != current {
                if let Some(s) = &session {
                    let _ = follow(s, &c);
                }
                current = session;
            }
            let media = json!(current.as_ref().and_then(|s| describe(s).ok()));
            let state = c.snapshot();
            if state["state"]["media"] != media || state["state"]["modules"]["playback"] != "ready" {
                c.change("media.changed", media.clone(), |s| {
                    s["modules"]["playback"] = json!("ready");
                    s["media"] = media;
                });
            }
            // Windows reports changes. The slow round only catches a missed one.
            c.pause(&c.wake.1, 15, 60);
        }
    })
    .await
}

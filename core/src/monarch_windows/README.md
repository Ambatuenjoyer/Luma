# Monarch Windows backend

Derived from [Ambatuenjoyer/Monarch at 01153c356a3df44c1453bfdea8bd07561c0ed4fe](https://github.com/Ambatuenjoyer/Monarch/tree/01153c356a3df44c1453bfdea8bd07561c0ed4fe/src-tauri/src/backend/windows), MIT. See LICENSE. The manager is pinned to the same revision in Cargo.toml. The Windows backend resides inside the Tauri application there, so these files are compiled directly without its window or webview.

Local changes connect the backend's audio methods directly, use Luma's own geometry file, and include the fork's app/session.rs and app/ipc_protocol.rs helpers. Keep these changes when refreshing the backend. Hardware-changing upstream tests remain ignored.

`apply.rs` differs where a comment starts with "Luma:". A refused change (error 31) is tried again with timings Windows may adjust, then by attaching the displays first and setting their modes afterwards, both when Windows only checks the change and when it makes it; HDR gets a few seconds to appear. `wake_any` turns on what is connected when nothing is active.

The calibration helper uses the Windows system directory explicitly.

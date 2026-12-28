//! End-to-end: real XAML diagnostics injection into a separate stand-in process.
//! Run runtime\build.cmd first. Never touches Explorer.
use std::{
    fs,
    io::{BufRead, BufReader, Write},
    path::PathBuf,
    process::{Child, ChildStdin, ChildStdout, Command, Output, Stdio},
    time::{Duration, Instant},
};
const BASE: &str = "FF102030";
const EMBER: &str = "E3211F33"; // Alpha 227 over #211F33

fn root() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
}
struct Target(Child, ChildStdin, BufReader<ChildStdout>);
impl Target {
    fn start() -> Self {
        let mut c = Command::new(root().join("local/runtime/luma-xaml-target.exe"))
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .expect("run runtime\\build.cmd first");
        let (i, o) = (c.stdin.take().unwrap(), c.stdout.take().unwrap());
        let mut t = Self(c, i, BufReader::new(o));
        assert_eq!(t.line(), "ready");
        t
    }
    fn line(&mut self) -> String {
        let mut s = String::new();
        self.2.read_line(&mut s).unwrap();
        s.trim().into()
    }
    fn send(&mut self, s: &str) {
        writeln!(self.1, "{s}").unwrap();
    }
    fn expect(&mut self, want: &str) {
        let start = Instant::now();
        loop {
            self.send("dump");
            let got = self.line();
            if got == want {
                return;
            }
            assert!(start.elapsed() < Duration::from_secs(5), "want {want}\n got {got}");
            std::thread::sleep(Duration::from_millis(50));
        }
    }
    fn pid(&self) -> String {
        self.0.id().to_string()
    }
}
impl Drop for Target {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}
struct Luma(PathBuf);
impl Luma {
    fn new(name: &str) -> Self {
        let dir = std::env::temp_dir().join(format!("luma-{name}-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let l = Self(dir);
        l.ok(&["stage", root().join("themes/ember.json").to_str().unwrap()]);
        l
    }
    fn command(&self, args: &[&str]) -> Command {
        let mut c = Command::new(env!("CARGO_BIN_EXE_luma-core"));
        c.current_dir(&self.0).args(args);
        c
    }
    fn run(&self, args: &[&str]) -> Output {
        self.command(args).output().unwrap()
    }
    fn ok(&self, args: &[&str]) -> String {
        let o = self.run(args);
        assert!(o.status.success(), "{args:?}: {}", String::from_utf8_lossy(&o.stderr));
        String::from_utf8(o.stdout).unwrap()
    }
}
impl Drop for Luma {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn tap() -> String {
    root().join("local/runtime/luma-tap.dll").to_str().unwrap().into()
}

#[test]
fn attach_restore_reattach() {
    let luma = Luma::new("attach");
    let mut t = Target::start();
    let pid = t.pid();
    let base = format!("surface={BASE} indicator={BASE} decoy={BASE} late=none radius=0");
    t.expect(&base);
    for _ in 0..3 {
        luma.ok(&["attach", &pid, &tap()]);
        t.expect(&format!("surface={EMBER} indicator=gradient decoy={BASE} late=none radius=4"));
        assert!(!luma.run(&["attach", &pid, &tap()]).status.success());
        t.send("add");
        t.expect(&format!("surface={EMBER} indicator=gradient decoy={BASE} late=gradient radius=4"));
        assert!(luma.ok(&["loaded", &pid]).contains("\"styled\":3"));
        t.send("drop");
        let s = luma.ok(&["detach", &pid]);
        assert!(s.contains("\"styled\":0,\"errors\":0"), "{s}");
        t.expect(&base);
    }
    luma.ok(&["safe"]);
    assert!(!luma.run(&["attach", &pid, &tap()]).status.success());
    t.expect(&base);
}

#[test]
fn supervisor_recovers_then_enters_safe_mode() {
    let luma = Luma::new("watch");
    let mut watch = luma
        .command(&["watch", "luma-xaml-target.exe", &tap()])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .unwrap();
    let styled = format!("surface={EMBER} indicator=gradient decoy={BASE} late=none radius=4");
    for _ in 0..2 {
        let mut t = Target::start();
        t.expect(&styled);
        drop(t); // Simulated shell crash
    }
    assert!(!watch.wait().unwrap().success());
    assert!(luma.ok(&["status"]).contains("\"safe\": true"));
    // Resume, attach, then an orderly stop must restore the target.
    luma.ok(&["resume"]);
    let mut t = Target::start();
    let mut watch = luma
        .command(&["watch", "luma-xaml-target.exe", &tap()])
        .stdout(Stdio::null())
        .spawn()
        .unwrap();
    t.expect(&styled);
    luma.ok(&["safe"]);
    assert!(watch.wait().unwrap().success());
    t.expect(&format!("surface={BASE} indicator={BASE} decoy={BASE} late=none radius=0"));
}

#[test]
fn refuses_real_explorer_outside_the_lab() {
    if std::env::var("COMPUTERNAME").as_deref() == Ok("LUMA-XAML-LAB") {
        return;
    }
    let luma = Luma::new("refuse");
    // A missing module path guarantees nothing could load even if the gate broke.
    let o = luma.run(&["attach", "explorer.exe", "Z:\\missing.dll"]);
    let e = String::from_utf8_lossy(&o.stderr);
    assert!(!o.status.success());
    assert!(e.contains("already modifies") || e.contains("limited to"), "{e}");
}

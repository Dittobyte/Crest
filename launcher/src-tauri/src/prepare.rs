// SPDX-License-Identifier: GPL-3.0-or-later
//! `Crest-launcher.exe --prepare --game <dump folder or .nup> [--json] [--jobs N]`: Set up without a window, for a launcher that hosts
//! Crest (the Dittobyte launcher, RecompLauncher through recomplauncher.json; the contract is docs/HOSTING.md).
//!
//! It does what the Setup page's Set up button does, then what Play does before it starts the game (Crest.ini's paths), so the host
//! can start Crest.exe itself. It never asks anything: everything comes from the arguments. It exits 0 when the game is ready, and 1
//! otherwise. What it prints on stdout:
//! - by default, RecompLauncher's format (https://github.com/elripalda/RecompLauncher/blob/main/docs/DEVELOPERS.md): `progress
//!   <0..1> <text>` lines, the setup's log lines as they are, and on failure the reason as the last line, since that line is what
//!   the player reads first;
//! - with `--json`, one JSON object per line and nothing else (see `lines_of`), ending with exactly one `done` or `error` object.
//!   A line `cancel` on stdin then stops it, with everything it started (the build's own processes are in a process group of their
//!   own on Linux, so ending prepare alone would leave them running); the finished steps are kept for the next run.
//!
//! `--jobs N` sets the build processes (0 or missing: this launcher's own Settings, else one fewer than the CPU threads).
//! `--play` is RecompLauncher's start: the game without a window, see play(). Without either the launcher starts as it always has.

use super::{cpu, dump, exe_dir, jobs_of, nup, nup_dir, package_tools, paths, settings, setup, Config};
use crate::cli::{game_arg, launcher_options, value};
use std::io::{BufRead, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// How prepare reports: RecompLauncher's plain lines (the default) or one JSON object per line (`--json`).
#[derive(Clone, Copy, PartialEq, Debug)]
enum Format {
    Plain,
    Json,
}

/// Why prepare failed, for a host that reacts to it (`kind` of the JSON `error` line).
#[derive(Clone, Copy, PartialEq, Debug)]
enum Kind {
    /// the game files given are missing or unusable: ask the player for them again
    Input,
    /// this processor cannot run the game
    Cpu,
    /// the build failed or stopped; setup.log in the game folder has the details
    Setup,
    /// the host asked it to stop (`cancel` on stdin)
    Cancelled,
}

impl Kind {
    fn name(self) -> &'static str {
        match self {
            Kind::Input => "input",
            Kind::Cpu => "cpu",
            Kind::Setup => "setup",
            Kind::Cancelled => "cancelled",
        }
    }
}

/// One thing prepare tells its caller.
enum Event<'a> {
    /// how far it is (0..1) and what it does
    Progress(f64, &'a str),
    /// a line of the setup's own log (also in setup.log in the game folder)
    Log(&'a str),
    /// the game is ready to start
    Done(&'a str),
    /// it stopped; the reason may have several lines
    Error(Kind, &'a str),
}

const NO_REASON: &str = "Set up did not finish. See setup.log in the game's folder.";

/// The stdout lines of one event.
/// Plain: `progress <fraction> <text>`, log lines as they are, `progress 1.000 <text>` when done. A failure's reason of several lines
/// (a step's message with the tail of its output) is printed whole, then its first line again: RecompLauncher shows the last lines
/// the step printed, and the player reads the last one first.
/// JSON (`--json`), one object per line:
/// `{"state":"progress","pct":<0..100, one decimal>,"message":<text>}`, `{"state":"log","message":<line>}`,
/// `{"state":"done","message":<text>}`,
/// `{"state":"error","kind":"input"|"cpu"|"setup"|"cancelled","message":<reason, may hold newlines>}`.
fn lines_of(fmt: Format, ev: &Event) -> Vec<String> {
    match fmt {
        Format::Plain => match ev {
            Event::Progress(f, text) => vec![format!("progress {:.3} {}", f.clamp(0.0, 1.0), text)],
            Event::Log(line) => vec![line.to_string()],
            Event::Done(text) => vec![format!("progress {:.3} {}", 1.0, text)],
            Event::Error(_, reason) => {
                let lines: Vec<&str> = reason.lines().map(str::trim).filter(|l| !l.is_empty()).collect();
                let Some(first) = lines.first() else { return vec![NO_REASON.to_string()] };
                let mut out: Vec<String> = if lines.len() > 1 { lines.iter().map(|l| l.to_string()).collect() } else { vec![] };
                out.push(first.to_string());
                out
            }
        },
        Format::Json => {
            let v = match ev {
                Event::Progress(f, text) => {
                    serde_json::json!({ "state": "progress", "pct": (f.clamp(0.0, 1.0) * 1000.0).round() / 10.0, "message": text })
                }
                Event::Log(line) => serde_json::json!({ "state": "log", "message": line }),
                Event::Done(text) => serde_json::json!({ "state": "done", "message": text }),
                Event::Error(kind, reason) => {
                    let reason = reason.trim();
                    serde_json::json!({ "state": "error", "kind": kind.name(), "message": if reason.is_empty() { NO_REASON } else { reason } })
                }
            };
            vec![v.to_string()]
        }
    }
}

/// Where prepare's lines go: stdout, flushed per line. A launcher built for the Windows subsystem has no console, but the pipe the host
/// gives it still works.
#[derive(Clone, Copy)]
struct Out(Format);

impl Out {
    fn emit(self, ev: Event) {
        let mut out = std::io::stdout().lock();
        for l in lines_of(self.0, &ev) {
            let _ = writeln!(out, "{l}");
        }
        let _ = out.flush();
    }
    fn progress(self, fraction: f64, text: &str) {
        self.emit(Event::Progress(fraction, text));
    }
    fn log(self, line: &str) {
        self.emit(Event::Log(line));
    }
    /// The success exit code.
    fn done(self, text: &str) -> i32 {
        self.emit(Event::Done(text));
        0
    }
    /// The reason and the failure exit code.
    fn fail(self, kind: Kind, reason: &str) -> i32 {
        self.emit(Event::Error(kind, reason));
        1
    }
}

/// Prints the last progress line again every few minutes while a step prints nothing (the lift of main runs for a long time without a
/// line): RecompLauncher stops a setup step that has been quiet for an hour.
struct Heartbeat {
    stop: Arc<AtomicBool>,
    th: Option<std::thread::JoinHandle<()>>,
}

impl Heartbeat {
    fn start(out: Out, last: Arc<Mutex<(f64, String, Instant)>>) -> Heartbeat {
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let th = std::thread::spawn(move || {
            while !flag.load(Ordering::SeqCst) {
                std::thread::sleep(Duration::from_secs(1));
                let mut l = last.lock().unwrap();
                if l.2.elapsed() >= Duration::from_secs(300) {
                    out.progress(l.0, &l.1);
                    l.2 = Instant::now();
                }
            }
        });
        Heartbeat { stop, th: Some(th) }
    }
}

impl Drop for Heartbeat {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        if let Some(t) = self.th.take() {
            let _ = t.join();
        }
    }
}

/// A .nup is unpacked as the Setup page's .nup button does (main.rs import_nup), into the same folder, and that folder is the dump.
/// A finished unpack of the same package is reused.
fn unpack(out: Out, cfg: &Config, nup_file: &Path, share: f64, cancel: &dyn Fn() -> bool) -> Result<PathBuf, String> {
    let dir = nup_dir(cfg)?;
    let mut shown = -1.0f64;
    let mut on_file = |done: u64, total: u64, _file: &str| {
        if total == 0 {
            return;
        }
        let f = share * (done as f64 / total as f64).min(1.0);
        if f - shown >= 0.005 {
            shown = f;
            out.progress(f, "Unpacking your .nup package");
        }
    };
    nup::extract(nup_file, &dir, &mut on_file, cancel)
}

/// `--json`: a line `cancel` on stdin stops the run as the Setup page's Pause does (setup::Shared's cancel flag, then the process
/// tree). The end of stdin means nothing: a host may well start prepare with no stdin at all.
fn watch_stdin(shared: Arc<setup::Shared>) {
    std::thread::spawn(move || {
        for line in std::io::stdin().lock().lines() {
            match line {
                Ok(l) if l.trim() == "cancel" => {
                    shared.cancel.store(true, Ordering::SeqCst);
                    setup::kill_tree(shared.pid.load(Ordering::SeqCst));
                    return;
                }
                Ok(_) => {}
                Err(_) => return,
            }
        }
    });
}

const CANCELLED: &str = "Set up was cancelled. The next Set up keeps the steps that finished.";

/// The headless setup. Returns the exit code.
pub fn run(args: &[String]) -> i32 {
    let out = Out(if args.iter().any(|a| a == "--json") { Format::Json } else { Format::Plain });
    let Some(game) = game_arg(args) else {
        return out.fail(Kind::Input, "No game files were given: --prepare needs --game <your dump folder or .nup file>.");
    };
    if let Some(why) = cpu::check() {
        return out.fail(Kind::Cpu, &why);
    }
    let shared = Arc::new(setup::Shared::default());
    if out.0 == Format::Json {
        watch_stdin(shared.clone());
    }
    let cancelled = || shared.cancel.load(Ordering::SeqCst);
    let mut cfg = Config { dump_dir: game.clone(), ..Default::default() };
    launcher_options(&mut cfg);
    if let Some(jobs) = value(args, "--jobs").and_then(|j| j.parse::<u32>().ok()).filter(|&j| j > 0) {
        cfg.jobs = jobs;
    }
    // a .nup takes the first tenth of the bar; setup the rest
    let mut start = 0.0f64;
    let given = PathBuf::from(&game);
    // a .nup that is gone still counts when the game folder has its finished unpack (the game reads that), as --status says
    if nup::is_named(&given) {
        if given.is_file() {
            match unpack(out, &cfg, &given, 0.1, &cancelled) {
                Ok(dir) => cfg.dump_dir = dump::fwd(&dir),
                Err(_) if cancelled() => return out.fail(Kind::Cancelled, CANCELLED),
                Err(e) => return out.fail(Kind::Input, &e),
            }
            start = 0.1;
        } else {
            match nup_dir(&cfg) {
                Ok(dir) if nup::unpacked(&given, &dir) => cfg.dump_dir = dump::fwd(&dir),
                _ => return out.fail(Kind::Input, &format!("The .nup package {game} was not found.")),
            }
        }
    }
    let p = match paths(&cfg) {
        Ok(p) => p,
        Err(e) => return out.fail(Kind::Input, &e),
    };
    // each update's own saves and mods (layout.rs): the folders of the layout before change once, before Set up reads the mods
    match crate::saves::flip_folders_or_stop(&p.game_dir) {
        Ok(lines) => lines.iter().for_each(|l| out.log(l)),
        Err(e) => return out.fail(Kind::Setup, &e),
    }

    // A new release runs this step again: when the game in the folder is already built for it, there is nothing to do but the paths.
    if setup::complete(&p) {
        if let Err(e) = play_paths(&p) {
            return out.fail(Kind::Setup, &e);
        }
        return out.done("Already built");
    }

    *shared.progress.lock().unwrap() = setup::Progress { state: "running".into(), ..Default::default() };
    // the bar moves one share per step still to do, and within a step by its own count where it has one
    let todo = setup::steps(&p, None).iter().filter(|s| s.state != "done").count().max(1) as f64;
    // (the step being run, how many steps have started, the last fraction printed, the last text printed)
    let seen: Mutex<(String, usize, f64, String)> = Mutex::new((String::new(), 0, start, String::new()));
    // the last line printed and when, for the heartbeat
    let last = Arc::new(Mutex::new((start, "Starting".to_string(), Instant::now())));
    let _beat = Heartbeat::start(out, last.clone());
    let emit = |pr: setup::Progress| {
        let mut s = seen.lock().unwrap();
        if s.0 != pr.step {
            s.0 = pr.step.clone();
            s.1 += 1;
        }
        let within = if pr.total > 0 { (pr.done as f64 / pr.total as f64).min(1.0) } else { 0.0 };
        let steps_before = s.1.saturating_sub(1) as f64;
        let f = start + (1.0 - start) * ((steps_before + within) / todo).min(1.0);
        let text = pr.message.lines().map(str::trim).find(|l| !l.is_empty()).unwrap_or(&pr.step).to_string();
        // a step's own count starts again in each of its phases (the build: verify, lift, compile, link): the bar never goes back
        let f = f.max(s.2);
        // every update would be thousands of lines during the lift: a new message, or half a percent more, is enough
        if text != s.3 || f - s.2 >= 0.005 {
            s.2 = f;
            s.3 = text.clone();
            out.progress(f, &text);
            *last.lock().unwrap() = (f, text, Instant::now());
        }
    };
    // the setup's own log lines (also in setup.log in the game folder): RecompLauncher keeps all the step printed for its Open Full Log
    let emit_log = |lines: Vec<String>| {
        for l in lines {
            out.log(&l);
        }
        last.lock().unwrap().2 = Instant::now();
    };
    let end = setup::run(&shared, &p, jobs_of(&cfg), &emit, &emit_log);
    // a step whose processes were ended may report an error rather than the pause: the host asked, so it is the cancel
    if end.state != "done" && cancelled() {
        return out.fail(Kind::Cancelled, CANCELLED);
    }
    if end.state == "cancelled" {
        // in the window this is a pause the player chose; here nothing asked for it
        return out.fail(Kind::Setup, "Set up stopped before it finished. See setup.log in the game's folder.");
    }
    if end.state != "done" {
        return out.fail(Kind::Setup, &end.message);
    }
    if !setup::complete(&p) {
        return out.fail(Kind::Setup, "Set up ended, but the game is not ready. See setup.log in the game's folder.");
    }
    if let Err(e) = play_paths(&p) {
        return out.fail(Kind::Setup, &e);
    }
    out.done("Ready to play")
}

/// True when the command line asks for headless play: RecompLauncher's `start` (recomplauncher.json), so Play there starts a
/// program the release ships on every system (the launcher), never the window.
pub fn play_wanted(args: &[String]) -> bool {
    args.iter().any(|a| a == "--play")
}

/// `Crest-launcher --play [game args]`: starts Crest.exe in the package folder as the launcher's Play does (on Linux
/// through the runner: the launcher's runner setting, else Steam's Proton, umu-run or wine, with STEAM_COMPAT_MOUNTS for the dump),
/// waits for it and exits with its code. No window, no save backup (RecompLauncher makes its own), no pipeline build. The arguments
/// after --play go to the game. Returns the exit code.
pub fn play(args: &[String]) -> i32 {
    let out = Out(Format::Plain);
    if package_tools().is_none() {
        return out.fail(Kind::Setup, "--play runs from the release package (tools/build/fefw_build.py next to the launcher).");
    }
    let dir = exe_dir();
    let mut cfg = Config::default();
    launcher_options(&mut cfg);
    // the native Linux game (runner "native") or Crest.exe, as the launcher's Play picks
    let native = crate::host::native_game(&cfg.runner);
    let name = crate::host::game_exe_name(native);
    let exe = dir.join(name);
    if !exe.is_file() {
        return out.fail(Kind::Setup, &format!("{name} is not built yet, or an antivirus removed it. Set the game up again."));
    }
    let runner = match super::play::runner(&cfg.runner) {
        Ok(r) => r,
        Err(e) => return out.fail(Kind::Setup, &e),
    };
    let mut cmd = super::play::game_command(&exe, &dir, &dir, &runner, native);
    cmd.args(args.iter().filter(|a| *a != "--play"));
    // RecompLauncher's Stop ends the program it started, this one: the game goes with it, or it would play on unseen while
    // RecompLauncher backs the saves up
    #[cfg(target_os = "linux")]
    unsafe {
        use std::os::unix::process::CommandExt;
        cmd.pre_exec(|| {
            libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM);
            Ok(())
        });
    }
    let started = std::time::SystemTime::now();
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => return out.fail(Kind::Setup, &format!("{name} could not be started: {e}")),
    };
    #[cfg(windows)]
    end_with_us(&child);
    let (code, wait_err) = match child.wait() {
        Ok(s) => (s.code(), None),
        Err(e) => (None, Some(e.to_string())),
    };
    if code == Some(0) {
        return 0;
    }
    // RecompLauncher shows the last lines printed: why the game stopped, as the launcher's Play page says it
    let (_, _, message) = super::play::how_it_ended(&dir, started, code, wait_err.as_deref(), name);
    out.log(&message);
    code.unwrap_or(1)
}

/// Puts the game in a job object that ends it when this process ends (the job's last handle closes with it), as RecompLauncher's
/// Stop ends only the program it started. Best effort: without the job the game keeps running as before.
#[cfg(windows)]
fn end_with_us(child: &std::process::Child) {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::System::JobObjects::{
        AssignProcessToJobObject, CreateJobObjectW, JobObjectExtendedLimitInformation, SetInformationJobObject, JOBOBJECT_EXTENDED_LIMIT_INFORMATION,
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE,
    };
    unsafe {
        let job = CreateJobObjectW(std::ptr::null(), std::ptr::null());
        if job.is_null() {
            return;
        }
        let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        let size = std::mem::size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32;
        if SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info as *const _ as *const _, size) != 0 {
            // the handle stays open for the life of this process on purpose
            AssignProcessToJobObject(job, child.as_raw_handle() as _);
        }
    }
}

/// What Play does before it starts Crest.exe (Crest.ini points at the game code, the dump, the mods and the caches),
/// with the paths inside the game folder written relative to it, so the folder can move (settings.rs relative_play_paths).
fn play_paths(p: &setup::Paths) -> Result<(), String> {
    settings::ensure_play_paths(&p.game_dir, p)?;
    settings::relative_play_paths(&p.game_dir, p)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(list: &[&str]) -> Vec<String> {
        list.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn plain_lines_are_recomplaunchers_format() {
        assert_eq!(lines_of(Format::Plain, &Event::Progress(0.25, "Lifting")), ["progress 0.250 Lifting"]);
        assert_eq!(lines_of(Format::Plain, &Event::Done("Ready to play")), ["progress 1.000 Ready to play"]);
        assert_eq!(lines_of(Format::Plain, &Event::Log("[lift] main")), ["[lift] main"]);
        // a reason of several lines: whole, then its first line last
        assert_eq!(lines_of(Format::Plain, &Event::Error(Kind::Setup, "Build failed\n  tail 1\n\ntail 2")), ["Build failed", "tail 1", "tail 2", "Build failed"]);
        assert_eq!(lines_of(Format::Plain, &Event::Error(Kind::Input, "No dump")), ["No dump"]);
        assert_eq!(lines_of(Format::Plain, &Event::Error(Kind::Setup, " ")), [NO_REASON]);
    }

    #[test]
    fn json_lines_are_one_object_each() {
        let one = |ev: Event| {
            let l = lines_of(Format::Json, &ev);
            assert_eq!(l.len(), 1);
            assert!(!l[0].contains('\n'));
            serde_json::from_str::<serde_json::Value>(&l[0]).unwrap()
        };
        assert_eq!(one(Event::Progress(0.12345, "Lifting")), serde_json::json!({"state": "progress", "pct": 12.3, "message": "Lifting"}));
        assert_eq!(one(Event::Progress(2.0, "x"))["pct"], 100.0);
        assert_eq!(one(Event::Log("[lift] main")), serde_json::json!({"state": "log", "message": "[lift] main"}));
        assert_eq!(one(Event::Done("Already built")), serde_json::json!({"state": "done", "message": "Already built"}));
        assert_eq!(one(Event::Error(Kind::Input, "No dump\nmore")), serde_json::json!({"state": "error", "kind": "input", "message": "No dump\nmore"}));
        assert_eq!(one(Event::Error(Kind::Cpu, "")), serde_json::json!({"state": "error", "kind": "cpu", "message": NO_REASON}));
    }

    #[test]
    fn play_is_its_own_flag() {
        assert!(play_wanted(&args(&["--play"])));
        assert!(play_wanted(&args(&["--play", "--windowed"])));
        assert!(!play_wanted(&args(&["--prepare", "--game=D:/dump"])));
        assert!(!play_wanted(&args(&["--player"])));
    }
}

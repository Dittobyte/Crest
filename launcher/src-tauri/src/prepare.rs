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
//!
//! `--jobs N` sets the build processes (0 or missing: this launcher's own Settings, else one fewer than the CPU threads).
//! Without --prepare the launcher starts as it always has.

use super::{cpu, dump, jobs_of, nup, nup_dir, paths, settings, setup, Config};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// True when the command line asks for the headless setup.
pub fn wanted(args: &[String]) -> bool {
    args.iter().any(|a| a == "--prepare")
}

/// The value of an option written as `--name value` or `--name=value`. None when it is missing or empty.
fn value(args: &[String], name: &str) -> Option<String> {
    let joined = format!("{name}=");
    for (i, a) in args.iter().enumerate() {
        let v = if a == name { args.get(i + 1).cloned() } else { a.strip_prefix(&joined).map(str::to_string) };
        if let Some(v) = v {
            let v = v.trim().to_string();
            return (!v.is_empty()).then_some(v);
        }
    }
    None
}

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
}

impl Kind {
    fn name(self) -> &'static str {
        match self {
            Kind::Input => "input",
            Kind::Cpu => "cpu",
            Kind::Setup => "setup",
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
/// `{"state":"done","message":<text>}`, `{"state":"error","kind":"input"|"cpu"|"setup","message":<reason, may hold newlines>}`.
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

/// The launcher's own options that change what Set up builds (its Settings page: build processes), read from its launcher.json in the app config folder as Tauri keeps it, without Tauri. A player who uses both launchers
/// then gets the same build from either; without the file, the defaults.
fn launcher_options(cfg: &mut Config) {
    const ID: &str = "io.github.dittobyte.crest";   // tauri.conf.json "identifier"
    let base = if cfg!(windows) {
        std::env::var_os("APPDATA").map(PathBuf::from)
    } else {
        std::env::var_os("XDG_CONFIG_HOME").map(PathBuf::from).or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config")))
    };
    let Some(file) = base.map(|b| b.join(ID).join("launcher.json")) else { return };
    let Ok(text) = std::fs::read_to_string(file) else { return };
    let Ok(own) = serde_json::from_str::<Config>(&text) else { return };
    cfg.jobs = own.jobs;
    #[cfg(target_os = "linux")]
    {
        cfg.runner = own.runner;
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

fn is_nup(path: &Path) -> bool {
    path.is_file() && path.extension().is_some_and(|e| e.eq_ignore_ascii_case("nup"))
}

/// A .nup is unpacked as the Setup page's .nup button does (main.rs import_nup), into the same folder, and that folder is the dump.
/// A finished unpack of the same package is reused.
fn unpack(out: Out, cfg: &Config, nup_file: &Path, share: f64) -> Result<PathBuf, String> {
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
    nup::extract(nup_file, &dir, &mut on_file, &|| false)
}

/// The headless setup. Returns the exit code.
pub fn run(args: &[String]) -> i32 {
    let out = Out(if args.iter().any(|a| a == "--json") { Format::Json } else { Format::Plain });
    let Some(game) = value(args, "--game") else {
        return out.fail(Kind::Input, "No game files were given: --prepare needs --game <your dump folder or .nup file>.");
    };
    if let Some(why) = cpu::check() {
        return out.fail(Kind::Cpu, &why);
    }
    let mut cfg = Config { dump_dir: game.clone(), ..Default::default() };
    launcher_options(&mut cfg);
    if let Some(jobs) = value(args, "--jobs").and_then(|j| j.parse::<u32>().ok()).filter(|&j| j > 0) {
        cfg.jobs = jobs;
    }
    // a .nup takes the first tenth of the bar; setup the rest
    let mut start = 0.0f64;
    let given = PathBuf::from(&game);
    if is_nup(&given) {
        match unpack(out, &cfg, &given, 0.1) {
            Ok(dir) => cfg.dump_dir = dump::fwd(&dir),
            Err(e) => return out.fail(Kind::Input, &e),
        }
        start = 0.1;
    }
    let p = match paths(&cfg) {
        Ok(p) => p,
        Err(e) => return out.fail(Kind::Input, &e),
    };

    // A new release runs this step again: when the game in the folder is already built for it, there is nothing to do but the paths.
    if setup::complete(&p) {
        if let Err(e) = play_paths(&p) {
            return out.fail(Kind::Setup, &e);
        }
        return out.done("Already built");
    }

    let shared = Arc::new(setup::Shared::default());
    *shared.progress.lock().unwrap() = setup::Progress { state: "running".into(), ..Default::default() };
    shared.cancel.store(false, Ordering::SeqCst);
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
    fn prepare_is_found_anywhere_on_the_line() {
        assert!(wanted(&args(&["--game", "D:/dump", "--prepare"])));
        assert!(!wanted(&args(&["--game", "D:/dump"])));
    }

    #[test]
    fn a_value_follows_its_option() {
        assert_eq!(value(&args(&["--prepare", "--game", "D:/my dump"]), "--game").as_deref(), Some("D:/my dump"));
    }

    #[test]
    fn a_value_can_be_joined_with_equals() {
        assert_eq!(value(&args(&["--prepare", "--game=D:/dump.nup"]), "--game").as_deref(), Some("D:/dump.nup"));
    }

    #[test]
    fn an_empty_or_missing_value_is_none() {
        assert_eq!(value(&args(&["--prepare", "--game="]), "--game"), None);
        assert_eq!(value(&args(&["--prepare", "--game"]), "--game"), None);
        assert_eq!(value(&args(&["--prepare"]), "--game"), None);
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
    fn a_similar_option_is_not_taken_for_it() {
        assert_eq!(value(&args(&["--gamedir=x"]), "--game"), None);
    }
}

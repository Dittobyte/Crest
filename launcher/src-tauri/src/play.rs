// SPDX-License-Identifier: GPL-3.0-or-later
//! Starts the game in the run folder, watches it, and reports how it ended. On Linux an explicit native choice starts Crest
//! directly. Otherwise Crest.exe runs through the configured runner, Steam's own Proton, umu-run, or Wine.

use serde::Serialize;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::Mutex;
use std::time::{Duration, SystemTime};
use tauri::{AppHandle, Emitter, Manager};

/// Play's explanations of the exit codes for a DLL the game could not load (rusttext.js translates them).
pub const DLL_MISSING: &str = "Crest.exe could not start: a file it needs (fefw_rt.dll next to it) is missing. An antivirus may have removed it: restore it from the antivirus's quarantine and allow the game's folder, or unpack the release package again.";
pub const DLL_MISMATCH: &str = "Crest.exe could not start: it and fefw_rt.dll are from different versions. Open Setup: if it asks for a build, press Set up; if not, unpack the release package again.";
/// Files the launcher may open for the player, by name, inside the run folder (the runtime writes the reports next to the log).
pub const REPORT_FILES: [&str; 4] = ["Crest_crash.txt", "Crest_freeze.txt", "Crest_fatal.txt", "Crest.log"];

#[derive(Serialize, Clone, Default)]
pub struct ReportFile {
    pub name: String,
    /// written since this run started
    pub fresh: bool,
}

#[derive(Serialize, Clone)]
pub struct Status {
    /// "idle", "running", "exited", or "building" while the pipeline build before play runs (pipelines.rs)
    pub state: String,
    pub code: Option<i32>,
    pub crashed: bool,
    pub files: Vec<ReportFile>,
    pub message: String,
    /// "building": pipelines built so far and to build (0 / 0 until the build has counted them)
    pub done: u64,
    pub total: u64,
}

impl Default for Status {
    fn default() -> Self {
        Status { state: "idle".into(), code: None, crashed: false, files: vec![], message: String::new(), done: 0, total: 0 }
    }
}

#[derive(Default)]
pub struct PlayState(pub Mutex<Status>);

/// The game or the pipeline build before it is running: neither may start again.
pub fn busy(app: &AppHandle) -> bool {
    let st = app.state::<PlayState>().0.lock().unwrap().state.clone();
    st == "running" || st == "building"
}

pub(crate) fn set_status(app: &AppHandle, s: Status) {
    *app.state::<PlayState>().0.lock().unwrap() = s.clone();
    let _ = app.emit("game-status", s);
}

fn report_files(dir: &Path, started: SystemTime) -> Vec<ReportFile> {
    REPORT_FILES
        .iter()
        .filter_map(|n| {
            let md = std::fs::metadata(dir.join(n)).ok()?;
            let fresh = md.modified().map(|m| m + Duration::from_secs(2) >= started).unwrap_or(false);
            Some(ReportFile { name: n.to_string(), fresh })
        })
        .collect()
}

/// The command that starts Crest.exe: the program and its arguments before the exe. On Windows nothing (the exe itself). On Linux
/// `custom` (the runner setting, split into words like a shell does, so `"/path/Proton - Experimental/proton" run` works), else
/// Steam's Proton (in the Steam Linux Runtime, as Steam starts a game), else umu-run, else wine.
pub fn runner(custom: &str) -> Result<Vec<String>, String> {
    if cfg!(windows) || crate::host::native_game(custom) {
        return Ok(vec![]);
    }
    let words = words(custom);
    if !words.is_empty() {
        return Ok(words);
    }
    if let Some(w) = steam_proton() {
        return Ok(w);
    }
    for r in ["umu-run", "wine"] {
        if on_path(r) {
            return Ok(vec![r.to_string()]);
        }
    }
    Err("Crest.exe is a Windows program: on Linux it runs through Proton or Wine. Install Steam and its Proton (Library, Tools, Proton Experimental), umu-launcher (umu-run) or \
         Wine, or set the runner in Settings."
        .into())
}

/// The values of `"key" "value"` lines in a Valve KeyValues file (libraryfolders.vdf, toolmanifest.vdf, appmanifest_*.acf).
fn vdf_values(text: &str, key: &str) -> Vec<String> {
    let quoted = format!("\"{key}\"");
    text.lines()
        .filter_map(|l| l.trim().strip_prefix(quoted.as_str()))
        .filter_map(|rest| rest.trim().strip_prefix('"').and_then(|v| v.strip_suffix('"')))
        .map(|v| v.replace("\\\\", "\\"))
        .collect()
}

/// (Steam root, its library folders) from libraryfolders.vdf. None without Steam.
fn steam_libraries() -> Option<(PathBuf, Vec<PathBuf>)> {
    let home = PathBuf::from(std::env::var_os("HOME")?);
    for r in [".local/share/Steam", ".steam/steam", ".steam/root", ".var/app/com.valvesoftware.Steam/.local/share/Steam"] {
        let Ok(root) = std::fs::canonicalize(home.join(r)) else { continue };
        let Ok(text) = std::fs::read_to_string(root.join("steamapps/libraryfolders.vdf")) else { continue };
        let mut libs: Vec<PathBuf> = Vec::new();
        for lib in std::iter::once(root.clone()).chain(vdf_values(&text, "path").into_iter().map(PathBuf::from)) {
            let Ok(lib) = std::fs::canonicalize(lib) else { continue };
            if lib.join("steamapps").is_dir() && !libs.contains(&lib) {
                libs.push(lib);
            }
        }
        return Some((root, libs));
    }
    None
}

/// Proton Experimental, else the newest "Proton N.N" Steam installed. `PROTON_DIR` (a folder with `proton`) overrides it.
fn pick_proton(libs: &[PathBuf]) -> Option<PathBuf> {
    if let Some(p) = std::env::var_os("PROTON_DIR").map(PathBuf::from) {
        return p.join("proton").is_file().then_some(p);
    }
    let rank = |name: &str| -> (u8, Vec<u32>) {
        if name.contains("Experimental") {
            return (2, vec![]);
        }
        let nums: Vec<u32> = name.split(|c: char| !c.is_ascii_digit()).filter_map(|x| x.parse().ok()).collect();
        (u8::from(!nums.is_empty()), nums)
    };
    let mut found: Vec<(String, PathBuf)> = Vec::new();
    for lib in libs {
        let Ok(rd) = std::fs::read_dir(lib.join("steamapps/common")) else { continue };
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().to_string();
            if name.starts_with("Proton") && e.path().join("proton").is_file() {
                found.push((name, e.path()));
            }
        }
    }
    found.into_iter().max_by_key(|(n, _)| rank(n)).map(|(_, p)| p)
}

/// Steam's Proton as runner words: the Steam Linux Runtime's entry point around it when its toolmanifest.vdf asks for one (as Steam
/// starts a game), and STEAM_COMPAT_* set. The prefix is ~/.local/share/fefw-recomp/proton.
fn steam_proton() -> Option<Vec<String>> {
    let (root, libs) = steam_libraries()?;
    let pdir = pick_proton(&libs)?;
    let s = |p: &Path| p.to_string_lossy().into_owned();
    let data = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/share")))?
        .join("fefw-recomp/proton");
    std::fs::create_dir_all(&data).ok()?;
    let mut w = vec![format!("STEAM_COMPAT_DATA_PATH={}", s(&data)), format!("STEAM_COMPAT_CLIENT_INSTALL_PATH={}", s(&root))];
    let manifest = std::fs::read_to_string(pdir.join("toolmanifest.vdf")).unwrap_or_default();
    if let Some(appid) = vdf_values(&manifest, "require_tool_appid").first() {
        for lib in &libs {
            let acf = std::fs::read_to_string(lib.join(format!("steamapps/appmanifest_{appid}.acf"))).unwrap_or_default();
            let Some(dir) = vdf_values(&acf, "installdir").into_iter().next() else { continue };
            let entry = lib.join("steamapps/common").join(&dir).join("_v2-entry-point");
            if entry.is_file() {
                w.extend([s(&entry), "--verb=waitforexitandrun".into(), "--".into()]);
                break;
            }
        }
    }
    w.extend([s(&pdir.join("proton")), "waitforexitandrun".into()]);
    Some(w)
}

/// Shell-like words: spaces separate them, "..." and '...' group them, a backslash outside quotes takes the next character as is
/// (inside "..." only before " \\ $ `, as in a shell).
fn words(s: &str) -> Vec<String> {
    let (mut out, mut cur, mut any) = (Vec::new(), String::new(), false);
    let mut quote: Option<char> = None;
    let mut it = s.chars();
    while let Some(c) = it.next() {
        match (quote, c) {
            (Some(q), c) if c == q => quote = None,
            (Some('\''), c) => cur.push(c),
            (q, '\\') => {
                match it.next() {
                    Some(n) if q.is_none() || matches!(n, '"' | '\\' | '$' | '`') => cur.push(n),
                    Some(n) => {
                        cur.push('\\');
                        cur.push(n);
                    }
                    None => cur.push('\\'),
                }
                any = true;
            }
            (Some(_), c) => cur.push(c),
            (None, '"' | '\'') => {
                quote = Some(c);
                any = true;
            }
            (None, c) if c.is_whitespace() => {
                if any || !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
                any = false;
            }
            (None, c) => cur.push(c),
        }
    }
    if any || !cur.is_empty() {
        out.push(cur);
    }
    out
}

/// Whether the runner is umu-run, also behind `env [-u NAME] VAR=...`.
fn is_umu(runner: &[String]) -> bool {
    let mut it = runner.iter();
    let mut in_env = false;
    while let Some(w) = it.next() {
        if !in_env && w == "env" {
            in_env = true;
        } else if in_env && (w == "-u" || w == "--unset") {
            it.next(); // the name it unsets
        } else if !(in_env && w.starts_with('-')) && !w.contains('=') {
            return Path::new(w).file_name().is_some_and(|n| n == "umu-run");
        }
    }
    false
}

fn on_path(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|p| std::env::split_paths(&p).any(|d| d.join(name).is_file()))
}

/// The command that starts the game in the run folder `dir`, directly or through `runner`:
/// the host environment (not an AppImage's), the runner's NAME=value words, STEAM_COMPAT_MOUNTS for Steam's container, umu-run's GAMEID,
/// NXRT_LAUNCHER_DIR, and no console window. Play and the pipeline build (pipelines.rs) start it the same way.
pub fn game_command(exe: &Path, dir: &Path, launcher_dir: &Path, runner: &[String], native: bool) -> Command {
    if native {
        let exe = std::path::absolute(exe).unwrap_or_else(|_| exe.to_path_buf());
        let mut cmd = Command::new(exe);
        crate::setup::host_env(&mut cmd);
        for (key, _) in std::env::vars_os() {
            if key.to_str().is_some_and(|k| k == "GAMEID" || ["WINE", "PROTON_", "STEAM_COMPAT_", "UMU_"].iter().any(|prefix| k.starts_with(prefix))) {
                cmd.env_remove(key);
            }
        }
        cmd.current_dir(dir).env("NXRT_LAUNCHER_DIR", crate::dump::game_path(launcher_dir, native));
        return cmd;
    }
    // leading NAME=value words are environment variables, as in a shell (there is none in between here)
    let n = runner.iter().take_while(|w| w.split_once('=').is_some_and(|(k, _)| !k.is_empty() && !k.contains('/'))).count();
    let (assign, words) = runner.split_at(n);
    let mut cmd = match words.split_first() {
        None => Command::new(exe),
        Some((prog, args)) => {
            let mut c = Command::new(prog);
            c.args(args).arg(exe);
            c
        }
    };
    crate::setup::host_env(&mut cmd);
    cmd.envs(assign.iter().filter_map(|w| w.split_once('=')));
    // Steam's Proton (and umu-run) run in a container that does not see a dump outside the home folder, /mnt and /media (#142)
    if !cfg!(windows) && std::env::var_os("STEAM_COMPAT_MOUNTS").is_none() && !assign.iter().any(|w| w.starts_with("STEAM_COMPAT_MOUNTS=")) {
        let home = std::env::var_os("HOME").map(PathBuf::from);
        if let Some(m) = container_mounts(&ini_dirs(dir), home.as_deref()) {
            cmd.env("STEAM_COMPAT_MOUNTS", m);
        }
    }
    // umu-run wants a game id (it picks protonfixes for known games from it). Not "0": protonfixes splits the id at '-' and reads the
    // second part (fix.py run_fix), so an id without a '-' ends Play with an IndexError before the game starts (UMU-Proton 11.0-2e).
    // "umu-default" has no game-specific fix and gets only protonfixes' global default.
    if is_umu(runner) && std::env::var_os("GAMEID").is_none() && !assign.iter().any(|w| w.starts_with("GAMEID=")) {
        cmd.env("GAMEID", "umu-default");
    }
    // Crest.exe reads Crest.ini from its working directory: every path comes from there
    cmd.current_dir(dir);
    // the upscaler DLLs ship next to the launcher (upscalers/fsr, upscalers/streamline), which need not be the run folder
    // (on Linux as Crest.exe sees it under Wine: Z:/...)
    if cfg!(windows) {
        cmd.env("NXRT_LAUNCHER_DIR", launcher_dir);
    } else {
        cmd.env("NXRT_LAUNCHER_DIR", crate::dump::game_path(launcher_dir, native));
    }
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x0800_0000); // CREATE_NO_WINDOW: no stray console
    }
    cmd
}

/// `launcher_dir`: the folder the package's upscalers/ is in (the AppImage's folder, not its mount).
/// Whether Play makes the automatic save backup (saves.rs) before the game starts: the launcher's setting, set by main.rs's play before
/// each start (also when the game starts after a pipeline build).
static AUTO_BACKUP: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(true);
pub fn set_auto_backup(on: bool) {
    AUTO_BACKUP.store(on, std::sync::atomic::Ordering::Relaxed);
}

pub fn start(app: &AppHandle, exe: &Path, game_dir: &Path, launcher_dir: &Path, minimize: bool, runner_setting: &str) -> Result<(), String> {
    if busy(app) {
        return Err("The game is already running.".into());
    }
    let native = crate::host::native_game(runner_setting);
    let name = crate::host::game_exe_name(native);
    if !exe.is_file() {
        return Err(format!("{name} was not found at {}. Run Set up first.", crate::dump::fwd(exe)));
    }
    let runner = runner(runner_setting)?;
    let app2 = app.clone();
    let dir = game_dir.to_path_buf();
    let exe = exe.to_path_buf();
    let launcher_dir = launcher_dir.to_path_buf();
    set_status(app, Status { state: "running".into(), message: format!("Starting {name}..."), ..Default::default() });
    std::thread::spawn(move || {
        // a copy of the saves first, when one is due (the first Play, a new launcher, Set up built the game again, a day passed): it
        // never stops the game from starting
        if AUTO_BACKUP.load(std::sync::atomic::Ordering::Relaxed) {
            match crate::saves::auto_backup(&dir, &exe, env!("CARGO_PKG_VERSION")) {
                Ok(Some(b)) => eprintln!("saves: backed up as {} ({} files)", b.name, b.files),
                Ok(None) => {}
                Err(e) => eprintln!("saves: no backup before play: {e}"),
            }
        }
        let mut cmd = game_command(&exe, &dir, &launcher_dir, &runner, native);
        let started = SystemTime::now();
        let mut child = match cmd.spawn() {
            Ok(c) => c,
            Err(e) => {
                let what = if runner.is_empty() { String::new() } else { format!(" ({})", runner.join(" ")) };
                set_status(&app2, Status { state: "exited".into(), crashed: true, message: format!("Could not start {name}: {e}{what}"), ..Default::default() });
                return;
            }
        };
        set_status(&app2, Status { state: "running".into(), message: format!("{name} started (process {})", child.id()), ..Default::default() });
        if minimize {
            if let Some(w) = app2.get_webview_window("main") {
                let _ = w.minimize();
            }
        }
        let (code, wait_err) = match child.wait() {
            Ok(s) => (s.code(), None),
            Err(e) => (None, Some(e.to_string())),
        };
        let (files, crashed, message) = how_it_ended(&dir, started, code, wait_err.as_deref(), name);
        set_status(&app2, Status { state: "exited".into(), code, crashed, files, message, ..Default::default() });
        if minimize {
            if let Some(w) = app2.get_webview_window("main") {
                let _ = w.unminimize();
                let _ = w.set_focus();
            }
        }
    });
    Ok(())
}

/// How a run of Crest.exe in `dir` that began at `started` ended: the report files, whether it crashed, and the message for the
/// player (the cause the game wrote, the processor, a missing DLL, or the exit code). Play and `--play` (prepare.rs) both say it.
pub(crate) fn how_it_ended(dir: &Path, started: SystemTime, code: Option<i32>, wait_err: Option<&str>, name: &str) -> (Vec<ReportFile>, bool, String) {
    let files = report_files(&dir, started);
    let crash_file = files.iter().any(|f| f.fresh && f.name != "Crest.log");
    let crashed = crash_file || code.map_or(true, |c| c != 0);
    // Code 4 is both the CPU check's exit and the crash handler's: only a fresh Crest_fatal.txt means the processor (#82).
    // Crest_fatal.txt is also written for other problems found before the game starts (the game's files cannot be read, #142):
    // those show its explanation, after its first line
    let fatal_text = files
        .iter()
        .any(|f| f.fresh && f.name == "Crest_fatal.txt")
        .then(|| std::fs::read_to_string(dir.join("Crest_fatal.txt")).unwrap_or_default());
    let cpu_fatal = fatal_text.as_deref().is_some_and(|t| t.is_empty() || t.starts_with("fefw cannot start on this processor"));
    let mut other_fatal = fatal_text.filter(|_| !cpu_fatal).map(|t| fatal_message(&t)).filter(|m| !m.is_empty());
    // a crash report that starts with the cause the game found beforehand (an incomplete dump, #64)
    if other_fatal.is_none() && files.iter().any(|f| f.fresh && f.name == "Crest_crash.txt") {
        let report = std::fs::read_to_string(dir.join("Crest_crash.txt")).unwrap_or_default();
        other_fatal = likely_cause(&report);
        // a crash inside a code mod's DLL (the report's "  in <module>+0x" line), by this run's code-mod results
        if other_fatal.is_none() {
            let since = started.duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0).saturating_sub(2);
            if let Some((folder, dll)) = crate::mods::last_run(&dir).filter(|r| r.at >= since).and_then(|r| crate::mods::crashed_in(&report, &r)) {
                other_fatal = Some(format!(
                    "The game stopped inside the code mod {folder} ({dll}). Switch its exefs part off on the Mods page and play again; if the game then runs, the mod may not work with this version."
                ));
            }
        }
    }
    let message = match (wait_err, code) {
        (Some(e), _) => format!("Lost track of {name}: {e}"),
        (None, Some(0)) => format!("{name} exited normally."),
        (None, Some(_)) if other_fatal.is_some() => other_fatal.unwrap_or_default(),
        (None, Some(4)) if cpu_fatal => match crate::cpu::build_variant() {
            // Crest.exe was built for another processor (the folder moved, the processor changed): Set up builds the one for this
            Some(_) => format!("{name} stopped before the game started: it was built for a processor with features this one lacks (Crest_fatal.txt says which). Run Set up again: it builds the version of the game for this processor."),
            None => format!("{name} stopped before the game started: this processor lacks CMPXCHG16B, SSE4.2 or POPCNT, which the game needs (an Intel Core i3 / i5 / i7 of 2008 or an AMD FX of 2011, or newer). Crest_fatal.txt says which."),
        },
        // Windows could not load a DLL the game needs (STATUS_DLL_NOT_FOUND), or one is from another version
        // (STATUS_ENTRYPOINT_NOT_FOUND / STATUS_ORDINAL_NOT_FOUND): most often an antivirus took fefw_rt.dll away, or an update
        // replaced it while Crest.exe stayed the older build. Crest.exe only: the native Linux game has no such codes.
        (None, Some(c)) if name.ends_with(".exe") && c as u32 == 0xC000_0135 => DLL_MISSING.to_string(),
        (None, Some(c)) if name.ends_with(".exe") && matches!(c as u32, 0xC000_0139 | 0xC000_0138) => DLL_MISMATCH.to_string(),
        (None, Some(c)) => format!("{name} exited with code {} (0x{:08X}).", c, c as u32),
        (None, None) => format!("{name} was ended by the system."),
    };
    (files, crashed, message)
}

/// STEAM_COMPAT_MOUNTS for the folders the game reads (`dirs`, Linux paths) that Steam's container cannot see by itself, or None.
/// Proton 8 and newer run inside the Steam Linux Runtime, which shares only the home folder, /mnt, /media, /run/media and Steam's
/// libraries: a dump in /games or /cracks does not exist inside it, and the game aborts on its first file (#142). Folders inside
/// another one listed are left out; a path holding ':' (the list separator) cannot be passed.
pub fn container_mounts(dirs: &[PathBuf], home: Option<&Path>) -> Option<String> {
    let shared = ["/mnt", "/media", "/run/media"];
    let mut out: Vec<&Path> = vec![];
    for d in dirs {
        let s = d.to_string_lossy();
        if !s.starts_with('/') || s.contains(':') || shared.iter().any(|p| d.starts_with(p)) || home.is_some_and(|h| d.starts_with(h)) {
            continue;
        }
        if !out.iter().any(|k| d.starts_with(k)) {
            out.retain(|k| !k.starts_with(d));
            out.push(d);
        }
    }
    (!out.is_empty()).then(|| out.iter().map(|d| d.to_string_lossy().into_owned()).collect::<Vec<_>>().join(":"))
}

/// The Linux folders Crest.ini in `dir` points the game at ([fs] romfs, exefs, mods, [aoc] dir; Z:/x is /x) and the run folder.
fn ini_dirs(dir: &Path) -> Vec<PathBuf> {
    let ini = crate::ini::Ini::parse(&std::fs::read_to_string(crate::settings::game_ini(dir)).unwrap_or_default());
    let mut v = vec![dir.to_path_buf()];
    for (s, k) in [("fs", "romfs"), ("fs", "exefs"), ("fs", "mods"), ("aoc", "dir")] {
        let p = ini.get(s, k).unwrap_or_default().replace('\\', "/");
        if let Some(rest) = p.strip_prefix("Z:").or_else(|| p.strip_prefix("z:")) {
            v.push(PathBuf::from(rest));
        } else if p.starts_with('/') {
            v.push(PathBuf::from(p));
        }
    }
    v
}

/// "The game stopped: <cause>" from a crash report whose first line is "LIKELY CAUSE: <cause>" (runtime crash_set_hint), else None.
fn likely_cause(report: &str) -> Option<String> {
    let cause = report.lines().next()?.strip_prefix("LIKELY CAUSE: ")?.trim();
    (!cause.is_empty()).then(|| format!("The game stopped: {cause}"))
}

/// The explanation in Crest_fatal.txt: the text after its first line (a heading), on one line.
fn fatal_message(text: &str) -> String {
    let body = text.split_once('\n').map_or(text, |(_, rest)| rest);
    body.split_whitespace().collect::<Vec<_>>().join(" ")
}

pub fn open_with_shell(path: &Path) -> Result<(), String> {
    let mut c = Command::new(if cfg!(windows) { "explorer.exe" } else { "xdg-open" });
    crate::setup::host_env(&mut c);
    c.arg(path).spawn().map(|_| ()).map_err(|e| format!("Could not open {}: {}", path.display(), e))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    #[cfg(target_os = "linux")]
    fn command_runs_elf_directly_or_passes_the_pe_to_the_runner() {
        let dir = Path::new("/srv/Crest run");
        let launcher = Path::new("/opt/Crest package");
        let custom = "WINEPREFIX=/prefix GAMEID=123 STEAM_COMPAT_MOUNTS=/srv /opt/umu-run --flag";
        assert!(runner("native").unwrap().is_empty());
        let compat = runner(custom).unwrap();
        for (setting, name) in [("native", "Crest"), (custom, "Crest.exe")] {
            let native = crate::host::native_game(setting);
            let exe = dir.join(name);
            let cmd = game_command(&exe, dir, launcher, &compat, native);
            let env = |key: &str| cmd.get_envs().find_map(|(k, v)| (k == key).then_some(v).flatten());
            assert_eq!(cmd.get_current_dir(), Some(dir));
            if native {
                assert_eq!(cmd.get_program(), exe.as_os_str());
                assert_eq!(cmd.get_args().len(), 0);
                assert_eq!(env("NXRT_LAUNCHER_DIR").unwrap(), "/opt/Crest package");
                for key in ["WINEPREFIX", "GAMEID", "STEAM_COMPAT_MOUNTS"] {
                    assert!(env(key).is_none());
                }
            } else {
                assert_eq!(cmd.get_program(), "/opt/umu-run");
                assert_eq!(cmd.get_args().collect::<Vec<_>>(), [std::ffi::OsStr::new("--flag"), exe.as_os_str()]);
                assert_eq!(env("NXRT_LAUNCHER_DIR").unwrap(), "Z:/opt/Crest package");
                assert_eq!(env("WINEPREFIX").unwrap(), "/prefix");
                assert_eq!(env("GAMEID").unwrap(), "123");
                assert_eq!(env("STEAM_COMPAT_MOUNTS").unwrap(), "/srv");
            }
        }
    }

    #[test]
    fn a_fatal_file_gives_its_explanation() {
        let t = "fefw cannot find the game's files.\n\nThe game's files cannot be read:\n  /x/romfs\n\nRun Set up again.\n";
        assert_eq!(fatal_message(t), "The game's files cannot be read: /x/romfs Run Set up again.");
        assert_eq!(fatal_message(""), "");
        assert_eq!(likely_cause("LIKELY CAUSE: the files are incomplete.\n\nHOST EXCEPTION").as_deref(), Some("The game stopped: the files are incomplete."));
        assert_eq!(likely_cause("HOST EXCEPTION 0xC0000005\n"), None);
    }

    #[test]
    fn folders_outside_the_container_are_mounted() {
        let p = |s: &str| PathBuf::from(s);
        let home = p("/home/me");
        let dirs = [p("/home/me/fefw"), p("/cracks/ROMs/FEFW/romfs"), p("/cracks/ROMs/FEFW/exefs"), p("/cracks/ROMs"), p("/mnt/sd/x"), p("/run/media/me/sd")];
        assert_eq!(container_mounts(&dirs, Some(&home)).as_deref(), Some("/cracks/ROMs"));
        assert_eq!(container_mounts(&[p("/home/me/a"), p("/media/b"), p("/a:b")], Some(&home)), None);
        assert_eq!(container_mounts(&[p("/games/r"), p("/srv/d")], None).as_deref(), Some("/games/r:/srv/d"));
    }

    #[test]
    fn a_runner_setting_is_split_into_words() {
        if cfg!(windows) {
            assert!(runner("wine").unwrap().is_empty());
        } else {
            assert_eq!(runner("  env WINEPREFIX=/p  wine ").unwrap(), ["env", "WINEPREFIX=/p", "wine"]);
            assert_eq!(runner(r#""/s/Proton - Experimental/proton" run"#).unwrap(), ["/s/Proton - Experimental/proton", "run"]);
            assert_eq!(runner(r"/a\ b/wine '' x").unwrap(), ["/a b/wine", "", "x"]);
            assert!(is_umu(&words("env GAMEID=1 /usr/bin/umu-run")));
            assert!(is_umu(&words("env -u WINEPREFIX -i umu-run")));
            assert!(is_umu(&words("PROTONPATH=/p umu-run")));
            assert_eq!(words(r#""C:\games" "a\"b""#), [r"C:\games", r#"a"b"#]);
            assert!(!is_umu(&words("wine")));
            let vdf = "\"path\"\t\t\"/mnt/a b\"\n  \"require_tool_appid\" \"1628350\"\n";
            assert_eq!(vdf_values(vdf, "path"), ["/mnt/a b"]);
            assert_eq!(vdf_values(vdf, "require_tool_appid"), ["1628350"]);
        }
    }
}

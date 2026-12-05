// SPDX-License-Identifier: GPL-3.0-or-later
//! `Crest-launcher.exe --status --game <dump folder or .nup>`: whether the game in the folder is set up and current for this release,
//! and where its files are, for a launcher that hosts Crest (docs/HOSTING.md) and shows Play or Set up from it. It prints one JSON
//! object on stdout and exits 0 when the game is ready to play, 3 when it is not.
//!
//! "Ready" is what this launcher's own Play asks for (setup::complete): every Set up step done. In the release package that means
//! Crest.exe and its finished build record match this release, these tools and this processor (fefw_build.py --check), the shaders
//! are translated with this release's translator, and Crest.ini points at the game files given. A new release that needs a new
//! build therefore reads as "setup" with the check's reason.
//!
//! It builds, unpacks and downloads nothing. The one write it can make is the game's own: a folder that has only the old fefw.ini
//! gets a Crest.ini copy of it (settings::game_ini), as the game does at its start.

use super::{dump, game_dir_of, need_repo, nup, nup_dir, paths, settings, setup, Config};
use crate::cli::{game_arg, launcher_options};
use serde::Serialize;
use std::io::Write;
use std::path::Path;

/// The version of this JSON: a host refuses (or ignores) a format it does not know.
const FORMAT: u32 = 1;

#[derive(Serialize)]
struct Status {
    format: u32,
    /// this release (tauri.conf.json's version, which the release workflow checks Cargo.toml against)
    version: &'static str,
    /// "ready": Crest.exe can be started; "setup": run --prepare (again); "no_game": the game files given are missing or unusable
    state: &'static str,
    /// why, in words a player can act on
    message: String,
    /// Set up's checklist, as the Setup page shows it (empty when the game files could not be read)
    steps: Vec<Step>,
    paths: Files,
}

#[derive(Serialize)]
struct Step {
    id: String,
    title: String,
    /// "done" or "todo"
    state: String,
}

/// Where things are, as absolute paths with forward slashes.
#[derive(Serialize)]
struct Files {
    /// the game folder: Crest.exe's working directory
    install: String,
    /// what to start (Crest.exe; on Linux with the native runner, Crest)
    exe: String,
    /// Crest.ini, the game's settings (runtime/docs/CONFIG.md)
    config: String,
    /// controls.ini, the play-mode settings; the game writes it at its first start
    controls: String,
    /// the mods folder, one folder per mod (romfs/ and exefs/ in it)
    mods: String,
    /// the saves ([fs] save_dir of Crest.ini, relative to the game folder; default save)
    saves: String,
    /// the game's log ([log] path; default Crest.log)
    log: String,
    /// Set up's own log
    setup_log: String,
}

pub fn run(args: &[String]) -> i32 {
    let s = status(args);
    let mut out = std::io::stdout().lock();
    let _ = writeln!(out, "{}", serde_json::to_string(&s).unwrap_or_default());
    let _ = out.flush();
    if s.state == "ready" { 0 } else { 3 }
}

fn status(args: &[String]) -> Status {
    let mut cfg = Config::default();
    launcher_options(&mut cfg);
    let native = crate::host::native_game(&cfg.runner);
    let repo = match need_repo(&cfg) {
        Ok(r) => r,
        // no package and no checkout around the launcher: the paths are where the package would have them
        Err(e) => return answer("setup", e, vec![], files(&crate::exe_dir(), None, native, None)),
    };
    let install = game_dir_of(&cfg, &repo);
    let fallback = || files(&install, Some(&repo), native, None);
    let Some(game) = game_arg(args) else {
        return answer("no_game", "No game files were given: --status needs --game <your dump folder or .nup file>.".into(), vec![], fallback());
    };
    cfg.dump_dir = game.clone();
    // prepare unpacks a .nup into the game folder and the game reads that: the unpack counts, also when the package is gone since
    let given = Path::new(&game);
    if nup::is_named(given) {
        match nup_dir(&cfg) {
            Ok(dir) if nup::unpacked(given, &dir) => cfg.dump_dir = dump::fwd(&dir),
            _ if given.is_file() => return answer("setup", "Your .nup package is not unpacked yet: Set up unpacks it.".into(), vec![], fallback()),
            _ => return answer("no_game", format!("The .nup package {game} was not found."), vec![], fallback()),
        }
    }
    let p = match paths(&cfg) {
        Ok(p) => p,
        Err(e) => return answer("no_game", e, vec![], fallback()),
    };
    let steps = setup::steps(&p, None);
    let todo: Vec<&setup::StepState> = steps.iter().filter(|s| s.state != "done").collect();
    let why = setup::package_build_reason(&p);
    let message = if todo.is_empty() {
        "Ready to play".to_string()
    } else {
        let names: Vec<&str> = todo.iter().map(|s| s.title.as_str()).collect();
        let build = todo.iter().any(|s| s.id == "build") && !why.is_empty();
        format!("Set up is needed: {}{}.", names.join(", "), if build { format!(" ({why})") } else { String::new() })
    };
    let list = steps.iter().map(|s| Step { id: s.id.clone(), title: s.title.clone(), state: if s.state == "done" { "done".into() } else { "todo".into() } }).collect();
    answer(if todo.is_empty() { "ready" } else { "setup" }, message, list, files(&install, Some(&repo), native, Some(&p)))
}

fn answer(state: &'static str, message: String, steps: Vec<Step>, paths: Files) -> Status {
    Status { format: FORMAT, version: env!("CARGO_PKG_VERSION"), state, message, steps, paths }
}

/// The files of the game folder. The exe comes from Set up's paths when the game files could be read, else from where the release
/// package (or a checkout) builds it.
fn files(install: &Path, repo: Option<&Path>, native: bool, p: Option<&setup::Paths>) -> Files {
    let ini = crate::ini::Ini::parse(&std::fs::read_to_string(install.join(settings::GAME_INI)).unwrap_or_default());
    let at = |section: &str, key: &str, default: &str| {
        let v = ini.get(section, key).map(|v| v.trim().to_string()).filter(|v| !v.is_empty()).unwrap_or_else(|| default.to_string());
        dump::fwd(&dump::host_path(&v, install))
    };
    let exe = match (p, repo) {
        (Some(p), _) => p.exe(),
        (None, Some(repo)) if crate::package_tools().is_none() => setup::exe_path(repo, native),
        _ => install.join(crate::host::game_exe_name(native)),
    };
    Files {
        install: dump::fwd(install),
        exe: dump::fwd(&exe),
        config: dump::fwd(&install.join(settings::GAME_INI)),
        controls: dump::fwd(&install.join(settings::CONTROLS_INI)),
        mods: dump::fwd(&install.join("mods")),
        saves: at("fs", "save_dir", "save"),
        log: at("log", "path", "Crest.log"),
        setup_log: p.map(|p| dump::fwd(&p.log())).unwrap_or_else(|| dump::fwd(&install.join("setup.log"))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn files_follow_crest_ini() {
        let dir = std::env::temp_dir().join(format!("crest_status_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let f = files(&dir, None, false, None);
        assert_eq!(f.saves, dump::fwd(&dir.join("save")));
        assert_eq!(f.log, dump::fwd(&dir.join("Crest.log")));
        assert_eq!(f.exe, dump::fwd(&dir.join(crate::host::game_exe_name(false))));
        let elsewhere = dump::fwd(&std::env::temp_dir().join("my saves"));
        std::fs::write(dir.join(settings::GAME_INI), format!("[fs]\nsave_dir = {elsewhere}\n[log]\npath = logs/game.log\n")).unwrap();
        let f = files(&dir, None, false, None);
        assert_eq!(f.saves, elsewhere);
        assert_eq!(f.log, dump::fwd(&dir.join("logs/game.log")));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_json_names_its_format_and_state() {
        let s = answer("no_game", "x".into(), vec![], files(Path::new("C:/g"), None, false, None));
        let v = serde_json::to_value(&s).unwrap();
        assert_eq!(v["format"], 1);
        assert_eq!(v["state"], "no_game");
        assert!(v["paths"]["config"].as_str().unwrap().ends_with("/Crest.ini"));
    }
}

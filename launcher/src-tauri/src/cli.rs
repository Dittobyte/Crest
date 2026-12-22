// SPDX-License-Identifier: GPL-3.0-or-later
//! The launcher's modes without a window, for a launcher that hosts Crest (the contract is docs/HOSTING.md). Each prints to stdout and
//! exits; without one of these flags the launcher opens its window as it always has.
//! - `--prepare`: Set up from the player's game files (prepare.rs)
//! - `--status`: whether the game in the folder is set up and current, and where its files are (status.rs)
//! - `--describe-settings`: the settings of Crest.ini and controls.ini a host can offer (host_settings.rs)
//! - `--play`: start the set-up game without the window and wait for it, for RecompLauncher's start (prepare.rs play)

use super::Config;
use std::path::PathBuf;

/// The exit code of the mode the command line asks for, once it has run; None opens the window.
pub fn run(args: &[String]) -> Option<i32> {
    let has = |flag: &str| args.iter().any(|a| a == flag);
    let mode: fn(&[String]) -> i32 = if has("--prepare") {
        crate::prepare::run
    } else if has("--status") {
        crate::status::run
    } else if has("--describe-settings") {
        |_| crate::host_settings::run()
    } else if crate::prepare::play_wanted(args) {
        // RecompLauncher's start (recomplauncher.json): the game without the window, with the same standard handles as the modes above
        crate::prepare::play
    } else {
        return None;
    };
    crate::std_handles::prepare();
    Some(mode(args))
}

/// The value of an option written as `--name value` or `--name=value`. None when it is missing or empty.
pub fn value(args: &[String], name: &str) -> Option<String> {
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

/// `--game`, made absolute against the current folder. A relative dump would be written into Crest.ini as it is, where the game
/// reads it relative to its own folder, not the host's.
pub fn game_arg(args: &[String]) -> Option<String> {
    let given = value(args, "--game")?;
    Some(std::path::absolute(&given).map(|p| crate::dump::fwd(&p)).unwrap_or(given))
}

/// The launcher's own options that change what Set up builds (its Settings page: build processes; on Linux the runner), read from its
/// launcher.json in the app config folder as Tauri keeps it, without Tauri. A player who uses both this launcher and a host then
/// gets the same build from either; without the file, the defaults.
pub fn launcher_options(cfg: &mut Config) {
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
    // the Setup page's choices for a dump of more than one version: the version, and a patch dump's base game files (dump.rs)
    cfg.game_build = own.game_build;
    cfg.base_dump_dir = own.base_dump_dir;
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(list: &[&str]) -> Vec<String> {
        list.iter().map(|s| s.to_string()).collect()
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
    fn a_similar_option_is_not_taken_for_it() {
        assert_eq!(value(&args(&["--gamedir=x"]), "--game"), None);
    }

    #[test]
    fn the_game_is_made_absolute() {
        let g = game_arg(&args(&["--status", "--game=mydump"])).unwrap();
        assert!(std::path::Path::new(&g).is_absolute(), "{g}");
        assert!(g.ends_with("/mydump"), "{g}");
    }

    #[test]
    fn no_flag_opens_the_window() {
        assert_eq!(run(&args(&["--game", "D:/dump"])), None);
    }
}

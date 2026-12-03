// SPDX-License-Identifier: GPL-3.0-or-later

use std::process::Command;

/// Only an explicit Runner choice enables native play. An empty Runner still auto-detects Proton/Wine.
// After Recompia (Dittobyte/Recompia, launcher/src-tauri/src/host.rs at cc422cb3).
pub fn native_game(runner: &str) -> bool {
    cfg!(target_os = "linux") && runner.trim() == "native"
}

pub fn game_exe_name(native: bool) -> &'static str {
    if native { "Crest" } else { "Crest.exe" }
}

pub const NATIVE_RUNTIME: &str = "libfefw_rt.so";

/// L9's player builder defaults to ELF on Linux, so the Proton path must ask for PE explicitly.
pub fn player_target(cmd: &mut Command, native: bool) {
    if cfg!(target_os = "linux") {
        cmd.args(["--target", if native { "linux" } else { "windows" }]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_native_choice_on_linux_enables_native_play() {
        for runner in ["", "wine", "umu-run", "native run", "/opt/native"] {
            assert!(!native_game(runner));
        }
        assert_eq!(native_game(" native "), cfg!(target_os = "linux"));
        assert_eq!(game_exe_name(native_game("native")), if cfg!(target_os = "linux") { "Crest" } else { "Crest.exe" });
    }

    #[test]
    fn player_build_and_check_use_the_same_target() {
        for (runner, target) in [("", "windows"), ("native", "linux")] {
            let mut cmd = Command::new("python");
            player_target(&mut cmd, native_game(runner));
            let args = cmd.get_args().collect::<Vec<_>>();
            if cfg!(target_os = "linux") {
                assert_eq!(args, ["--target", target]);
            } else {
                assert!(args.is_empty());
            }
        }
    }
}

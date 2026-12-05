// SPDX-License-Identifier: GPL-3.0-or-later
//! The standard handles of the launcher's window-less modes (cli.rs). Nothing to do outside Windows.
//!
//! On Windows the release launcher is a GUI program (windows_subsystem = "windows"):
//! - Started from a console without redirection it has no stdout, so it attaches to the parent's console and writes there. The
//!   console does not wait for a GUI program, so a person typing the flags sees the output after the prompt; a host launcher
//!   redirects stdout and is not affected.
//! - A host's pipes arrive as inheritable handles, and every program Set up starts (Python, the compilers) would inherit them:
//!   a host reading stdout to its end would then wait for the last compiler after `done` or `cancelled`. The handles are made
//!   non-inheritable before any child starts; a child that is meant to share one still gets its own copy (std duplicates it).

#[cfg(windows)]
mod win {
    pub type Handle = isize;
    pub const STD_INPUT: u32 = -10i32 as u32;
    pub const STD_OUTPUT: u32 = -11i32 as u32;
    pub const STD_ERROR: u32 = -12i32 as u32;
    pub const ATTACH_PARENT_PROCESS: u32 = u32::MAX;
    pub const HANDLE_FLAG_INHERIT: u32 = 1;

    #[link(name = "kernel32")]
    extern "system" {
        pub fn GetStdHandle(which: u32) -> Handle;
        pub fn SetStdHandle(which: u32, handle: Handle) -> i32;
        pub fn SetHandleInformation(handle: Handle, mask: u32, flags: u32) -> i32;
        pub fn AttachConsole(process: u32) -> i32;
    }
}

/// Call once at the start of a window-less mode, before anything is printed or started.
pub fn prepare() {
    #[cfg(windows)]
    unsafe {
        use std::os::windows::io::IntoRawHandle;
        use win::*;
        let missing = |h: Handle| h == 0 || h == -1;
        if missing(GetStdHandle(STD_OUTPUT)) && AttachConsole(ATTACH_PARENT_PROCESS) != 0 {
            for which in [STD_OUTPUT, STD_ERROR] {
                if missing(GetStdHandle(which)) {
                    if let Ok(con) = std::fs::OpenOptions::new().read(true).write(true).open("CONOUT$") {
                        SetStdHandle(which, con.into_raw_handle() as Handle);
                    }
                }
            }
        }
        for which in [STD_INPUT, STD_OUTPUT, STD_ERROR] {
            let h = GetStdHandle(which);
            if !missing(h) {
                SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
            }
        }
    }
}

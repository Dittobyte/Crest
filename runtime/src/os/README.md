<!--
// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
-->

# Crest's Linux shim

The shim implements the Win32 calls Crest needs on Linux x86-64 (glibc).
Only the native Linux build (`NXRT_LINUX_NATIVE`) compiles it and resolves
`<windows.h>` through `compat/`. Windows builds use the real SDK and never
compile the shim.

The source is Recompia's `runtime/src/os` at commit `cc422cb3`. Authors in that
folder's history are mishap, featureJosh, Copexit, mikeydoom, BrendoAlmeida,
drako, Exonot, Pedro, and Piktrip.

Crest maintains its own copy. To port a Recompia fix, diff Recompia's
`runtime/src/os` against `cc422cb3` and bring over the relevant change.
Crest-only platform needs belong in `nx_os_*` functions declared in
`nx_os_crest.h` (Windows side inline, Linux side in `os_posix_crest_*.cpp`), not in new Win32 emulation.

Named mutexes use a shared flock for name lifetime and a robust process-shared
mutex for ownership. Names are scoped to one effective UID and runtime directory.
The files use a stable name hash and live in `$XDG_RUNTIME_DIR`, or in `/tmp` if
the runtime directory is unavailable. Cooperating processes must use the same
directory. Lock files stay in place so waiters cannot end up on different inodes.
An owner can acquire recursively. A surviving holder receives
`WAIT_ABANDONED` after the owner dies without releasing the mutex. When no
handles remain, the next creation starts a fresh object.

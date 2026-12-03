# Native Linux: port plan

Status: **plan only, no runtime code changed.** Written 2026-12-03 against Crest `ed53ec6` and Recompia `608a924c`. Recompia's
native Linux port landed in `a2f42a19` (2026-11-11), with follow-ups `60224b7f`, `8588ea8b`, `ea1e04ee`, `ca95b202`, `233b5c3d`
and `9b3a4708`. A bare path is Crest; "Recompia `x:n`" is `x:n` in Recompia **at `608a924c`** (`git show 608a924c:x`). The
Recompia checkout this was read from has an uncommitted refactor on top (branch `refactor/583-host-platform-modules`, which
splits `os_posix.cpp` and `nx_os.h` into per-topic files); this plan cites the committed layout, and the port should take
whichever layout Recompia has committed when L1 starts. Counts can be re-run with the commands in the appendix.

Goal: Crest runs on x86-64 Linux as an ELF executable against the system's Vulkan driver, with no Proton, Wine or umu-run in
the path. Today Linux players run `Crest.exe` through a runner: the launcher's setting, else Steam's Proton, else `umu-run`,
else `wine` (`launcher/src-tauri/src/play.rs:2-3`, `:66-86`). That path brings Steam's container and its mount rules
(`play.rs:250-255`, `game-build/fefw/src/fefw_main.cpp:122-126`), `Z:/` paths in `Crest.ini`
(`launcher/src-tauri/src/dump.rs:52-58`), and umu's game-id handling (`play.rs:257-260` sets `GAMEID=0` for umu-run when none
is given). This week's Play failure was reported as a umu/protonfixes crash with that `GAMEID=0`; it was not reproduced for this
plan.

---

## 0. Summary

- **The lifter needs no change for a Clang/Zig Linux target.** The generated code is portable C++; the compiler-specific
  branches in `recomp/include/nxrecomp/cxx.h` are three `_MSC_VER` arms with GCC/Clang twins (`cxx.h:131-139`, `:293-305`).
  The flat-dispatch fast path uses `__builtin_rotateright64` (`cxx.h:767`), a Clang builtin, so GCC is not a supported compiler
  for lifted code without a change (`std::rotr`) and a test. Recompia reached the same conclusion for its lift (Recompia
  `docs/linux-port.md:16-17`).
- **Crest is more Win32-bound than Recompia was** (96 files / 57,383 lines against 80 / 38,440, §1.1). 66 of those files
  (43,787 lines) also exist in Recompia at `608a924c`, where the POSIX build compiles or excludes them. A shared path is not proof
  that Crest's version compiles: many of these files have diverged (§1.2).
- **Recompia's shim carries over nearly as is** (Recompia `runtime/src/os/` at `608a924c`: `nx_os.h`, `nx_os_internal.h`,
  `os_posix*.cpp`, 18 `compat/` headers, 6,643 lines): same license, same `HANDLE`/`SRWLOCK`/`VirtualAlloc` surface, and the
  same trick of resolving `<windows.h>` to a compat header on non-Windows builds only (Recompia `runtime/CMakeLists.txt:125-128`).
- **Crest-only work**: the console core scheduler (affinity and priority, which the shim leaves without effect on Linux), the
  render queue's 64-bit address wait, an x86-64 `CONTEXT` for the unmapped-address handler, the flat call table's image base,
  runtime PGO, the player build's CPU variants, dav1d's Windows-only build, and the vendor upscalers (Streamline, XeSS, FSR and
  DLSS-G are Windows DLLs).
- **First native frame of the game: step L5** (§3). L1-L4 build and test the runtime and the graphics shell without the game.
- **Native becomes the Linux default only by the owner's decision after an A/B against Proton** (§4, and the policy note in §3).
  Until then it is an opt-in runner.

---

## 1. How far Crest has diverged at the points the port touches

### 1.1 Win32 coupling, counted Recompia's way

Recompia's macOS plan counted the files in `runtime/src`, `runtime/games`, `runtime/apps` and `game-build/src` that include
`<windows.h>`, `<winsock2.h>` or a Win32-only SDK header, and summed their `wc -l` (Recompia `docs/macos-port.md:29-33`: 80
files, 38,520 lines). That figure is the "38.5k Win32 call sites" of Recompia `docs/linux-port.md:9`; it counts lines of coupled
files, not call sites. Run over Recompia at the commit that plan was written against (`5f98748`, Recompia
`docs/macos-port.md:13`), the matcher in the appendix gives 80 files and 38,440 lines (78 / 38,241 for `<windows.h>` alone), so
the method reproduces their figure within 80 lines. Crest's `game-build/src` is `game-build/fefw/src`.

| Tree | Files | Lines |
|---|---|---|
| Recompia `5f98748` (before its port) | 80 | 38,440 |
| **Crest `ed53ec6`** | **96** | **57,383** |
| of which also present, same path, in Recompia `608a924c` | 66 | 43,787 |
| of which absent from Recompia `608a924c` | 30 | 13,596 |

(Against Recompia `5f98748` instead, 74 files / 47,563 lines have a same-path twin.) For Crest the SDK-header patterns add nothing
over `<windows.h>` alone: every coupled file includes it.

Crest by area (files / lines): `src/gfx` 29 / 27,619; `src/services` 14 / 8,296; `src/diag` 13 / 4,554; `src/kernel` 16 / 4,383;
`src/mem` 3 / 2,832; `src/media` 2 / 2,581; `src/testtools` 3 / 1,562; `apps/launcher` 5 / 1,365 (the old Win32 launcher, not
ported, as Recompia decided in `docs/macos-port.md:198-217`); `games/Crest` 2 / 915; `src/core` 3 / 807; `game-build/fefw/src`
2 / 711; `src/os` 1 / 594; `src/eh` 1 / 580; `src/timestep` 1 / 516; `src/host_device.cpp` 68.

The largest coupled files with no Recompia twin: `gfx/play/play.cpp` (1,529), `media/movie_vdec.cpp` (1,032), `gfx/haptic.cpp`
(831), `gfx/nvn/nvn_cmdq.cpp` (787), `gfx/extras/framegen.cpp` (745), `mem/unmapped.cpp` (724), `services/mods_dll.cpp` (707),
`game-build/fefw/src/fefw_main.cpp` (669), `gfx/extras/framegen_ffx.cpp` (619), `os/sync.cpp` (594),
`gfx/extras/temporal_xess.cpp` (588).

**Calls against the shim.** The coupled files call 562 distinct identifiers that start with a capital letter and are followed
by `(`; 150 of them appear in Recompia's shim sources at `608a924c` (appendix). Most of the other 412 are not Win32 (ImGui,
Crest's own types and macros). The Win32 calls among them that the shim does **not** provide:

| Group | Calls | Where |
|---|---|---|
| Address waits | `WaitOnAddress`, `WakeByAddressSingle` | `gfx/nvn/nvn_cmdq.cpp:74`, `:148`, `:750`, `:761` (`:28` links `synchronization.lib`) |
| Thread placement and power | `SetThreadInformation(ThreadPowerThrottling)`, `GetSystemCpuSetInformation`, `SetProcessAffinityMask` | `gfx/nvn/nvn_gpl.cpp:367`, `:679-693` (hybrid-CPU detection), `:759`; `nvn_texup.cpp:129`; `media/movie_vdec.cpp:165`; `kernel/cpu_limit.cpp:92` |
| CPU and process diagnostics | `GetSystemTimes`, `RegGetValueW`, `QueryWorkingSetEx`, `K32GetProcessMemoryInfo`, `InitializeProcessForWsWatch`/`GetWsChangesEx`, `HeapAlloc`/`GetProcessHeaps`, `GetModuleInformation` | `diag/cpu_info.cpp:125`, `:245`; `gfx/nvn/nvn_gpu_texture.cpp:4437-4545`; `diag/fault_watch.cpp` and other `src/diag` files |
| Host unwinding | `RtlCaptureContext`, `RtlLookupFunctionEntry`, `RtlPcToFileHeader` | `src/diag` (stack walks for reports) |
| Loaded-module scan | `Module32FirstW`/`Module32NextW` | `gfx/extras/temporal_dlss.cpp:120` |
| Registry | `RegOpenKeyExW`, `RegEnumValueW` | `gfx/vk_layer_filter.cpp:209-221` (inside `#ifdef _WIN32` from `:198`) |
| Folders of vendor DLLs | `GetEnvironmentVariableW`, `GetCurrentDirectoryW` | `temporal_dlss.cpp:72-76`, `temporal_xess.cpp:145-147`, `ffx_files.cpp:55-58` |
| Display | DXGI, `QueryDisplayConfig`, `DisplayConfigGetDeviceInfo` | `gfx/extras/win_display.cpp:58`, `:78`, `:100-113`, `:156-182` |
| Audio (COM) | XAudio2; WASAPI `EnumAudioEndpoints` | `services/audio_xaudio2.cpp`; `services/audio_devices.cpp:30`, `:76` |
| Media Foundation | `MF*`, `SHCreateMemStream` | `media/movie_mf.cpp:363` and the rest of that file (dropped on POSIX, as Recompia does at `runtime/CMakeLists.txt:96`) |
| Misc | `GetTimeZoneInformationForYear`, `GetSystemPowerStatus`, `GetFileAttributesExA` | `services/timezone.cpp`, `src/diag`, `gfx/overlay.cpp:605` |

`MulDiv`, `SendMessageW` and the other window calls belong to the old launcher (`runtime/apps/launcher/main.cpp:662`, `ui.h`), which
is not built on Linux. This is a regex over the source, not a compiler: the first Linux compile (L1/L2) gives the real list.

**Platform branches today.** `runtime/src` has 37 `#if`/`#ifdef _WIN32` lines in 11 files (43 in 15 files once
`runtime/games/Crest/Crest_saveslot.cpp:165`, `:237` and the graphics tests are included). Crest's own code has no `__APPLE__`,
`__linux__`, `NXRT_LINUX` or `NXRT_POSIX` branch; such branches exist only in vendored code (zstd under
`game-build/fefw/third_party/`, dav1d under `runtime/third_party/dav1d/src/`). `runtime/CMakeLists.txt:17-18` stops any
non-Windows configure; Recompia replaced the same two lines with a platform branch (Recompia `runtime/CMakeLists.txt:22-44`).

### 1.2 Area by area

**OS layer.** Crest's `runtime/src/os/` holds only `sync.cpp`, the guest-address keyed sync table (`os/sync.cpp:2`). Apart from
itself (`:12`), only `runtime/tests/test_sync.cpp:6` includes its header, and that file registers a test group (`:19`). Recompia
deleted the same file before its port (Recompia `04d0901d`, "Remove the unused guest-address sync objects"). Recompia's `src/os/`
at `608a924c` is the shim: `nx_os.h` (Win32 on `_WIN32`, the POSIX declarations from `:35` to `:1260`), `nx_os_internal.h`,
`compat/` headers named like the SDK's (`compat/windows.h` includes `nx_os.h`), and `os_posix*.cpp`.

**Memory.** Same design in both: a pagefile-backed `SEC_RESERVE` section for the heap with alias views (`mem/memory.cpp:4`,
`:556-617`, `:875-946`). Recompia's shim maps that onto `shm_open` + `mmap`, unlinks the object at creation and uses
`MAP_FIXED_NOREPLACE` for fixed addresses (Recompia `runtime/src/os/os_posix_mem.cpp:707-724`, `:755-775`; the commit message of
Recompia `a2f42a19` gives the reason: a crashed run leaked its 12 GB in `/dev/shm`). Where Crest differs:
- **Lazy commit** (`[memory] heap_lazy_commit`, default `true`, `runtime/docs/CONFIG.md:529`): a vectored handler commits heap
  pages on first touch and retries the instruction (`mem/memory.cpp:177`, `:227-243`, `:627`). The doc row says it exists for
  the commit charge on Windows. Linux has no commit charge in that sense; the handler would only add faults. Proposal: off on
  Linux, behind its existing key, measured once (§4).
- **The Wine branch of `heap_create`.** With `[memory] heap_section = auto` (the default) and Wine detected, the heap is private
  memory with no section: no alias views, pools import at their own address. `heap_section = 1` forces the section under Wine and
  `0` forces private memory anywhere (`mem/memory.cpp:573-598`). A native build is not Wine, so `auto` takes the section path,
  as on Windows and as Recompia runs it. That is a behaviour change against Proton, to measure.
- **`mem/unmapped.cpp`** (Crest-only): maps zero pages under 4 GiB for mods' stale offsets and steps over writes there. It reads
  `Rip`, changes the decoded operand's base register and sets the trap flag for one single step (`unmapped.cpp:13-17`,
  `:355-376`, `:416-435`, `:447-449`). Recompia's POSIX `CONTEXT` is the AArch64 register file even on x86-64 Linux
  (Recompia `runtime/src/os/nx_os.h:1065-1074`); on x86-64 only `pc`, `sp` and `fp` are filled (Recompia `os_posix.cpp:2273-2296`)
  and nothing is written back, `SIGTRAP` is reported as a breakpoint (`:2267`), not a single step. So `unmapped.cpp` does not even
  compile against the shim. Either the shim gets an x86-64 `CONTEXT` with general registers, flags, write-back, read/write
  classification of access faults and `SIGTRAP` as single step, or `unmapped.cpp` is excluded on Linux and
  `[memory] unmapped_access = crash` (its documented old behaviour) is the Linux behaviour.

**Write-watch.** Same mechanism, diverged code (`mem/write_watch.cpp` 1,051 lines against Recompia's 735): Crest added coalesced
releases and the import freeze table (`write_watch.cpp:141`, `:279-360`). What it needs from the host is unchanged: a vectored
handler (`:409`, `:584`, `:882`) and `VirtualProtect`/`VirtualQuery`. The shim gives both over `sigaction` (Recompia
`os_posix.cpp:2408`), honouring `first` for handler order (`:2457-2474`); `VirtualProtect` is `mprotect`. A positioned read into
a read-only page fails with `EFAULT` instead of faulting, which Crest already handles by lifting the protection around file reads
into guest memory (`OsWriteScope` at `services/fs_romfs.cpp:914-923` and `fs_volume.cpp:55-63`). The handler must stay
allocation-free (Recompia `docs/macos-port.md:710-711`).

**Threads, scheduling, address waits.**
- Guest threads are host threads with an emulated guest stack (`kernel/thread.cpp:150`), so `CreateThread` becomes
  `pthread_create` as in Recompia (`docs/macos-port.md:98-107`). Kernel waits are one `SRWLOCK` with a condition variable per
  thread (`kernel/kernel_sync.cpp:30`, `:257-264`): both are in the shim.
- **The render queue's address wait** waits on `pub`, a 64-bit atomic (`gfx/nvn/nvn_cmdq.cpp:55-57`, `:138-149`). The shim has
  no `WaitOnAddress`, and a Linux futex is 32 bits wide, so the port needs a 32-bit sequence word that the producer bumps beside
  `pub`, a futex wait on that word, and the full 64-bit recheck after waking.
- **The console core model.** Crest maps guest cores to host processors and HOS priorities to Windows priorities with the
  dynamic boost off (`kernel/sched.cpp:308-334`; in soft mode a pool affinity plus an ideal processor, else per-core masks; why:
  `kernel/starvation_guard.cpp:4-9`), claims core slots with named mutexes across processes (`sched.cpp:88-99`), and places
  host threads (`kernel/host_place.cpp:84`, `kernel/cpu_limit.cpp:92`). In Recompia's shim, `SetThreadAffinityMask` is a no-op
  on every POSIX host (Recompia `os_posix.cpp:866-871`, written for macOS, which has no affinity API); `SetThreadPriority` stores
  and reports the value (`:837-861`) but only macOS acts on it (`apply_priority`, `:760-774`); named mutexes exist only inside
  one process (`:1064-1090`). On Linux, affinity is `sched_setaffinity(tid)` and a per-thread priority is a per-thread nice
  value. Raising priority needs `RLIMIT_NICE` or `CAP_SYS_NICE`, which a desktop session does not grant by default, so the bands
  can only be mapped downward (the lowest bands get a positive nice, the rest 0). What Proton does with these calls today was not
  checked; L6 measures it.
- Waitable timers exist in the shim, but `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` gets no separate treatment there (Recompia
  `os_posix.cpp:1188-1202`). Crest creates such timers in `gfx/frame_limiter.cpp:77`, `:114`, `kernel/time.cpp:137`,
  `services/vi_nv.cpp:208`, `timestep/timestep.cpp:192`, `kernel/occupancy.cpp:71` and `diag/fault_watch.cpp:113`; the frame
  limiter and vsync pacing need their precision checked on Linux.
- **Short sleeps** (`kernel/time.cpp:40-134`): `[kernel] short_sleep` defaults to `spin` everywhere; its `wait` mode (a timed
  `RtlWaitOnAddress` with lateness correction, credited to Recompia at `:46`) is only available under Wine (`:62-69`). Natively it
  becomes a timed futex wait or `clock_nanosleep` with the same correction (`:77-108`, `:119-134`), behind the same key.
- MMCSS and `timeBeginPeriod` in the audio renderer (`services/audren/Integration/ThreadBoost.h:21`, `:57`) fall back through the
  shim's stubs (Recompia `runtime/src/os/compat/avrt.h`, `mmsystem.h`).

**Files.** RomFS and save volumes read with `CreateFileW` and positioned `ReadFile` (`fs_romfs.cpp:575-588`, `:895-923`;
`fs_volume.cpp:59-63`, `:122`); the threaded scan walks with `FindFirstFileExW` (`fs_romfs.cpp:187-240`). The shim provides
these over `pread` and `opendir`, ignoring the large-fetch flag (Recompia `os_posix_file.cpp:145`, `:559`). The scan builds
Windows paths (`fs_romfs.cpp:98-104`, `:209-214`, `:238`), which need adapting. After that, the game sees the same tree: lookups go
through the scanned tree, not the file system, so Linux's case-sensitive names do not change what the game finds. Mod files are
matched exactly first, then ignoring ASCII case (`[fs] mod_name_case`, `fs_romfs.cpp:453-461`, `:490-511`).

**Audio.** Same `AudioSink` interface, but Crest added a 200% volume boost with a limiter (`include/nxrt/audio_sink.h:119-135`,
applied at `audio_xaudio2.cpp:387`) and the default device id (`audio_sink.h:157`, `services/audio_devices.cpp:30`). Recompia's
SDL3 sink (Recompia `runtime/src/services/audio_sdl3.cpp`, 256 lines; a device-bound `SDL_AudioStream`, `:174`) carries over
with the boost added to its write path and the device id taken from SDL. `services/audio_sink.cpp:83-97` gains `sdl3` as the
`auto` choice on Linux, as in Recompia (`runtime/CMakeLists.txt:190-196`). SDL3 is already linked by the graphics shell
(`runtime/cmake/gfx.cmake:65`).

**ASTC.** Crest needs less here than Recompia did. Recompia added an `astcenc` decoder and `bc7enc` for Linux (Recompia
`runtime/CMakeLists.txt:144-169`, `os_posix_a2b.cpp:190-221`). Crest already builds its transcoder from source without ISPC or
DLLs when the ISPC build is absent (`runtime/cmake/gfx.cmake:20-45`, `tools/textures/cmake/a2b_cpp.cmake:3-4`: bc7e translated to
C++ with a CPUID-picked AVX2 variant, `astcenc` linked in), and by default decodes ASTC on the GPU with Vulkan compute
(`gfx/nvn/nvn_astc_gpu.h:2-22`). What remains Windows-bound:
- `tools/textures/src/a2b.cpp:13-14` includes `<windows.h>` and `<intrin.h>` unconditionally; only the DLL loader is skipped by
  the static branch (`:51-66`).
- `tools/textures/src/bc7e_cpp_dispatch.cpp:10-24` uses `__cpuid`, `__cpuidex` and `_xgetbv`.
- The transcoder is its own target (`a2b_cpp.cmake:30-35`), so the runtime's compat include path does not reach it.
- `astc-encoder` is fetched by a PowerShell script (`tools/textures/scripts/fetch_third_party.ps1:5-7`), not checked in.

**Windowing, input, surface.** SDL3 owns the window and input. `gfx/vk_device.cpp:664-676` creates the surface through
Streamline inside `#ifdef _WIN32`; the SDL path after it (`:677-682`) is already portable. To change: volk is built with
`VK_USE_PLATFORM_WIN32_KHR` only (`runtime/cmake/gfx_deps.cmake:78`; Recompia defines Xlib and XCB on Linux and Wayland when its
header is found, Recompia `runtime/cmake/gfx_deps.cmake:83-91`); the HWND lookups (`gfx/platform.cpp:410-415`); the HDR query
(`gfx/extras/win_display.cpp`, identical to Recompia's, which added `win_display_posix.cpp`). The refresh rate already comes from
SDL (`gfx/platform.cpp:483-486`), and the Overwolf layer filter is already `_WIN32`-only (`gfx/vk_layer_filter.cpp:198-247`).
DualSense HD rumble loads `renhdrum.dll` (`gfx/haptic.cpp:158-165`); without it the standard rumble is used (`:779`).

**Upscalers, frame generation, DLSS.** The game calls the NVN2 DLSS API itself, and `[dlss] upscaler` picks the host upscaler
that answers it: `taau` by default, else `bilinear`, `fsr3`, `dlss`, `xess` or `auto` (`runtime/docs/CONFIG.md:230`,
`gfx/nvn/api_dlss_replay.cpp:64-66`). The presentation path has its own spatial upscalers, FSR 1 and NIS, compiled in. The
vendor backends load Windows DLLs:
- DLSS / DLAA through Streamline: `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `nvngx_dlss.dll`
  (`gfx/extras/temporal_dlss.cpp:2-8`, `:56`, `:466`); DLSS-G five more (`:58`; `gfx/extras/framegen.cpp:2`, `:24`). Streamline
  has no Linux build.
- XeSS: `libxess.dll` (`gfx/extras/temporal_xess.cpp:95`, `:203`).
- FSR 3 and FSR frame generation: `amd_fidelityfx_*_vk.dll` (`gfx/extras/ffx_files.cpp:16-18`, `temporal_ffx.cpp:65`).
- `taau` (`gfx/extras/taau.cpp`) is Vulkan compute with embedded shaders, and it is the default.

Excluding the vendor sources is not enough: their entry points are called from `api_dlss_replay.cpp:443-444`, `:497-523`,
`:559-562` and `vk_device.cpp:776`, `:1252`, so Linux needs stubs that report "not available". Recompia turns its upscalers off
outside Windows and has not hidden them in the launcher yet (Recompia `docs/linux-port.md:203-204`). Whether the DLSS, XeSS and
FidelityFX SDKs have Linux Vulkan builds usable by Crest was not checked for this plan; a native DLSS path would call NGX directly
(no Streamline) and is a separate project (L11).

**Diagnostics.** Host symbols come from the lld-link `/MAP` file (`diag/symbols.cpp:2`, `:201-234`); Recompia's POSIX build reads
ELF symbols with `dl_iterate_phdr` (Recompia `docs/linux-port.md:113`). The sampler and the freeze watchdog suspend other threads
and read their context (`diag/sampler.cpp:126-129`, `diag/watchdog.cpp:91-99`); the shim implements `SuspendThread` only on macOS
and fails it elsewhere (Recompia `os_posix.cpp:907-926`), so both stay off on Linux until a signal-based suspend exists. Crest's
working-set fault watch (`diag/fault_watch.cpp`) uses Windows working-set APIs and has no Linux counterpart yet. Native Linux gains
`perf` with full symbols, which covers the sampler's measuring role.

**Movies.** `media/movie_vdec.cpp` decodes AV1 with dav1d (`movie_vdec.cpp:2-4`), built from source
(`runtime/cmake/media_deps.cmake:27-33`). Its build is Windows-only beyond the assembly: it adds `src/win32/thread.c`, uses the
Windows `config.h` and passes `/O2` (`runtime/third_party/dav1d/CMakeLists.txt:45-56`), and NASM runs with `-f win64` (`:35`).
Linux needs a POSIX C configuration, the pthread source and GCC/Clang flags (needed for L5), then an ELF `config.asm` for the
assembly (L8). Media Foundation (`media/movie_mf.cpp`) is dropped, as in Recompia.

**Code mods.** `services/mods_dll.cpp:2`, `:485` load `exefs/*.dll`. On Linux that becomes `exefs/*.so` through `dlopen`; existing
mods are Windows DLLs and will not load, which the launcher's mod pages must say.

**Flat call table.** The lifted code reads `nx_fn_flat` at indirect call sites (`recomp/include/nxrecomp/cxx.h:762-776`), exported
as data from the runtime (`game-build/fefw/src/fefw_rt.def:18-21`). Each entry is a 32-bit offset from `nx_fn_flat_host`, which
`core/dispatch.cpp:71-84` sets to `GetModuleHandleW(nullptr)`, the exe's image base on Windows. In the shim that call returns a
module object, not a base address (Recompia `nx_os.h:1226-1232`), so on Linux the base must come from the ELF image (for example
the exe's load address from `dl_iterate_phdr`), and lifted functions must lie above it within 4 GiB.

**Player build and release.**
- `game-build/release/fefw_build.py` compiles (`:215`) and links (`:1532-1537`) for `x86_64-windows-gnu`, with the host's Zig
  (`:49-50`). The Linux package is today the Windows game plus native tools (`docs/BUILDING.md:103-121`).
- The player link sets the stack with `-Wl,--stack,134217728` (`fefw_build.py:1537`); the developer link uses
  `/MAP /STACK:134217728` (`game-build/fefw/CMakeLists.txt:155-157`). On Linux a linker flag alone does not give the main thread
  that stack: Recompia raises `RLIMIT_STACK` before `main`, within the hard limit (Recompia `os_posix.cpp:739-750`).
- Crest has two CPU variants (`fma` and `compat`, `fefw_build.py:83-84`), optional ThinLTO and PGO (`:185-215`), and a runtime
  built with a release profile when the previous release carries one (`.github/workflows/release.yml:18-19`, `:139-145`). Recompia's
  Linux target has none of these.
- `runtime/src/core/pgo.cpp:13` resolves a missing profile runtime with MSVC's `/alternatename`; ELF needs a weak symbol. The
  instrumented stub's writer thread (`fefw_stub.cpp:17-34`) is only compiled into PGO builds and stays as it is on Windows.
- The fatal-error paths use `MessageBox*` (`fefw_main.cpp:101`, `:150`, `:274`, `:287`); `:128-142` rewrites `Z:` paths in an
  error message under Wine.

**Launcher.** Crest's launcher assumes `Crest.exe` (11 of its 16 Rust files name it or branch on the OS). The Proton logic is in
`play.rs` (runner choice `:66-86`, Steam's Proton `:118-170`, container mounts `:250-255` and `:352-386`, `GAMEID` `:257-260`),
`dump.rs:52-58` (`Z:/` paths), `steam.rs:2-3` (a non-Steam shortcut that Steam gives Proton) and `setup.rs`/`update.rs`. Recompia
uses one function, `host::native_game()`, true on macOS and Linux (Recompia `launcher/src-tauri/src/host.rs:19-23`), consulted by
`play.rs`, `readiness`, `repair`, `update` and the rest (Recompia `docs/linux-port.md:76-81`).

---

## 2. What carries over, what needs adapting, what is Crest's alone

### 2.1 Carry over almost as is (from Recompia `608a924c`)

| Piece | Recompia source | Crest change |
|---|---|---|
| The POSIX shim | `runtime/src/os/nx_os.h`, `nx_os_internal.h`, `os_posix*.cpp`, `compat/*.h` | copy; add the gaps of §1.1 and §2.2 |
| CMake platform branch, POSIX defines, source filters, initial-exec TLS for the shim, compat include path | `runtime/CMakeLists.txt:22-44`, `:60-68`, `:86-107`, `:110-123`, `:125-128` | adapt to Crest's file list |
| volk platform defines, XDG deps cache | `runtime/cmake/gfx_deps.cmake:8-14`, `:83-91` | as is |
| SDL3 audio sink | `runtime/src/services/audio_sdl3.cpp` | add Crest's boost and device id |
| HDR query stub | `runtime/src/gfx/extras/win_display_posix.cpp` | as is |
| ELF symbols for reports | `runtime/src/diag/symbols.cpp` (`dl_iterate_phdr`) | merge into Crest's map-file reader |
| Main-thread stack | `runtime/src/os/os_posix.cpp:739-750` (`RLIMIT_STACK`) | as is |
| Shared runtime library: version script plus `--undefined` per export, PIC modules | `game-build/CMakeLists.txt:61`, `:107-118` | export list from `fefw_rt.def` |
| Zig Linux target for the player build | `recomp/nxrecomp/compile_flags.py:50`, `game-build/release_b/pkp_build.py:116-121`, `:827-834` | keep Crest's CPU variants, flags and stack |
| The guarded call replacing `__try` | `runtime/src/os/nx_os.h:1093-1098`, `os_posix.cpp:2218`, `:2543` | Crest's `__try`/`__except` blocks in `nvn_tex_edit.cpp`, `nvn_texprep.cpp`, `testtools/tt_game.cpp` |
| The launcher's native switch | `launcher/src-tauri/src/host.rs:19-23` | Crest's launcher has no `host.rs`; add one |
| Traps already paid for | `docs/macos-port.md:708-731`; `docs/linux-port.md:45-61` (version script vs archives, PIC for TLS relocations, no guest segment) | read before L3 and L5 |

### 2.2 Needs adapting

- **Shim gaps** (§1.1): the 64-bit address wait on a futex sequence word, `sched_setaffinity` and per-thread nice on Linux,
  CPU-set and power-throttling calls as documented no-ops, working-set and memory queries from `/proc`, registry calls answering
  "not found".
- **An x86-64 `CONTEXT`** with write-back, fault direction and single step, if `unmapped.cpp` is to run on Linux.
- **The flat call table's base** from the ELF image (`dispatch.cpp:74`).
- **Wine-dependent defaults.** These choose a Proton-tuned behaviour only in `auto` mode and only when Wine is detected; natively
  they take the Windows choice:
  - `[memory] heap_section = auto` (`mem/memory.cpp:573-598`): private heap under Wine, section elsewhere.
  - `[nvn] submit_batch = auto` (`gfx/nvn/nvn_gpu.cpp:1751-1759`): one kernel submission per frame under Wine, `1` elsewhere.
  - `[kernel] short_sleep = wait` (`kernel/time.cpp:62-69`): only available under Wine; default `spin` everywhere.

  The probe in `fefw_main.cpp:128` only formats an error message. Each of the three settings gets a Linux-native measurement
  (§4); Recompia replaced its own Wine probe with capability checks (`9b3a4708`).
- **Player build:** an ELF link with `-Wl,-rpath,$ORIGIN` and `--strip-debug` as in Recompia, `RLIMIT_STACK` raised at start,
  Crest's CPU variants, `fefw_fma.c`, `fefw_hle.cpp` with zstd, and no `.rc`/manifest.
- **dav1d:** POSIX C build, then ELF assembly.
- **ASTC transcoder:** `<cpuid.h>`/`__get_cpuid_count` and an `xgetbv` equivalent off Windows; a shell fetch of `astc-encoder`.
- **Launcher:** native runner, plain paths instead of `Z:/`, native Set up, Add to Steam without a compat tool.

### 2.3 Crest-only

- The console core scheduler on Linux, including core slots across processes (the shim's named mutexes are per process).
- Runtime PGO. A Windows profile is keyed on MSVC-mangled names (clang-cl); a Linux build uses Itanium mangling, so the release's
  `rt.profdata` is not expected to apply. How much still matches, and what the render thread loses without it, is to be measured;
  the about −10% render thread of CLAUDE.md §3 is the Windows figure.
- Upscalers: stubs for the vendor backends on Linux; DLSS through NGX is a later step (L11).
- The lifted code's host calling convention changes from Microsoft x64 (`xmm6`-`xmm15` callee-saved) to System V (all `xmm`
  caller-saved), which changes register spills in every generated function. A CPU-side difference to measure (R2).
- Crest-only files: `mem/unmapped.cpp`, `gfx/nvn/nvn_cmdq.cpp`, `kernel/occupancy.cpp`, `kernel/host_place.cpp`,
  `kernel/cpu_limit.cpp`, `diag/fault_watch.cpp`, `diag/gpu_diag.cpp`, `gfx/haptic.cpp`, `services/mods_dll.cpp`.
- `os/sync.cpp` with `tests/test_sync.cpp`: unused by the runtime; excluded from the Linux build, and deleting it on Windows too is
  an optional cleanup (it removes the `sync` test group).

---

## 3. Steps

Rules for every step (CLAUDE.md §1): the Windows build is unchanged, new behaviour is behind a switch, off by default, and each PR
gets a separate read-only reviewer pass with its findings verified.

- **Build option.** `option(NXRT_LINUX_NATIVE "Build for native x86-64 Linux (docs/LINUX_NATIVE_PLAN.md)" OFF)`. Without it a
  non-Windows configure stops exactly as today (`runtime/CMakeLists.txt:17-18`). The Windows configure never reads it. Every code
  change outside Linux-only files sits behind `#ifndef _WIN32` or a CMake Linux branch.
- **Windows check.** `fefw_rt.dll` is linked with `/Brepro` (`game-build/fefw/CMakeLists.txt:92`), but the build embeds the git
  describe of the tree (`game-build/fefw/cmake/build_id.cmake:13-31`). So each PR builds the Windows runtime, the SDK files and
  the developer `Crest.exe` from the PR and from its base **with the same build id**, compares the binaries, and runs the Windows
  tests. A difference is named in the PR with its switch.
- **Switches.** New keys get a row in `runtime/docs/CONFIG.md` (player and tuning keys) or `runtime/docs/CONFIG_DEV.md` (logging,
  profiling, measurement), with "Linux" in the description; a key players may change also goes in `docs/SETTINGS_GUIDE.md`.
- **Vendors.** Each PR says what it does on AMD, NVIDIA and Intel GPUs under Linux (RADV, the proprietary driver, ANV), or gates
  itself.
- **Policy note for the owner.** CLAUDE.md merges a behaviour change only on a measured gain. The Linux build's gain is not fps:
  it removes Proton, Wine and the Steam container from the path. Steps L1-L10 change nothing for anyone who does not opt in, so
  they can merge on "builds, tests pass, Windows unchanged". Making native the Linux default (L12) is a change for every Linux
  player and needs the owner's explicit decision, with the A/B of §4 as its evidence.

Sizes: S is up to about 300 changed lines, M up to about 1,500, L more.

| Step | What | Acceptance | Size |
|---|---|---|---|
| **L1** | Build skeleton: `NXRT_LINUX_NATIVE`; the Linux branch in `runtime/CMakeLists.txt`; Recompia's shim copied into `runtime/src/os/` with credit headers and excluded on Windows by regex (as Recompia `runtime/CMakeLists.txt:87`); `os/sync.cpp` and its test excluded on Linux. Core library only (`NXRT_BUILD_GFX=OFF NXRT_BUILD_GAMES=OFF`). Files that do not compile yet are on an exclude list in the Linux branch, each with the step that removes it. | `libnxrt.a` builds with Clang 18+ (and Zig's clang); `nxrt_tests` core groups pass on Linux; a Linux CI job for configure, build and tests; Windows check. | M |
| **L2** | Shim gaps for the core: the futex-based address wait (with a unit test that reproduces `nvn_cmdq.cpp`'s 64-bit protocol), CPU-set and power-throttling no-ops, `/proc`-based memory queries, registry stubs, `GetTimeZoneInformationForYear` from the system time zone database, the flat-table base from the ELF image. Affinity and priority stay as in the shim (no effect) so L5 has a defined baseline. | Unit tests per call in a Linux-only test group; the exclude list shrinks; Windows check. | M |
| **L3** | Memory and faults: the heap section through the shim (prefer `memfd_create` over `shm_open`: no `/dev/shm` size limit and nothing left behind by a crash), `[memory] heap_lazy_commit` off on Linux, write-watch on the signal handler, `unmapped.cpp` excluded on Linux (`unmapped_access = crash` behaviour) unless the x86-64 `CONTEXT` work is done here. | `nxrt_tests` memory and write-watch groups pass on Linux, including a fault-storm test that arms and releases pages from several threads. | M |
| **L4** | Graphics shell on Linux: `nxrt_gfx` with volk's X11/Wayland defines; the from-source ASTC transcoder with portable CPUID and a shell fetch script; `win_display_posix.cpp`; rumble without `renhdrum`; the vendor upscaler and frame-generation sources (`temporal_dlss.cpp`, `temporal_xess.cpp`, `temporal_ffx.cpp`, `ffx_files.cpp`, `framegen*.cpp`, `nvn_framegen*.cpp`) replaced by Linux stubs that report "not available", so `[dlss] upscaler` and `[upscale]` fall back to the built-in paths. | `nxrt_gfx_demo --headless` on lavapipe with 0 validation errors (as Recompia `docs/linux-port.md:175`); `nxrt_gfx_tests` pass on lavapipe and on a real GPU; the GPU ASTC self-test passes on RADV and NVIDIA. | L |
| **L5** | **The game renders natively** (developer build). `game-build/fefw` on Linux: `libfefw_rt.so` with a version script from `fefw_rt.def` and the export-defining objects kept (`--undefined` per symbol, Recompia `game-build/CMakeLists.txt:107-118`); PIC modules; `Crest` linked with `$ORIGIN` rpath; `RLIMIT_STACK` raised before `main`; `pgo.cpp` with a weak symbol; `MessageBox` through `SDL_ShowSimpleMessageBox`; dav1d's POSIX C build (`NXRT_DAV1D_ASM=OFF`). First a boot with `[boot] gfx = none` (no graphics device), then a windowed boot. | (1) `gfx = none` boot of a real dump: services up, `svc: ... 0 unknown`, no fault. (2) Windowed boot with the translated shader cache on a real GPU reaches the title screen; a run with `[boot] max_seconds` writes the deadline report (`fefw_main.cpp:226-236`) with `skipped 0` and `failed 0`. (3) Screenshots at fixed points of a scripted route (`docs/PERF_ROUTES.md`), several runs a side against Proton on the same PC, compared with `tools/perf/shot_diff.py`: the native-vs-Proton difference within the run-to-run spread of each side. (4) All three flat-table data exports resolved, and the fast path taken (an indirect-call counter or a log line in a test build). | L |
| **L6** | Scheduling: the console core model on Linux, each part behind its own switch, off by default: `[sched] linux_affinity` (per-thread `sched_setaffinity`), `[sched] linux_nice` (priority bands mapped to per-thread nice, downward only unless `RLIMIT_NICE` allows more), core slots across processes through a lock file; the starvation guard checked with both. | A/B against L5's baseline per switch (§4). | M |
| **L7** | Audio: the SDL3 sink with boost and device id; `[audio] sink = auto` picks it on Linux. | 30 minutes of play on PipeWire with no underruns in the audio line; a device change while running. | S |
| **L8** | Movies at full speed: dav1d's ELF `config.asm`, `-f elf64`, `NXRT_DAV1D_ASM` on for Linux. | The game's movies play at 1440p without dropped frames (`movie_vdec` log line). | S |
| **L9** | Player build: `fefw_build.py` gains an `x86_64-linux-gnu` target with a fixed glibc floor (for example `x86_64-linux-gnu.2.35`, so a build also runs on SteamOS and older distributions), both CPU variants, the ELF link and `libfefw_rt.so` beside the exe; `make-release-linux.sh` ships `libfefw_rt.so` and the native SDK files; release CI builds the Linux runtime. | Set up from the Linux package builds `Crest`, and it boots (as Recompia `docs/linux-port.md:186`); the build stamp rebuilds when the target changes. | M |
| **L10** | Launcher: a `host.rs` with `native_game()` driven by a setting (Runner = "Native (no Proton)"), off by default; native paths instead of `Z:/`; Set up builds the native exe; Add to Steam writes the native exe without a compat tool; vendor upscalers and frame generation hidden on a native run; Windows behaviour and wording unchanged. | `cargo test`, `clippy`; Play, Set up, Update and Add to Steam by hand on a desktop and on a Steam Deck. | M |
| **L11** | Later, each its own A/B: DLSS on native Linux through NGX directly; Linux builds of XeSS and FSR if their SDKs have them; a runtime PGO profile recorded on Linux and shipped beside `rt.profdata`; a signal-based `SuspendThread` for the sampler and the watchdog. | Per item. | L each |
| **L12** | Native as the Linux default, by the owner's decision (policy note above). Proton stays selectable. | §4 results on AMD and NVIDIA; README (`README.md:6`, `:124-127`) and `docs/BUILDING.md:103-121` updated. | S |

L1 to L5 are strictly in order. L6, L7 and L8 depend only on L5 and can run in parallel; L9 needs L5, L10 needs L9.

**What L5 proves and what it does not.** It is the first run of the lifted game, the HLE services and the NVN-to-Vulkan path in an
ELF process. It does not show parity: L5 runs with the shim's scheduling (no affinity, no priority), the null or default audio
sink and movies without assembly, and players have no way to build or start it yet (L9, L10).

---

## 4. Risks and what to measure

### 4.1 Risks

| # | Risk | Likelihood | What decides it |
|---|---|---|---|
| R1 | **Scheduling.** Without affinity and priority (the shim today), or with nice values that only go down, the main thread or its workers run worse than under Proton. The main thread is the ceiling in heavy scenes and already waits 18-22% of its time on its own jobs on the laptop (CLAUDE.md §2). | High | L6 A/B; `[kernel] occupancy` and the per-scene 1% lows |
| R2 | **Calling convention of the lifted code** (Microsoft x64 to System V) changes spills in hot functions; register-allocation changes have already shown large code-size effects there (CLAUDE.md §3: +27% on the hottest function for registers as locals). | Medium | Main-thread time per frame in the CPU-heavy areas 1 and 5; code size of the `hot.txt` functions in both builds |
| R3 | **No runtime PGO** on Linux until a Linux profile exists. | High until L11 | `[nvn] replay_stats` replay ms against Proton |
| R4 | **DLSS** is lost for NVIDIA players who use it under Proton today, if it works there. Not established for this plan: check a Proton run's log for the backend actually selected and running (`api_dlss_replay.cpp:554-565`), not only the Streamline surface line (`vk_device.cpp:674`). | Medium | A Proton log on an NVIDIA Linux PC |
| R5 | **Wine-dependent defaults** (`heap_section`, `submit_batch`, `short_sleep`, §2.2) take the Windows choice natively, which may be wrong on Linux. | Medium | One A/B per setting on native Linux |
| R6 | **Fault cost.** Write-watch, lazy commit and the compute-result guards fault on purpose. A native signal round trip should cost no more than under Wine, which builds its exceptions on the same signal, but this is unmeasured. | Low | Page faults and time per load (`load: load N` lines), pool-copy hitches |
| R7 | **Memory.** A 9 GiB heap section in `/dev/shm` is bounded by that tmpfs (by default half of RAM) and is left behind by a crash unless unlinked (Recompia hit the latter). `memfd_create` avoids both. | Medium | Boot on a 16 GB PC; heap commit and working-set lines over a 2-hour soak |
| R8 | **Drivers and WSI.** Proton runs the same Vulkan drivers (Crest is Vulkan already, no DXVK), so GPU time should match; the differences are CPU, loader and presentation (X11 or Wayland, present modes). Direct pool imports need `VK_EXT_external_memory_host`; without it Crest falls back to copies (`gfx/nvn/nvn_gpu_pool.cpp:399-437`, `:464`), which is slower. | Low (GPU), Medium (WSI) | GPU busy time (`NXRT_PROF_GPU_STATS=300`) native vs Proton; present pacing at 60 fps and uncapped; the import path in the log on RADV, ANV and NVIDIA |
| R9 | **Distribution spread.** glibc version, compositors, PipeWire vs PulseAudio, SteamOS's read-only root. | Medium | L9's glibc floor; tests on SteamOS and one non-Arch distribution |
| R10 | **Mods.** Code mods are Windows DLLs and do not load natively. | Certain | Launcher wording (L10) |
| R11 | **Diagnostics** degrade until replaced: sampler and freeze watchdog (no cross-thread suspend), the working-set fault watch, `unmapped.cpp` if excluded. | Certain | `perf` covers profiling; L11 for suspend |

### 4.2 Native against Proton: the A/B

The question is "what does native Linux change against Proton on the same Linux PC", so both sides run the **same commit and dump,
equivalent settings** (the same `Crest.ini` keys, with each side's own path form, `dump.rs:52-58`) **and the same route**: one side
the native `Crest`, the other `Crest.exe` started the way the launcher starts it (`play.rs:236-276`: environment, container mounts,
runner), not just with a runner prefix.

- **Tooling.** `tools/perf/ab_run.ps1` assumes Windows paths and starts the exe directly (`ab_run.ps1:41`, `:114`, `:149`). Add
  `tools/perf/ab_run.sh` (or a runner option in `ab_run.ps1` under `pwsh`) that builds each side's command line the way the
  launcher does and alternates the sides run by run. `tools/perf/perf_report.py` reads logs only and works as it is.
- **Runs.** 4-5 runs a side, warm-up discarded, uncapped with `NXRT_FEFW_FPS120=1;NXRT_FEFW_FPS240=1` for the CPU comparison and
  at the 60 fps cap for pacing. Overlapping ranges are no result (CLAUDE.md §6). Every number with its runs and range.
- **What to compare** per scene: mean fps, 1% low, worst frame, hitches; render-thread replay ms (`[nvn] replay_stats`); the main
  thread's blocked share (`[kernel] occupancy`); `nvn.gpu: sync waits`; GPU busy time; load times and page faults per load; boot
  to first frame; heap commit and working set after 40 minutes.
- **Correctness.** Screenshots at fixed route points (`tools/perf/shot_diff.py`, several runs a side so each side's own spread is
  known), audio underruns, a movie played through, a save written and loaded on both sides.
- **Hardware.** AMD and NVIDIA at least, Intel where a change is vendor-sensitive (CLAUDE.md §1). The machines in CLAUDE.md §2 are
  Windows PCs; a Linux row is needed. This plan was written on an x86-64 CachyOS PC with a Radeon RX 9070-class GPU (RADV) and a
  Ryzen 7 9800X3D, which covers AMD. NVIDIA needs Linux with the proprietary driver on the desktop or the laptop; Intel needs ANV
  on a machine like the UHD 630 one of #242. The Steam Deck is the low-end target (`docs/SETTINGS_GUIDE.md:41`).
- **Order.** L5 against Proton first (the baseline gap), then each Linux switch (lazy commit, `short_sleep`, `submit_batch`,
  `heap_section`, `linux_affinity`, `linux_nice`) as its own A/B on native, then the evidence for L12.

---

## 5. Licensing and credit

- **Licenses match.** Crest and Recompia are both GPL-3.0 (`LICENSE` at each repository root and in `runtime/`), and nearly all
  runtime sources of both carry `SPDX-License-Identifier: GPL-3.0-or-later` (a few Crest files have no header, for example
  `runtime/src/mem/unmapped.cpp:1`). Copying Recompia's shim into Crest is allowed; copied files keep their SPDX line.
- **Credit (CLAUDE.md §1).** Each PR that takes code or a technique from Recompia says so in the commit message, the PR text and a
  comment at the top of each copied or adapted file, in the form Crest already uses (`kernel/time.cpp:46`: "Technique from
  Recompia (...)"), with the source commit and the authors as Recompia's history gives them: the shim and the Linux port by mishap
  (`5b2b3d31`, `a2f42a19`, `60224b7f`, `ca95b202`, `233b5c3d`, `9b3a4708`), the Linux main-thread stack and the shared guarded call
  by featureJosh (`8588ea8b`, `ea1e04ee`); `git log -- runtime/src/os` in Recompia also lists drako. Names are written without an
  `@` (CLAUDE.md §1, Git).
- **Third-party code Recompia added for its port.** `bc7enc` (MIT) and `miniz` (MIT, a PNG writer) are not needed: Crest has bc7e
  in C++ and rgbcx (`runtime/cmake/gfx.cmake:20-21`, `:66`). Crest's screenshot PNG writer uses WIC (`services/album.cpp:72-84`)
  and needs a portable replacement, for example miniz with a `runtime/THIRD_PARTY_NOTICES.md` entry. `astcenc` (Apache-2.0) is
  already fetched for `tools/textures`. SDL3, volk and VMA are already dependencies.
- **Vendor material.** The repository holds vendor headers and notices (for example the Streamline headers under
  `runtime/third_party/nvidia_streamline`, and the AMD, NVIDIA and Intel entries in `runtime/THIRD_PARTY_NOTICES.md`), but no vendor
  runtime libraries: players supply the DLLs (`temporal_dlss.cpp:2-5`). A Linux DLSS path (L11) keeps it that way and loads
  NVIDIA's libraries from where the player puts them.
- **Nothing from the game.** The port adds no game files, shaders, addresses or text; the native build lifts from the player's dump
  exactly as the Windows build does.

---

## Appendix: counting commands

Coupled files (run in the repository root; `REV` is the commit, `DIRS` the directories of §1.1):

```bash
pat='#[[:space:]]*include[[:space:]]*<(windows|winsock2|ws2tcpip|dxgi[0-9_]*|xaudio2|mmreg|mmsystem|objbase|mfapi|mfidl|mfreadwrite|mferror|dbghelp|psapi|shellapi|shlobj|tlhelp32|avrt|bcrypt|iphlpapi|mstcpip|wingdi|winhttp|processthreadsapi|synchapi|winternl|ntstatus|timeapi|knownfolders|commdlg|winreg|winuser|comdef|wrl[^>]*|d3d[0-9]*|audioclient|mmdeviceapi|functiondiscoverykeys_devpkey|setupapi|hidsdi|xinput)\.h>'
for f in $(git ls-tree -r --name-only $REV -- $DIRS | grep -E '\.(c|cc|cpp|h|hpp|inl)$'); do
  git show $REV:$f | grep -qiE "$pat" && echo "$(git show $REV:$f | wc -l) $f"
done | awk '{n++; s+=$1} END {print n" files, "s" lines"}'
```

Crest: `REV=ed53ec6`, `DIRS="runtime/src runtime/games runtime/apps game-build/fefw/src"`. Recompia: `REV=5f98748`,
`DIRS="runtime/src runtime/games runtime/apps game-build/src"`.

Calls against the shim: the identifiers of the coupled Crest files, with `//` comments stripped, matching
`\b[A-Z][A-Za-z0-9]+[[:space:]]*\(` (562 distinct), intersected with every `\b[A-Z][A-Za-z0-9]+\b` token in
`git show 608a924c:` of each file under Recompia's `runtime/src/os/` (150 in common).

---

## 6. Execution plan (work packages)

Added 2026-12-03 when the port started. Kept current as steps land: the **Status** column and the notes under each step are the
record. "Codex" means a `codex exec` agent (`gpt-6.2-sol`, high effort) working in its own git worktree; every result is reviewed,
built and tested before it is committed, and design and integration decisions are made outside the agents.

### 6.1 Ground rules for the series

- **Branches.** One commit series per step on top of the previous step (`claude/linux-native-216e99` holds the series; a branch
  `claude/linux-l<N>` marks the end of each step). Commits are prefixed `L<N>:`. Nothing is pushed without the owner's go.
- **Shim source.** Recompia `origin/main` at `cc422cb3` (2026-11-30), not `608a924c`: since the plan was written the shim was split
  into per-topic files (`6013477f`, `fa511025`), got SRWLOCK and condition variables on the futex (`b1d4b6d3`), `SuspendThread` and
  `GetThreadContext` through a signal on Linux (`368d0b02`, which covers the sampler and watchdog item of L11) and named mutexes seen
  by other processes (`435c7e24`, which covers the core-slot item of L6). The Android files (`os_android_*`) are not taken.
  **Decided with the owner (2026-12-03): Crest keeps its own copy**, separate from Recompia (no shared module or subtree): the copy
  is trimmed to Linux x86-64 (no macOS or Android branches), and the Recompia-only state `os_posix_mem.cpp` reads there
  (`nxrt/notices.h`, `nxrt/platform_facts.h`, `zero_reclaim`, phone section folders) is removed, not hooked. The first commit imports
  the files unchanged so the history shows Crest's changes; `runtime/src/os/README.md` records the source commit, so later Recompia
  fixes can be ported by a diff against `cc422cb3`.
- **Crest-only platform needs** become `nx_os_*` functions declared in `runtime/src/os/nx_os_crest.h`, with an inline Windows side
  that calls exactly the Win32 function the code calls today (so the Windows build compiles to the same code) and a Linux side in
  `runtime/src/os/os_posix_crest_*.cpp`: the 64-bit address wait, thread affinity and nice, the `memfd_create` heap section, the
  x86-64 `CONTEXT`. Not more emulated Win32 in the shim.
- **Exclude list.** `runtime/cmake/linux_excludes.cmake` lists every source the Linux build leaves out, each with the step that
  removes it from the list. The list only shrinks; a step that adds an entry says why.
- **Windows check.** No Windows SDK is on the Linux PC that runs the port. Two ways, decided with the owner before L1 (6.3): a local
  clang-cl cross build against an `xwin` sysroot (base and step built with the same build id, binaries compared), or a CI job on
  `windows-latest` that does the same comparison. Until one exists, each step states which files it touches on Windows and that
  every such change sits behind `#ifndef _WIN32` or a CMake Linux branch.
- **Load.** Builds and agents under `nice -n 10 ionice -c2 -n6`; at most 3 agents, at most 12 parallel compile jobs in total, at most
  one game lift or game build at a time.
- **Reviewer pass.** Per step, a separate read-only agent reviews the step's diff; findings are verified before they are reported.

### 6.2 Packages

Size as in §3 (S/M/L). "Parallel" names packages of the same step that touch disjoint files and run as separate agents.

**L1: build skeleton** (sequential; 1c may split by directory)

| Pkg | Files | Done when |
|---|---|---|
| 1a | `runtime/src/os/` (shim files from Recompia `cc422cb3` with credit headers; `nx_os_crest.h`), `runtime/src/os/compat/` | shim compiles on its own under `NXRT_LINUX_NATIVE`; excluded on Windows by regex |
| 1b | `runtime/CMakeLists.txt` (option `NXRT_LINUX_NATIVE`, Linux branch: `NXRT_POSIX`, `_GNU_SOURCE`, compat include path, initial-exec TLS for the shim, `-Wl,--no-dependent-libraries`, test link options), `runtime/cmake/linux_excludes.cmake` | configure with `-DNXRT_LINUX_NATIVE=ON -DNXRT_BUILD_GFX=OFF -DNXRT_BUILD_GAMES=OFF`; without the option a non-Windows configure stops as today |
| 1c | minimal `#ifndef _WIN32` edits in `src/core`, `src/kernel`, `src/mem`, `src/services`, `src/diag`, `src/eh`, `src/ipc`, `src/loader`, `src/timestep`, `src/testtools`, `src/media` (parallel: kernel+mem+eh+ipc+loader / services+media / diag+core+timestep+testtools) | `libnxrt.a` links; `nxrt_tests` core groups pass on Linux (failing groups listed with the step that fixes them) |
| 1d | `.github/workflows/build-linux.yml` | configure, build, tests on `ubuntu-24.04` with Clang 18+ |

**L2: shim gaps for the core** (parallel: 2a / 2b / 2c / 2d)

| Pkg | Files | Done when |
|---|---|---|
| 2a | `os/nx_os_crest.h`, `os/os_posix_crest_wait.cpp`, `tests/test_linux_os.cpp` | `nx_os_wait64`/`nx_os_wake64`: a 32-bit sequence word beside the 64-bit value, futex wait on it, 64-bit recheck after waking; a test that reproduces `nvn_cmdq.cpp`'s producer/consumer protocol (`nvn_cmdq.cpp` itself switches in L4) |
| 2b | `src/diag/*` (`cpu_info.cpp`, `fault_watch.cpp`, working-set and memory queries), `gfx`-free callers of CPU sets and power throttling | `/proc`-based memory queries, CPU-set and power-throttling calls as documented no-ops, registry stubs answering "not found"; tests in the Linux group |
| 2c | `src/services/timezone.cpp` | `GetTimeZoneInformationForYear` replaced on Linux by the system tz database; test against a fixed zone |
| 2d | `src/core/dispatch.cpp`, `os/nx_os_crest.h` | flat-table base from the ELF image (`dl_iterate_phdr` on the executable); test that a function's offset round-trips |

**L3: memory and faults** (parallel: 3a / 3b)

| Pkg | Files | Done when |
|---|---|---|
| 3a | `os/os_posix_crest_mem.cpp` (memfd section), `src/mem/memory.cpp` (`heap_lazy_commit` default off on Linux, behind the existing key), `runtime/docs/CONFIG.md` row | memory groups pass; no file under `/dev/shm` after a killed run |
| 3b | `src/mem/write_watch.cpp` (signal path), `tests/test_write_watch_storm.cpp` | write-watch group passes, plus a fault-storm test that arms and releases pages from several threads |
| 3c | `linux_excludes.cmake` (`mem/unmapped.cpp`, `[memory] unmapped_access = crash` on Linux, documented) | stated in CONFIG.md |

**L4: graphics shell** (parallel: 4a / 4b, then 4c)

| Pkg | Files | Done when |
|---|---|---|
| 4a | `runtime/cmake/gfx.cmake`, `gfx_deps.cmake` (volk Xlib/XCB/Wayland defines, XDG cache), `tools/textures/src/a2b.cpp`, `bc7e_cpp_dispatch.cpp`, `tools/textures/cmake/a2b_cpp.cmake`, `tools/textures/scripts/fetch_third_party.sh` | transcoder builds on Linux with portable CPUID |
| 4b | `src/gfx/extras/*_linux.cpp` stubs for DLSS, XeSS, FFX, frame generation; `win_display_posix.cpp`; `haptic.cpp` without `renhdrum` | the vendor entry points answer "not available"; `[dlss] upscaler` falls back to `taau` |
| 4c | the rest of `src/gfx` (`nvn/*`, `play/*`, `platform.cpp`, `vk_device.cpp`), `nvn_cmdq.cpp` on `nx_os_wait64` | `nxrt_gfx_demo --headless` on lavapipe with 0 validation errors; `nxrt_gfx_tests` on lavapipe and RADV; GPU ASTC self-test on RADV (NVIDIA: no Linux NVIDIA PC here, reported as not run) |

**L5: the game renders natively** (5a / 5b / 5c parallel, then the runs)

| Pkg | Files | Done when |
|---|---|---|
| 5a | `recomp/cmake/` (a Linux clang toolchain), `recomp/cmake/NxRecomp.cmake`, `recomp/scripts/build_game.sh` | the six modules lift and compile as ELF static archives with the system clang |
| 5b | `game-build/fefw/CMakeLists.txt` (Linux branch), `src/fefw_main.cpp` (`SDL_ShowSimpleMessageBox`, `Z:` rewrite under `_WIN32` only), `runtime/src/core/pgo.cpp` (weak symbol), main-thread stack, `game-build/scripts/build_fefw.sh` | `Crest` links |
| 5c | `runtime/third_party/dav1d/CMakeLists.txt`, `runtime/cmake/media_deps.cmake` (POSIX C build, `NXRT_DAV1D_ASM=OFF`) | dav1d builds and the movie test group passes |
| 5d | runs | acceptance (1), (2), (4) of §3; (3) against Proton needs a Windows build of the same commit on this PC (6.3) |

Deviation from §3: the developer build links the runtime statically into `Crest`, as the Windows developer build does into
`Crest.exe`. `libfefw_rt.so` with its version script belongs to the player build and moves to L9, together with acceptance (4)'s
check that the three flat-table data exports resolve from the shared library; L5 checks the fast path in the static build.

**L6 / L7 / L8** (parallel with each other; the CONFIG.md rows are merged by hand)

| Step | Files | Done when |
|---|---|---|
| L6 | `src/kernel/sched.cpp`, `host_place.cpp`, `cpu_limit.cpp`, `starvation_guard.cpp`, `os/os_posix_crest_sched.cpp`, `nx_os_crest.h` | `[sched] linux_affinity`, `[sched] linux_nice`, off by default, each A/B against L5's baseline (§4) |
| L7 | `src/services/audio_sdl3.cpp` (from Recompia, plus boost and device id), `audio_sink.cpp` | 30 minutes on PipeWire without underruns; a device change while running |
| L8 | `runtime/third_party/dav1d/` (ELF `config.asm`, `-f elf64`), `media_deps.cmake` | movies at 1440p without dropped frames |

**L9: player build** (one agent): `game-build/release/fefw_build.py` (`x86_64-linux-gnu.2.35` target, both CPU variants, ELF link),
`game-build/fefw/CMakeLists.txt` (`libfefw_rt.so`, version script from `fefw_rt.def`, `--undefined` per export), `make-release-linux.sh`,
`.github/workflows/release.yml`. Needs Zig 0.17.0 on this PC (6.3).

**L10: launcher** (one agent): `launcher/src-tauri/src/host.rs` (new), `play.rs`, `dump.rs`, `steam.rs`, `setup.rs`, `update.rs` and the
pages that name `Crest.exe`; `cargo test`, `clippy`. The Steam Deck check is by hand (owner).

### 6.3 Prerequisites on the porting PC (CachyOS, Ryzen 7 9800X3D, RX 9070 XT on RADV)

| Need | For | State on 2026-12-03 |
|---|---|---|
| Clang 23, CMake, Ninja, NASM, SDL3 3.4, validation layers | L1-L8 | present |
| lavapipe (`vulkan-swrast`) | L4 acceptance | missing (needs a system package) |
| Python 3.13 venv with `recomp/requirements.txt` (uv) | L5 lift, shader corpus | missing |
| .NET 10 SDK, Ryujinx sources at the pinned revision | L5 shader cache (title screen) | missing |
| Zig 0.17.0 | L9; a Windows `Crest.exe` for the Proton side of L5 (3) | missing |
| Windows SDK sysroot (`xwin`) or a Windows CI job | Windows check | missing |
| A Windows build of the same commit under Proton | L5 (3), §4 A/B | needs a Windows runtime build (clang-cl + SDK) |

### 6.4 Status

| Step | Status | Commits | Notes |
|---|---|---|---|
| Plan | done | this section | |
| L1 | done, reviewer pass running | `b7c994e`..`5af01d0` (`claude/linux-l1`) | Core runtime and `nxrt_tests` build with Clang 23.1.5; 71/71 groups pass outside `linux_pending` (6 groups owned by L2/L3/L4/L6). Windows check (xwin, clang-cl, object by object against `6cec13b`): code, data and relocations identical in all 617 objects; `tt_core` differs in local symbol names only (`nxft_id_<line>`), `play_ui_about` embeds `__DATE__`/`__TIME__` (differs between two builds of one commit). |
| L2 | done, reviewer pass pending | `07da587` (`claude/linux-l2`) | 76/81 groups pass; `svc_timezone` fixed. Windows check: identical except `config.cpp`'s known-key table (new key `memory.linux_guard_rss_swap`, Linux A/B, off). |
| L3 | done, reviewer pass pending | `ce3ed3d`, `9fbfccf` (`claude/linux-l3`) | memfd section (no `/dev/shm`, nothing left after SIGKILL), `heap_lazy_commit` off on Linux, write-watch on the signal handler without locks or allocation (4,096-page storm test), section protection and `MapPhysicalMemory` as on Windows, `FILE_MAP_READ` views read-only (L1 review finding 4). |
| L4 | done, reviewer pass pending | `a686972` (`claude/linux-l4`) | Graphics shell, game module and tests build on Linux. RADV (RX 9070 XT): 154/156 test groups (open: `kernel_starvation` for L6, `gfx_limiter` timer precision, being fixed); lavapipe 71/71 graphics groups; `nxrt_gfx_demo` 0 validation errors and 0 warnings on RADV (headless and Wayland window) and lavapipe. NVIDIA and ANV not tested here. Language: the shim's `SUBLANGID` and region parsing fixed (en_US was British English). Windows check of L3+L4 (`9fbfccf`): identical except `config.cpp` (key table, as L2), and `api_dlss_replay`, `nvn_gpu_texture`, `vk_renderer`: `__LINE__` immediates of log/check macros shifted by the added `#if` lines (verified by disassembly), `nvn_pipeline`/`tt_core` local symbol names only. |
| L5 | done | `2e1f773`/`d568a98` (5a), `f3f5bf4` | (1) `gfx = none`, 60 s: 38.5 M SVCs, 0 unknown SVCs, 0 unhandled IPC commands, no fault, no freeze. (2) windowed on RADV: autosave notice, intro movie, title, prologue scene with dialogue (screenshots to 200 s); deadline report skipped 0, failed 0; 0 errors in the log. (3) native vs Proton (UMU-Proton 11.0-2e, Windows `Crest.exe` of the same commit built with clang-cl against xwin), 2 runs a side, 200 s each, `shot_diff.py` on 6 screenshots: the 4 screenshots of engine scenes (notice, prologue) are the same within noise; the 2 inside the intro movie differ because the movie starts about 0.25 s later under Proton (same scene, frames offset); each side identical run to run. Boot: RomFS ready 0.43-0.48 s native vs 1.26-1.27 s Proton, first frame 0.83-1.01 s vs 1.75-1.77 s. All 4 runs: 0 errors, textures failed 0. (4) flat call table fast path taken by the lifted code (perf branch samples at 67 inline sites). `[memory] heap_section = auto` is private memory natively, as under Wine: on RADV the memfd section made 16 pool imports fail and 10 pools fall back to copies, private memory none (two 80 s boots). |
| L6 | done, A/B: no result | `17cec51`, `9c2d051` | `[sched] linux_affinity`, `[sched] linux_nice`, both off; `kernel_starvation` passes on Linux. A/B on native Linux (RX 9070 XT, 9800X3D; 2026-12-03 17:11-17:51; 4 runs each, interleaved, 200 s, uncapped, offscreen 2560x1440, scripted presses into the prologue; `perf_report.py` over 17-18 steady 10 s windows per run; median [range]): mean fps base 620.9 [595.4..623.5], affinity 622.9 [605.8..625.1], nice 621.7 [604.2..624.7]; 1% low 247.0 [237.6..272.7], 243.2 [235.6..256.7], 248.2 [235.8..266.9]. All ranges overlap: no result. The scene is light (about 41 draws/frame, over 600 fps), not the CPU-bound map scenes of CLAUDE.md section 2: a real A/B needs a save on a battle map and the `fefw_map.tt` route (docs/PERF_ROUTES.md). Both switches stay off. |
| L7 | done | `bd50e1b` | SDL3 sink (after Recompia) with Crest's boost/limiter and device id. 30-minute offscreen run at 1440p on a muted PipeWire null sink: 1,821 s with 0 underruns, queue 29.7-45.0 ms (avg 41.9); the device removed at 900 s, the sink reopened on the remaining output 14 ms later with no underrun; 0 errors in the log. |
| L8 | done | `83b7582` | dav1d with x86-64 assembly on Linux: 1 thread 195.6 vs 72.7 fps C (1440p synthetic, 5 runs each), output byte-identical. In the 30-minute run the 1440p intro movie: 3,157 frames acquired, 0 skipped. |
| L9 | done | `1fcb655` | `libfefw_rt.so` (16 exports = `fefw_rt.def`), Zig player build for `x86_64-linux-gnu.2.35`, both CPU variants boot; executables need at most GLIBC_2.34. Release CI not run. |
| L10 | done, hand checks pending | `50cb9fb` | Runner "Native (no Proton)", off by default; native `Crest` started directly, own Steam shortcut without a compat tool, vendor upscalers and frame generation hidden, mods page note. Launcher cargo tests pass, `cargo check` for the Windows target passes (xwin). Play, Set up, Update and Add to Steam by hand on a desktop and a Steam Deck: owner. |
| Reviews | done | `81629ba`, `5e2d1c2`, `8c0932e`, `9c2d051` | Read-only reviewer passes on L1, L2-L4 and L5-L10; every finding verified and fixed or (L2-L4 #4: no destructors on a fault, as Windows' /EHsc) kept for parity with the reason in the commit. |
| Native vs Proton, map | measured | `71b2f18`, `b23b1fd` | Prologue battle map from a player save (route `fefw_map.tt` plus one press for the update notice), uncapped, offscreen; both executables from the locally built Linux package (native: `libfefw_rt.so` from the CI setup, Clang 18; Proton: `Crest.exe` with `fefw_rt.dll` from clang-cl 23 via xwin; neither with a runtime profile); UMU-Proton 11.0-2e; median [range]. **GPU-bound** (the player's settings: 3440x1440 at render ratio 0.67, shadows 4096, docked, full reflections, AO; 5 runs a side, interleaved): `map_still` native 183.6 [183.1..183.9] fps, Proton 185.1 [184.7..185.6] (+0.8%), 1% low 166.6 [164.3..167.1] vs 165.1 [162.0..167.1]. **CPU-bound** (720p, ratio 0.5, shadows 1024, reflections and AO off; 2 runs a side): native **294.8 [294.5..295.1] fps vs 259.1 [259.1..259.1] (+13.8%)**, 1% low **245.1 [244.2..246.0] vs 184.4 [183.7..185.1] (+33%)**. The render thread's own replay work (`nvn.rstats`) is lower natively: 1.58 vs 1.85 ms (GPU-bound), 1.49 vs 1.75 ms (CPU-bound). The "render thread replay" of the hitch scene lines (and `perf_report.py`) is higher natively (3.24 vs 2.27 ms) only because that timer starts before `acquire_slot()` (`gfx/nvn/nvn_gpu.cpp` `submit_on_render_thread`) and so contains the wait for a free GPU submission slot: natively the GPU back pressure lands on the render thread, under Proton on the game thread (the render thread shows it as idle). The scene lines do not split out `kHpRenderGpuWait`; doing so is a small diagnostic change for the owner (it changes the Windows log format). Movies (1440p, 60 fps cap, 2 runs a side): misses 8/13 native vs 7/10 Proton of 3,158 frames, 0 skipped on both; the player saw the intro movie stutter under Proton and not natively, which these decode counters do not capture (presentation pacing or Wine's thread priorities: not measured). All runs: 0 errors. |
| Handheld (Legion Go 2) | measured | `71b2f18` | Lenovo Legion Go 8AHP2 (Ryzen Z2, Radeon 780M-class iGPU on RADV, CachyOS deckify, kernel 7.3.5), on battery (AC off), native player build from the local package (Zig-linked `Crest`, `libfefw_rt.so`), prologue battle map from the player's save, `[am] operation_mode = handheld` (the game's 1920x1080 handheld config), `fps60 = 1`, render ratio default, offscreen 1920x1080; TDP set with `steamosctl set-tdp-limit` (the Steam slider's path; PL1/PL2/PL3 read back from the Lenovo firmware attributes) and reset to 35 W; power from `BAT0 power_now` and the APU's `power1_average`, averaged over the scene windows; one run per setting with warm caches (2026-12-03 21:05-21:15). `map_still`: **35 W** 99.5 fps, 1% low 74.2, battery 48.0 W, APU 35.0 W, 67.5 C; **25 W** 92.4-93.2 fps, 1% low 69-72, battery 36.2-36.5 W, 60 C; **15 W** 73.7-74.6 fps, 1% low 61.6-62.5, battery 24.4-24.7 W, 51 C (3.0 fps per battery watt against 2.1 at 35 W). The first runs on the device (35 W) were 44-69 fps with 55 frames over 25 ms: the pipeline and BC7 caches were still being filled; not counted. Not measured: a frame cap (offscreen rendering skips the presentation path, so `[display] fps_limit` does not act there), presentation through gamescope, Proton on the device. The Legion Go 2 was not detected as a handheld (the rule knew "Legion Go S" only; the same under Proton): fixed in `5c903dd` (family prefix "Legion Go"). **First run and building ahead** (25 W, each variant with its own fresh `MESA_SHADER_CACHE_DIR` and Crest pipeline cache, shader pack present): A cold 92.6 fps, 1% low 70.9, 0 frames over 25 ms on the map, 103 pipelines linked at the draw (3.8 ms in all), 6 hitches in the run (loading screens); B after `[boot] build_pipelines` with the desktop session's key file (891 keys built in 2.8 s) 92.2 fps, 1% low 69.4, 0 over 25 ms, 14 linked at the draw (0.3 ms), 5 hitches. Building ahead works natively but changes little on RADV. The device's very first run (55 frames over 25 ms) was the one-time shader pack build (`spirv.preload.pack` written by a background thread during that run, 185 MB from 12,000 `.spv` files read one by one) and the freshly copied RomFS not yet in the page cache. All runs: 0 errors. |
| Shader pack at Set up | measured | `f5e6281` | New `--build-shader-pack` (`[boot] build_shader_pack`): packs the translated shaders and exits before the game, a window or Vulkan; the launcher runs it as an optional Set up step after the translation (native, Windows, and Proton/Wine through the play runner; a failure does not block Play). Before, the first start read every shader as its own `.spv` file and wrote the pack in the background during that run. Reviewer pass: 4 findings (Set up and a running game both published through `.new`; the reorder flag was lost in a background rewrite; the pack mode returned with the Windows log writer alive; a wineserver could hold the step's output pipes) verified and fixed in `f5e6281`. Checks: Linux ctest on RADV 169/171 (the 2 count a real pad plugged into the test PC), launcher tests 69, Windows clang-cl build (only `fefw_main`, `nvn_shaders`, `config`, `runtime` objects differ, as intended) and launcher cargo check for Windows. **Legion Go 2 first start** (25 W on battery, 2 runs a side, alternating; each run with a fresh run folder and no order file, its own empty `MESA_SHADER_CACHE_DIR`, and the page cache of the shaders, pack, RomFS and binaries dropped with `POSIX_FADV_DONTNEED`; BC7 cache warm in both): pack build at Set up 7.3 s for 12,009 shaders (176 MiB); shader loads on the game thread up to the map (796 shaders) 399-406 ms from `.spv` files without the pack against 244-256 ms from the pack (worst single load 11.8-12.2 vs 8.0-8.7 ms); first load 1.69-1.72 vs 1.61-1.62 s; second load 1.01-1.34 vs 1.23-1.24 s (overlapping); first frame 1.38-1.39 vs 1.36-1.37 s; map 92.8 vs 92.6-92.9 fps, 1% low 69.5-71.0 vs 69.9-70.5, 0 frames over 25 ms on both sides; 5 hitches per run on both sides (loading screens); without the pack the run also spent 13.1 s writing it in the background. A small gain on the Legion's SSD, for the first start only (the second start had the pack before too); the larger effect is expected where separate reads are slow (Wine on a microSD card: Steam Deck boot shader wait 63 s -> about 11 s with a pack, earlier measurement), not measured on a Deck here. All runs: 0 errors. |
| Windows | checked | `9c2d051` | Final state against `6cec13b`, clang-cl with the same build id, object by object (617): code, data and relocations identical except `__LINE__` immediates of log/check calls shifted by added `#if` lines (`api_dlss_replay`, `nvn_gpu_pool`, `nvn_gpu_texture`, `vk_renderer`; verified by disassembly), local symbol names only (`tt_core`, `nvn_gpl`, `nvn_gpu`, `nvn_pipeline`) and `play_ui_about` (`__DATE__`/`__TIME__`, differs between two builds of one commit). The known-key table is identical (Linux-only keys are compiled out on Windows). The Windows launcher builds (`cargo check`, Windows target). |
| Timers | done | `bd50e1b` | Waitable timers on absolute `CLOCK_MONOTONIC` deadlines (median lateness 52 us); `gfx_limiter` 8/10 runs without nice (240 fps cap occasionally over its 6.5 ms limit). |

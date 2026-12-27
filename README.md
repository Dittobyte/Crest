<h1 align="center">
  <img src="docs/assets/logo.png" alt="Crest" width="460">
</h1>

<p align="center">
  <b>A static recompilation of <i>Fire Emblem: Fortune's Weave</i> (Nintendo Switch 2) into a native Windows game, with Linux and the Steam Deck through Proton. Native code, not emulation.</b>
</p>

<p align="center">
  <i>This is a fork of <a href="https://github.com/xinthefreefallxai/ObeliskChamber">ObeliskChamber</a> with some personal changes.</i>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-0.3.4-d9ac3f?labelColor=14161c" alt="Version 0.3.4">
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11-0078d6?logo=windows&logoColor=white&labelColor=14161c" alt="Platform: Windows 10/11">
  <img src="https://img.shields.io/badge/platform-Linux%20(Proton)-e95420?logo=linux&logoColor=white&labelColor=14161c" alt="Platform: Linux through Proton">
  <img src="https://img.shields.io/badge/Steam%20Deck-Proton-1a9fff?logo=steamdeck&logoColor=white&labelColor=14161c" alt="Steam Deck: through Proton">
  <img src="https://img.shields.io/badge/renderer-Vulkan%201.3-a41e22?logo=vulkan&logoColor=white&labelColor=14161c" alt="Renderer: Vulkan 1.3">
  <img src="https://img.shields.io/badge/license-GPL--3.0-e8dfb9?labelColor=14161c" alt="License: GPL-3.0">
</p>

<p align="center">
  <a href="../../releases/latest"><img src="https://img.shields.io/badge/%E2%AC%87_Download-latest_for_Windows-d9ac3f?style=for-the-badge&labelColor=14161c" alt="Download the latest release for Windows"></a>
  <a href="../../releases/latest"><img src="https://img.shields.io/badge/%E2%AC%87_Download-latest_for_Linux-e95420?style=for-the-badge&labelColor=14161c" alt="Download the latest release for Linux"></a>
</p>

<p align="center">
  <b><a href="../../releases">Releases</a></b> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="docs/SETTINGS_GUIDE.md">Settings guide</a> ·
  <a href="#mods">Mods</a> ·
  <a href="#contributing">Contributing</a> ·
  <a href="#credits">Credits</a> ·
  <a href="LEGAL.md">Legal</a> ·
  <a href="SECURITY.md">Security</a> ·
  <a href="../../issues">Issues</a>
</p>

> [!IMPORTANT]
> **No game files are included or downloadable here.** This project contains only its own tools and runtime. To play, you need your
> own legally dumped copy of the game; everything that reads the game happens on your PC. See [LEGAL.md](LEGAL.md).
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not share it.

> [!NOTE]
> **Built with AI, supervised by humans.** Most of the code and documentation is written by AI coding agents under the maintainers'
> direction. The maintainers play every build and decide what is merged; [CLAUDE.md](CLAUDE.md) holds the rules the agents work under.

## Status

Playable from start to finish on Windows; Linux and the Steam Deck run it through Proton. Releases are play-tests and get limited
testing, so report problems as [issues](../../issues). The program, settings and package files still carry their earlier names
(`Crest.exe`, `Crest.ini`, `Crest-launcher.exe`, the runtime `fefw_rt.dll` and the `[fefw]` settings
section), so existing installs, mods and settings keep working.

## Features

### Native, not emulated
- The game's ARM64 code is translated to C++ and compiled into a regular Windows program, on a small runtime that stands in for the
  console's system software and draws with Vulkan
- Faster translated game code, textures that stream in behind quick stand-ins, shaders kept in memory and built ahead, and fewer GPU
  barriers, for faster loading and fewer hitches
- Defaults that follow the hardware: worker threads, spin waits and background shader threads scale with the CPU
- **Intel GPUs** (Arc and integrated): the paths that lost the GPU at the title screen are turned off by themselves
  (`[gfx] intel_compat`)

### Easy setup
- A launcher that sets everything up from your dump, with nothing else to install, and updates itself
- Redesigned after the game's menus: a title-style list, framed panels with tabs, a help box and key help; keyboard and controller
  navigation as in the game, optionally drawn with the game's own menu art read from your dump
- Every game language, and DLC from your own dump

### Graphics
- **60 or 120 FPS**, with **frame-rate fixes** (`[fefw] frame_fixes`) so capes, hair, physics, camera shake, animations, map markers,
  menu timers and dialogue typing keep their real speed
- Any output resolution, render scale, a temporal upscaler and dynamic resolution
- **DLSS, FSR 3 and XeSS** upscaling, and DLSS or FSR 3 frame generation, with files you supply
- **Graphics presets** (Low / Medium / High / Ultra), plus reflections, ambient occlusion, crowd and scenery detail
- **Ultrawide** (21:9, 32:9 or wider): a wider view with menus, the HUD, panels, maps and full-screen pictures kept at 16:9
- **The game's own HDR picture** (`[hdr] mode = native`)
- Windowed, borderless or fullscreen

### Controls and sound
- Keyboard, mouse (through the game's own mouse controls) or any controller, with matching button prompts
- Stereo or 5.1 speakers, volume up to 200%, and movies decoded in step with their sound

### In the game's own menus
- **Recomp Options** under **+ > System**, built from the game's own Settings widgets, with Display, Graphics, Frame Rate and Audio
  tabs; most settings apply to the running game
- **Quit Game** under **+ > System**
- **Save slots** chosen from the title's Continue, New Game and Delete Save entries, and **Save and Load lists** in the + menu
- **DLC / Mods** on the title screen to switch every mod on or off
- An in-game settings overlay (**F1**) that no longer dims the game and can be moved with the mouse or the right stick

### Mods
- RomFS mods in the layout emulators use, code patches (`.ips`, IPS32, `.pchtxt`) applied when the game is built, and code mods as DLLs
  that can bring their own hook sites, give the game functions to call, edit its data files as they load and open list screens in
  the game's style (mod interface versions 2 to 4)

Release notes: [docs/releases](docs/releases).

> [!NOTE]
> A release is a general build that runs on any supported processor. If you know how to build from source, that is the better
> option: profile-guided optimisation, ThinLTO and tuning for your own CPU are available there. See
> [docs/BUILDING.md](docs/BUILDING.md) and [docs/PGO.md](docs/PGO.md).

## Requirements

- Windows 10 or 11, 64-bit
- A 64-bit CPU with SSE4.2 and POPCNT: an Intel Core i3 / i5 / i7 (2008) or newer, or an AMD FX (2011) / Ryzen or newer. Setup builds the game for your processor: CPUs with FMA3 (Intel Haswell 2013, AMD Piledriver 2012 and newer) get the faster build, older ones such as Sandy Bridge, Ivy Bridge and Xeon E5 v1 / v2 a compatible build that plays the same, a little slower. Older processors (Core 2, AMD Phenom) are not supported; Setup and `Crest.exe` say so instead of crashing
- A GPU with Vulkan 1.3 and an up-to-date driver
- 16 GB of RAM and about 30 GB of free disk space
- Your own decrypted dump of the game at update **131072**, in one of these forms:
  - a folder with `exefs\` and `romfs\`
  - a dump folder with `base\` and `updates\<version>\`
  - a [`.nup`](https://github.com/a55uka/nup) package

## Getting started

1. Download `Crest-<version>-win64.zip` from the [Releases](../../releases) page and extract it to its own folder.
2. Run `Crest-launcher.exe`.
3. On **Setup**, choose your dump folder (or **.nup** file) and press **Set up**. The launcher checks your files, builds the game on
   your PC and prepares the shaders. The first setup takes a while; you can **Pause** it and continue later.
4. Press **Play**.

Your saves are in the `save\` folder next to the launcher.

### Linux and Steam Deck

Download `Crest-<version>-linux-x64.tar.gz` instead, extract it and run `Crest-launcher.AppImage`. By default the game runs through
Proton or Wine. Play needs Steam with Proton, [umu-launcher](https://github.com/Open-Wine-Components/umu-launcher) (`umu-run`) or Wine.
You can also choose **Native (no Proton)** in Set up. To play from Steam (including the Steam Deck's Game Mode), press **Add to Steam**
on the Play page. After an update, run Set up in the launcher (Desktop Mode on a Deck) before playing from Steam.

### Settings

The launcher's **Settings** page covers resolution, frame rate, upscaling, window mode, sound and controls. Press **F1** in game for
the overlay, or open **+ > System > Recomp Options**. [docs/SETTINGS_GUIDE.md](docs/SETTINGS_GUIDE.md) lists the settings worth
changing, what each does and who gains from changing it (slower GPUs, small CPUs, Intel, ultrawide, HDR). Every option is described in
[runtime/docs/CONFIG.md](runtime/docs/CONFIG.md).

### Game language

**Settings > Language** (or **F1 > Game**) picks the language of the game's text and voices: Japanese, English (US or UK), French,
German, Italian, Spanish, Korean and Chinese (Simplified or Traditional). *Automatic*, the default, follows your Windows display
language and uses English when the game has no translation for it. The change applies the next time the game starts.

### DLSS (NVIDIA RTX only)

NVIDIA's files cannot be shipped here, so DLSS stays off until you add them. Take them from NVIDIA's
[Streamline SDK](https://github.com/NVIDIAGameWorks/Streamline) (v2.x, the `bin/x64` folder of the release, not the development one) and
put these four files in a folder named `upscalers\streamline` next to `Crest-launcher.exe`:

```
sl.interposer.dll   sl.common.dll   sl.dlss.dll   nvngx_dlss.dll
```

Then choose **DLSS** (or **Automatic**, which picks DLSS when the files and an RTX GPU are there) as the Upscaler in **Settings**, and
restart the game. `Crest.log` says `Streamline ... started` and `DLSS (Streamline)` when it works. The folder can be somewhere else:
set it under **Settings > Picture > DLSS (Streamline) folder**.

For DLSS frame generation (RTX 40 or newer, with Windows' hardware-accelerated GPU scheduling on) add five more files from the same
folder: `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `nvngx_dlssg.dll` and `NvLowLatencyVk.dll`.

On an RTX 30 or older GPU, NVIDIA's own files refuse frame generation. Some community mods replace some of these files to run it on
older GPUs. We don't ship or support them. If you use one, put its files in the same `upscalers\streamline` folder, replacing the
originals as the mod says, and set `frame_gen_any_gpu = 1` under `[dlss]` in `Crest.ini` in the run folder (or the environment
variable `NXRT_DLSS_FRAME_GEN_ANY_GPU=1`). The game then no longer turns frame generation off just because Streamline says the GPU
is too old, and the mod's own answer decides. `Crest.log` shows the outcome on its `framegen` and `dlss` lines.

### FSR 3 (any GPU)

FSR 3 needs AMD's signed FidelityFX files, which you download from AMD's
[FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) repository. Put them in `upscalers\fsr` next to
`Crest-launcher.exe` (create the folder):

```
amd_fidelityfx_upscaler_vk.dll   amd_fidelityfx_loader_vk.dll   FSR 3 upscaling (Kits/FidelityFX/signedbin of tag v2.4.0)
amd_fidelityfx_vk.dll                                            FSR 3 frame generation (PrebuiltSignedDLL of tag v1.1.4)
```

Choose **AMD FSR 3 upscaling** as the Upscaler and/or **AMD FSR 3 frame generation** under **Settings > Frame rate**, then restart
the game. Frame generation adds one generated frame between two real ones; the HUD and text are taken from the real frames, so they
stay sharp. It works best with VSync off on a 120 Hz or faster display: with VSync on the game renders at most half the refresh
rate, and on a display slower than twice the game's frame rate generation pauses. **Settings > Picture > FSR 3 (AMD) folder** shows
whether the files are found, and can point to another folder. If a file is missing, `Crest.log` names it and the game carries on with TAAU (or without frame generation).

### XeSS (any GPU, best on Intel Arc)

XeSS needs Intel's `libxess.dll`, which you download from `bin/` of the [XeSS SDK 3.0.2](https://github.com/intel/xess/releases/tag/v3.0.2)
release. Put it in `upscalers\xess` next to `Crest-launcher.exe` (create the folder). It also needs the
[Microsoft Visual C++ 2015-2022 Redistributable (x64)](https://aka.ms/vs/17/release/vc_redist.x64.exe). Then choose **Intel XeSS** as the
Upscaler in **Settings** and restart the game. If the file or the runtime is missing, `Crest.log` says so and the game uses TAAU.

### Keyboard and controller

Any controller works, and so does the keyboard, with no setup. The button prompts in the game follow the one you used last: press a
key and they show keys, touch the controller and they show its buttons. The keyboard drives the Switch buttons the game knows:

| Keys | Switch | |
|---|---|---|
| W A S D | Left stick | Move |
| Arrow keys, I J K L | Right stick | Camera |
| Enter, Space | A | Confirm |
| Esc, Backspace | B | Back |
| R | X | |
| F | Y | |
| Q / E | L / R | E: dash in town |
| Z / C | ZL / ZR | C: map in town |
| Tab | + | Menu |
| M | - | |
| 1 2 3 4, or numpad 8 2 4 6 | D-pad up, down, left, right | |
| V / B | Left / right stick click | |

The movement keys push the stick all the way. **F1** (settings), **F2** (frame rate counter) and **Alt+Enter** (full screen) are
the runtime's own keys. **F1 > Controls** lists the keys as they are now. To leave the game cleanly, use **Quit game** at the
bottom of the F1 menu (click it twice), **Quit Game** under **+ > System**, or close the window (**Alt+F4**): each saves the settings
and ends the game normally.

To change a key, close the game and edit `[bindings.all]` in `controls.ini` in the run folder (the game creates it on its first
start). Each line is `key = action`:

```
[bindings.all]
W = move_forward
Return = btn_a
G = btn_x
X = none
```

Left side: a key name (`Return`, `Space`, `Left Shift`, `Up`, `Keypad 8` ...). Right side: `move_*`, `look_*`, `dpad_*`, `btn_a`,
`btn_b`, `btn_x`, `btn_y`, `btn_l`, `btn_r`, `btn_zl`, `btn_zr`, `btn_plus`, `btn_minus`, `btn_lstick`, `btn_rstick`, or `none` to
switch a key off. An older `controls.ini` gets the keys above added at the next start (only keys you have not bound yourself; the
old file is kept as `controls.ini.bak`). To go back to the default keys, delete the `[bindings.*]` sections. Controller options (stick dead zones,
button mapping, prompts) are under **Settings** and **F1 > Controls**.

### Mouse

The game has its own mouse controls, made for the Switch 2's Joy-Con 2 used as a mouse, and the PC mouse drives them. Move the mouse
or click and the game switches to its mouse controls (its prompts show mouse buttons); press a key or touch the controller and it
switches straight back. Whichever you used last is in control.

- **Bases, dungeons:** the mouse turns the camera, left click talks, opens and attacks, right click cancels or opens the menu, the
  wheel zooms the camera while standing still. Walk with WASD or the stick.
- **Battle maps:** the mouse moves the map cursor (faster when you move it faster), left click selects and confirms, right click
  cancels.
- **Menus:** moving the mouse up or down moves the selection, left click confirms, right click goes back.

While the game is in its mouse controls the Windows pointer is hidden and kept in the window (it comes back where the game's pointer
was). A key, the controller, **Alt+Tab** or **F1** frees it. The game's own **System > Mouse Controls** page shows every button, and
its **System > Settings** set the speeds: the rows marked (Mouse) on the General, Battle and Bases/Dungeons tabs (camera
sensitivity, map cursor speed, menu cursor speed), and **Method for Switching to Mouse**, which should stay automatic. Leave the
game's angle calibration alone (a desk mouse needs none; **Reset Calibration** undoes it). **F1 > Controls > Mouse** has the PC side:
mouse controls automatic, always or off, and the mouse speed before the game's own (`[mouse] jc2_speed` in `controls.ini`).

On battle maps, hold **Y** (keyboard **F**) to move the cursor faster with the stick or keys.

### DLC

DLC is used when you dump it from your own copy, like the game. Put each add-on in `dlc\<title id>\romfs` of your dump folder (next
to `exefs\` and `romfs\`, or next to `base\` and `updates\`). A `.nup` with add-ons is unpacked that way on its own. The **Play**
page lists the DLC it found.

### Mods

RomFS mods go in the `mods\` folder next to the launcher (**Play** > **Open mods folder**), in the layout emulators use:
`mods\<mod name>\romfs\...`. Files in a mod replace the game's files at the same path. If two mods change the same file, the mod
whose name sorts last wins, so you can name them `01-...` and `02-...`. Rename a mod to start with `-` or `_` to turn it off.

Code mods (exefs patches) go in `mods\<mod name>\exefs\` or a folder inside it: an `.ips` / `.ips32` file named after main's
build ID (`DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips`) or a `.pchtxt` with that `@nsobid`. Because the game code is compiled ahead of
time, they are applied when the game is built, not when it starts: after adding, changing or removing one, press **Set up** again
(the Play page says the build is out of date). Patches for the other modules (sdk, subsdk*) are not used. A mod whose patches
cannot be applied (a patch on an instruction this port hooks, outside main, or a file Set up cannot read) is left out with a note
naming it, and the other mods are still applied; the game's log says at each start which mods' patches are in the build and which
were left out. A `.pchtxt` is read as EmblemWeave reads it: lines before the first `@enabled` / `@disabled` apply, offsets may
have any number of digits and a `0x`, and bytes may be run together or two digits apart. A patch may also add code in the padding right
after main's code or rodata (a "code cave", up to the next 4 KiB page): Set up then grows that segment so the code is built in.
Removing a mod that only adds hook sites (`.sites`) builds the game again; switching it off (in the Mods menu, or with a `-` or `_`
at the start of its folder name) does not: the build keeps its sites.

Code mods made for this port can also be DLLs in the mod's `exefs\` folder (`mods\<mod name>\exefs\<mod>.dll`), so one mod folder can
carry an emulator's patches and this port's DLL side by side. They load when the game starts and can hook the game at the sites it was
built with. A DLL mod that needs hook sites of its own lists them in a `.sites` file beside it (see
[mod_api.h](runtime/include/nxrt/mod_api.h)); like exefs patches, they are added when the game is built, so press **Set up** after
installing, updating or removing such a mod (switching it on or off in the Mods menu needs only a restart; a mod whose sites
the current build lacks is named on screen at start and marked "needs Set up" in the menu). From interface version 2 a mod can also give the game functions of its own to call, which is what adding an entry to one
of the game's menus needs, and from version 3 a mod can change the game's data files as they are loaded (add rows to a table,
for example), so two mods that add to the same file no longer overwrite each other. From version 4 a mod can show a list screen in the game's own style, with a value per row that left and right change. A DLL runs with the same rights as the game: only install mods you trust. `[fs] dll_mods = false` in `Crest.ini` turns them
off. Writing one: [runtime/include/nxrt/mod_api.h](runtime/include/nxrt/mod_api.h).

Mods can be switched on and off in the game: the title screen's DLC entry reads **DLC / Mods** and lists every mod folder on a RomFS
tab and an ExeFS tab. The switch is the file `mod.ini` in the mod's folder (`romfs = on` / `off`, `exefs = on` / `off`; no file means
on), which you can also edit by hand. RomFS files and DLLs follow it at the next start, exefs patches at the next **Set up**.

### Updating to a new release

Extract the new zip to a new folder, copy your `save\` folder (and `mods\`, if you use mods) into it, and run **Set up** again.

## Troubleshooting

- **"These game files are a different version"**: only update 131072 is supported. Check that you dumped the update, not only the
  base game.
- **Setup stopped or failed**: press **Set up** again to continue where it stopped. **Open full log** on the Setup page shows what
  went wrong.
- **The game closes or freezes**: look at `Crest.log` in the launcher's folder, and update your GPU driver.
- **Intel GPU, crash at or after the title screen**: the log should have a `GPU quirks: [gfx] intel_compat on` line. If you copied
  `Crest.ini` from a test build, remove the lines you added to its `[nvn]` and `[gfx]` sections: a key set by hand wins
  over the Intel defaults.
- **A short black flash, blocky clouds or slow texture pop-in after loading** in an older build: update; 0.3.0 fixes these.

## Reporting problems

Open an [issue](../../issues) with `Crest.log`, your GPU, driver and Windows version, and the release you used. Please do not attach
game files or anything made from them.

## Building from source

See [docs/BUILDING.md](docs/BUILDING.md). Profile-guided builds: [docs/PGO.md](docs/PGO.md). Repeatable performance runs (scripted
routes, an A/B runner and a report): [docs/PERF_ROUTES.md](docs/PERF_ROUTES.md). Setting up and starting Crest from another
launcher, without Crest-launcher's window: [docs/HOSTING.md](docs/HOSTING.md).

## Contributing

Contributions are welcome: open a pull request against `master`, or an [issue](../../issues) first for anything large.

- Keep game files and anything made from them (dumps, extracted assets, decompiled code) out of the repository and out of pull
  requests. Addresses, offsets and hook code are fine.
- Don't copy code from other mods or ports unless its licence allows it; credit what you build on, as the [Credits](#credits) do.
- A change to `recomp/games/fefw/builds/<build ID>/main.sites` or to the code converter needs a new **Set up** to take effect; say so in the pull
  request.
- Describe what you tested and on what hardware.
- Code mods that don't need a change here are best shared on their own (see [Mods](#mods) and
  [mod_api.h](runtime/include/nxrt/mod_api.h)).

## Credits

Crest builds on the projects below. Thank you.

**Contributors**
- **Stellarznith** (DualSense haptic feedback, the F1 upscaler and frame generation status, translations), **Aidan Kinzett** (the
  Linux package and starting the game through Steam's Proton or Wine), **ranbinrang-rgb** (code mods as DLLs, and mods that bring
  their own hook sites), **Abubakar-ux** (the frame rate counter with frame generation), and everyone who filed issues and helped test.

**Techniques from other ports and mods** (the idea and its findings; our own code, written here)
- **[EmblemWeave](https://github.com/XiONDiGiTaL/EmblemWeave)** (XiØN): prompt fonts read through the RomFS, the `.pchtxt` rules,
  mod API version 7's on-screen notices and the shared `nxp.host`, `nxp.notice`, `nxp.input`, `nxp.capture`, `nxp.render` and
  `nxp.graphics` interfaces (EmblemWeave 2edf96c, GPL-3.0-or-later), and Kefu Chai's finding for keeping the on-screen keyboard
  running while other events wake the window's thread (EmblemWeave b37b5024, GPL-3.0-or-later).
- The continued **[fefw-recomp](https://github.com/metrist38/fefw-recomp)** (metrist38): the launcher's mod manager, browser and
  installer, `-mcx16` for the whole runtime, and the idea of an output size that follows a small screen.
- **Eden** and **Eglantine** (GPL-3.0-or-later): how mods are loaded, read and matched (behaviour only, no code taken).
  **sigmabeta** (Eder Bastos): the FSR 4 device features on RDNA 4, the residency feedback barrier, and the Windows/Linux file layer
  (`nxrt::os`) that save data and game files go through. **Ryujinx** TextureScaling: the idea behind host-side dynamic resolution
  (`[nvn] dynres_host`).
- **xc2-recomp** (PR 215): lifting only the functions a mod changes into a DLL that is swapped in at game start; **N64: Recompiled**
  (N64ModernRuntime): jumping over a compiled function's start; **MinHook**: jump blocks near the code. The ideas behind mod swap
  (`"mod_swap"` in `build_options.json`), no code.
- The **Super Ultrawide 32:9** mod for this game (no licence stated, so ideas only): moving the HUD's panes where their global matrix
  is built (`[fefw] ultrawide_hud`), and a checklist of ultrawide places to look at. No code or tables taken.
- **Mi-Kel** ([EmblemWeave #71](https://github.com/XiONDiGiTaL/EmblemWeave/pull/71)): the code mods' panels (the Mods window on
  F8 and the menu's Mods tab, `add_panel`, `panel_visible`, the `NxModUi` widgets). Ported from that pull request (GPL-3.0, as here)
  with the same interface, so a mod's panel works in both runtimes.
- **Savage Wind Recomp** (Revivedx): scripted performance routes, DLSS model E on RTX 20 / 30 cards, a compiler barrier on polling
  loops and inline multiply-adds for the compatible build.
- **ProjectReLink**: Vulkan objects destroyed on a low-priority thread (`[nvn] reaper`). **TotK Recomp**: the profile stamp that
  warns when a runtime profile is out of date.
- The Intel players whose logs and test runs made the Intel fixes possible.
- The [Fortune's Weave decompilation project](https://code.vexcited.com/decompile/fefw): its function and class names helped find the
  game's menu code. No code from it is used.

**Tools and libraries**
- [nxrecomp](https://github.com/drakolordx7/nxrecomp) by drakolordx7: the recompiler.
- [drakolordx7/switch2-recomp](https://github.com/drakolordx7/switch2-recomp): the launcher design this launcher follows.
- [nxnative-penis6](https://git.eden-emu.dev/penis6/nxnative-penis6) by seedds (MIT): the movie decoder front end, its dav1d copy and
  several hardware facts (notices in `runtime/THIRD_PARTY_NOTICES.md`).
- [Kompas9's Switch-Game-Patches](https://github.com/Kompas9/Switch-Game-Patches) (MIT): the Fortune's Weave ultrawide patch, whose sites and
  findings `[fefw] ultrawide` re-implements as runtime hooks.
- [Fortune's Eden](https://github.com/TheSneakyBadger/FEFW-Stable-with-60-FPS-Patch) by TheSneakyBadger (GPL-3.0-or-later), whose map
  started from Jbuck7's 60 FPS cheat: the per-frame sites and scaling rule `[fefw] frame_fixes` re-implements as runtime hooks, and the
  graphics settings files and keys behind `[fefw] reflections`, `ambient_occlusion`, `crowd_detail` and `scenery_detail`.
- [Ryujinx / Ryubing](https://git.ryujinx.app/ryubing/ryujinx) (MIT): the shader translator and tiling code; [Mesa](https://gitlab.freedesktop.org/mesa/mesa) NAK (MIT).
- SuperMarioWonderRecomp (MIT); smo-recomp, ScarletNX and ssbu-recomp (GPL-3.0); [yuzu and Eden](https://git.eden-emu.dev/eden-emu/eden)
  (GPL); libnx (ISC); LLVM libc++abi (Apache-2.0 with LLVM exceptions).
- [Hookshot](https://github.com/NotRexed/Hookshot) (GPL-3.0) and SkyboundTotk: the RomFS mod folder layout and rules followed here, so
  mods work the same in both.
- [Recompia](https://github.com/Dittobyte/Recompia) (GPL-3.0-or-later): the POSIX shim behind the native Linux build (`runtime/src/os`,
  taken at `cc422cb3`; by mishap, featureJosh, Copexit, mikeydoom, BrendoAlmeida, drako, Exonot, Pedro and Piktrip), the SDL3 audio
  sink and the crash reporter's Linux side it was modelled on, its copy of miniz (MIT), and the Linux port the plan follows.
- [Trinity](https://github.com/XiONDiGiTaL/Trinity) (XiØN, MIT): the launcher's Trinity page and the bundled Trinity Core, the shared
  plugin layer for EmblemWeave, fefw-recomp and Obelisk Chamber (`launcher/src/trinity/`, `plugins/TrinityCore/`).
- [nup](https://github.com/a55uka/nup) by a55uka: the `.nup` package format the launcher can read.
- [zbic](https://github.com/kinnay/zbic) by Yannik Marchand (GPLv2; installed by pip at setup, not included here): ZBIC decompression.
- [Recomp Achievements](https://github.com/elripalda/RecompAchievements) by Ripalda (its own licence, which lets open-source games use it
  under theirs), with [rcheevos](https://github.com/RetroAchievements/rcheevos) and cJSON inside it (MIT): RecompLauncher achievements.
- [dav1d](https://code.videolan.org/videolan/dav1d) (BSD-2-Clause), [libvpx](https://chromium.googlesource.com/webm/libvpx) (BSD-3-Clause),
  [Zstandard](https://github.com/facebook/zstd) (BSD), [SDL3](https://github.com/libsdl-org/SDL) (zlib), volk, VulkanMemoryAllocator, Dear ImGui (MIT),
  Vulkan-Headers (Apache-2.0 or MIT).
- [libopus](https://opus-codec.org/) (BSD-3-Clause) decodes achievement sounds from RomFS when available.
- [astc-encoder](https://github.com/ARM-software/astc-encoder) (Apache-2.0), [bc7enc_rdo](https://github.com/richgel999/bc7enc_rdo)
  (MIT or public domain), ISPC (BSD-3-Clause).
- AMD FidelityFX / FSR SDK headers (MIT), NVIDIA Image Scaling (MIT), NVIDIA Streamline headers (MIT). No AMD or NVIDIA binaries
  are included; FSR and DLSS files are not distributed.
- [Sascha Willems' Vulkan samples](https://github.com/SaschaWillems/Vulkan) (MIT): the stand-in shader test corpus.
- [Kenney input prompts](https://kenney.nl/assets/input-prompts) (CC0), DejaVu fonts, [Noto Serif](https://github.com/notofonts/latin-greek-cyrillic) (OFL-1.1, achievement messages), [Tauri](https://tauri.app), [Lucide](https://lucide.dev) icons (ISC).

Licence texts: `runtime/THIRD_PARTY_NOTICES.md`, `recomp/THIRD_PARTY.md`, `tools/*/licenses/`, `tools/textures/THIRD_PARTY.md` and the
licence files inside `runtime/third_party/`. All of these licences are compatible with the GPL-3.0 this project is released under.

Sister projects: [Zonith](https://github.com/Dittobyte/Zonith) and [Recompia](https://github.com/Dittobyte/Recompia).

## License

GPL-3.0 ([LICENSE](LICENSE)). Third-party code keeps its own licence. The licence grants nothing for Nintendo's game.

Crest is an independent, non-commercial fan project, not affiliated with or endorsed by Nintendo or Intelligent Systems. *Fire Emblem*
and *Nintendo Switch* are trademarks of Nintendo.

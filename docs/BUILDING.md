# Building from source

For development. Players should use the zip on the Releases page instead. You need:

- Visual Studio 2022 Build Tools or newer, with "Desktop development with C++" (found with vswhere)
- LLVM 23 or newer (`clang-cl`), in `C:\Program Files\LLVM\bin`, or named by `NX_LLVM` (its bin folder) or `NX_TOOLCHAIN` (a folder with `llvm\bin`)
  Visual Studio 18's C++ library (MSVC 14.52) refuses clang older than 22 with error STL1000; the build scripts and Set up check
  the version first and say so.
- CMake 3.25+, Ninja, Git, [uv](https://docs.astral.sh/uv/) (it fetches Python 3.13), .NET 10 SDK, PowerShell 7 (or Windows PowerShell)
- for the launcher: Rust (stable) and Node.js 20+
- for a release package (`make-release.ps1`): the Vulkan SDK (`VULKAN_SDK` set): its `spirv-cross.exe` and `glslang.exe` go into the
  package for Set up's lighting shader step, and the script stops without them. In a checkout, Set up finds them through `VULKAN_SDK`
  too; without them the step logs that it can't run and the game uses the translated shader.
- NASM 2.14+ (on PATH, or `NX_TOOLCHAIN\bin`, or `-DNXRT_NASM=<nasm.exe>`): the movie decoder's assembly. Without it the runtime still
  builds, but the decoder is C only and 1440p movies fall behind their sound; CMake warns and the log says "C only". A release runtime
  must have it: configure with `-DNXRT_DAV1D_ASM=ON` (a missing NASM then fails the configure), and `make-release.ps1` refuses a
  `fefw_rt.dll` built without it. Install with `winget install NASM.NASM` or `choco install nasm`.
- optional: sccache

## With the launcher

```
git clone <this repository> fefw-recomp
cd fefw-recomp\launcher
npm install
npm run tauri build -- --no-bundle
```

Start `launcher\src-tauri\target\release\Crest-launcher.exe`. Built inside a checkout, it works on that checkout: the Setup page lists
which build tools it found and runs, in order, with the log on screen:

1. the Python environment (`tools\.venv`)
2. the game code from your dump: `game\dump\exefs` (the console's `main` is ZBIC-compressed and is written uncompressed)
3. the recompile: lift and compile the six modules into `work\build\fefw` (the long step)
4. the texture transcoder sources (astc-encoder, bc7enc_rdo)
5. `Crest.exe` in `game-build\fefw\build\release`
6. the shader translator (fetches Ryujinx's shader code, MIT, at a pinned revision, and builds it)
7. the shaders: found in your romfs and translated to SPIR-V in `work\shaders\spirv`
8. `Crest.ini` in the run folder (`work\play` unless you choose another)

## By hand, from a clean checkout

From the repository root, in a normal command prompt (the scripts set up the Visual Studio environment themselves):

```
:: 1. Python environment
uv venv tools\.venv --python 3.13
uv pip install --python tools\.venv -r recomp\requirements.txt

:: 2. your dump's ExeFS into game\dump\exefs (main written uncompressed; the dump itself is only read)
tools\.venv\Scripts\python -I tools\nso\prepare_exefs.py --exefs D:\dumps\fefw\updates\131072\exefs

:: 3. lift and compile the six modules into work\build\fefw (NX_JOBS = compile processes, default 20)
recomp\scripts\build_game.cmd fefw

:: 4. texture transcoder sources (optional, recommended), then Crest.exe
pwsh -File tools\textures\scripts\fetch_third_party.ps1
pwsh -File game-build\scripts\build_fefw.ps1

:: 5. the shader translator: Ryujinx's sources at the pinned revision, then the harness
git clone --filter=blob:none --no-checkout https://git.ryujinx.app/ryubing/ryujinx.git work\refs\ryubing
git -C work\refs\ryubing checkout a82350bb774f70fcbd41c9987bf67a3775409963
pwsh -File tools\shaders\scripts\setup_ryujinx.ps1 -Ryubing work\refs\ryubing
dotnet build tools\shaders\harness\SpirvHarness.csproj -c Release

:: 6. the shaders of your romfs, translated to SPIR-V
tools\.venv\Scripts\python -I tools\shaders\ampere\extract_corpus.py --romfs D:\dumps\fefw\updates\131072\romfs ^
    --main game\dump\exefs\main --exefs game\dump\exefs --out work\shaders\corpus --jobs 8
dotnet tools\shaders\build\bin\Release\net10.0\spirv_harness.dll --batch work\shaders\corpus --out work\shaders\spirv --jobs 8
```

Then make a run folder with a `Crest.ini` and start `Crest.exe` there:

```ini
[log]
path = Crest.log
[fs]
exefs = C:/src/fefw-recomp/game/dump/exefs
romfs = D:/dumps/fefw/updates/131072/romfs
save_dir = save
[nvn]
shader_cache = C:/src/fefw-recomp/work/shaders/spirv
bc7_cache = C:/src/fefw-recomp/work/bc7_cache
[dlss]
upscaler = taau
[fefw]
fps60 = 1
output = 1440p
render_ratio = 1.0
```

The toolchain can live anywhere: `NX_LLVM` (clang-cl's folder) for the lift, `NX_LLVM_BIN`, `NX_CMAKE_BIN`, `NX_NINJA_BIN`, `NX_VCVARS`
or one `NX_TOOLCHAIN` folder for the runtime (see `runtime\scripts\env.cmd`), and `-DNXRT_NASM=<nasm.exe>` for NASM.

Runtime tests: `pwsh -File runtime\scripts\build.ps1 -Test`.

For the native Linux developer build, use CMake 3.29 or newer, Clang, LLD and Ninja. Point `FEFW_LIB_DIR` at the
folder containing the six ELF archives and `main.sites` from your own lift.

```sh
env FEFW_LIB_DIR=/path/to/lifted/archives bash game-build/scripts/build_fefw.sh
```

Run `game-build/fefw/build/linux/Crest` from a separate run folder with the same `Crest.ini` layout and native paths.
For a service boot test with no Vulkan device, set `[boot] gfx = none` and `max_seconds = 60`. The deadline writes a
service summary and exits with code 124. There are no GPU replay counters in this mode.

FSR 3 in a source build: put AMD's DLLs in `upscalers\fsr` next to `Crest.exe` or in the run folder (or name the folder in
`[upscale] fsr_dll`): `amd_fidelityfx_upscaler_vk.dll` and `amd_fidelityfx_loader_vk.dll` from `Kits/FidelityFX/signedbin` of the
[FSR SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) tag v2.4.0 for upscaling, and `amd_fidelityfx_vk.dll` from
`PrebuiltSignedDLL` of tag v1.1.4 for frame generation. `game-build\scripts\make-release.ps1` downloads the same files (sha256 and AMD
signature checked) into the release package; they are never committed.

## Linux package

The Linux package includes `libfefw_rt.so` and the SDK for a native x86-64 player build. Bundled Zig builds a PIE for
`x86_64-linux-gnu.2.35`. The resulting `Crest` looks for the runtime next to itself. For a manual build, run these
commands from the extracted package.

```
tools/python/bin/python3 -I tools/build/fefw_build.py --target linux --exefs /path/to/exefs --game . --jobs 4
./Crest --exefs exefs --romfs /path/to/romfs
```

The build command links the executable only. For rendering, translate your dump's shaders and set `[nvn] shader_cache`
to the SPIR-V folder as in the developer build above.

In the Linux release AppImage, choose **Settings → Launcher → Runner → Native (no Proton)**, save, then run **Set up**.
The default is still Proton or Wine. Run Set up for each target whose game build is missing or out of date.
Once both builds are ready, their Steam shortcuts can use the same run folder and `Crest.ini` without rewriting it. The launcher
writes shared paths using Wine's root drive, which native Crest also understands. For a custom save folder shared between
runners, use a relative path or a path like `Z:/home/deck/saves`.
The native shortcut starts `Crest` directly. Windows code mods (`exefs/*.dll`), vendor upscalers and frame generation require the Windows build.

To manually build `Crest.exe` for an external Proton or Wine runner, omit `--target linux`. The Windows runtime and SDK
remain in the Linux package. To update a manual install, extract the new tarball over it and rerun the same build command.
The launcher follows this repository's releases (`Dittobyte/Crest`). A fork can build one that follows its own: `FEFW_UPDATE_REPO=<owner>/<repo>` at build time, and `FEFW_BUILD_ID=<tag>`
when its release tags are not version numbers (any other latest tag then counts as an update).

The Linux package is made from the Windows one, after `make-release.ps1`, on x86_64 Linux or WSL2. It also needs a
`libfefw_rt.so` built with Clang and `-DNXRT_LINUX_NATIVE=ON -DFEFW_RT_DLL=ON` from `game-build/fefw` (target
`fefw_rt`). Build the library against glibc 2.35 or earlier. Release CI uses an Ubuntu 22.04 build container.

```
bash game-build/scripts/make-release-linux.sh work/release/Crest-<version>-win64.zip --runtime build/linux-player-rt/libfefw_rt.so
```

It keeps `fefw_rt.dll` and the Windows SDK, adds `libfefw_rt.so` at the package root and in `tools/build/sdk`, and replaces the launcher (an AppImage
built there), Python (a relocatable CPython from python-build-standalone with the same packages), Zig (same version) and the shader
translator (`dotnet publish -r linux-x64`). It writes `work/release/Crest-<version>-linux-x64.tar.gz`.

It needs Node 20+, Rust, the .NET 10 SDK and Tauri's Linux packages. On Debian/Ubuntu (tried on Ubuntu 26.04, in WSL2):

```
sudo apt install build-essential file curl git rsync unzip python3 nodejs npm dotnet-sdk-10.0 \
    libwebkit2gtk-4.1-dev libxdo-dev libssl-dev libayatana-appindicator3-dev librsvg2-dev
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh
```

Other distributions need the equivalent packages. In WSL2 the Windows `PATH` is appended to the Linux one; the script drops those
`/mnt/...` entries, because `linuxdeploy` (the AppImage step) crashes on an unreadable one. Build from a checkout on the Linux
filesystem (`~/fefw-recomp`), not `/mnt/c/...`: it is much faster.

## Repository layout

| Folder | What |
|---|---|
| `recomp/` | nxrecomp, the AArch64 to C++ lifter (Python), its CMake glue and the per-game config (`recomp/games/fefw`) |
| `runtime/` | the host runtime: kernel and services, NVN2 on Vulkan, audio, input, movies (`runtime/games/Crest`: this game's hooks) |
| `game-build/` | builds `Crest.exe` from the runtime and the lifted libraries |
| `tools/` | `nso/` (dump preparation), `shaders/` (Maxwell/Ampere shader translator), `textures/` (ASTC to BC7), `tiling/` |
| `launcher/` | the Tauri launcher; `launcher/icon/make_icon.py` draws the app icon |

Generated files stay in `game/` and `work/`, which are git-ignored and must never be committed.

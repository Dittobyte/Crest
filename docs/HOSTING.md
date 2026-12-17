# Hosting Crest from another launcher

Crest ships its own launcher (`Crest-launcher.exe`), and players who install Crest alone keep using it. Another launcher can
set up, configure and start Crest without opening that window. It runs `Crest-launcher.exe` with one of the flags below and reads
the files described here. Each flag prints to stdout and exits. Without one of them, `Crest-launcher.exe` opens its window as before.

The install folder is the release package unpacked as it is (`Crest-<version>-win64.zip`, or `-linux-x64.tar.gz` on Linux, from
the GitHub releases of `Dittobyte/Crest`). `Crest-launcher.exe` stays in it: Set up uses its `tools/` folder. The game is built in
that folder, and its settings, saves and logs stay there too.

`<dump>` below is the player's own game files: a `.nup` package, or a folder with `exefs` and `romfs` in it (or `base/` and
`updates/`). A folder dump stays where it is, because the game reads its RomFS from there while it plays. A `.nup` is unpacked into
`nup_dump/` in the install folder. Pass `--game=<dump>` as one argument, or `--game <dump>` as two.

- **Relative paths:** a relative `<dump>` is taken from the current folder.
- **A `.nup` that is gone:** it still counts when its finished unpack is in `nup_dump/`, because the game reads the unpack.
- **A `.nup` that was never unpacked and isn't there:** it is not found (`--prepare` fails with kind `input`, `--status` says
  `no_game`).

RecompLauncher reads `recomplauncher.json` at the top of the zip and runs `--prepare` without `--json`. That use is unchanged. Its Play
runs the launcher with `--play`, which starts the set-up game without the window, waits for it and exits with its code; on a
failure the last line it prints says why. A host that starts `Crest.exe` (or the native `Crest`) itself does not need it.

**Start it with stdout redirected** (a pipe or a file), and read stdout and stderr until the process ends. On Windows,
`Crest-launcher.exe` is a GUI program:

- **From a console:** it writes to that console, but the console doesn't wait for it, so the exit code is lost. To run a flag by
  hand and keep the code, use `start /wait Crest-launcher.exe --status --game=...` or redirect its output.
- **Handles:** the host's handles are not passed on to the programs Set up starts. Once the run ends, its stdout reaches its end.

## Set up: `--prepare`

    Crest-launcher.exe --prepare --json --game=<dump> [--jobs N]

This does what the Setup page's **Set up** button does, then what its **Play** does before it starts the game (Crest.ini's paths).
It never asks anything.

- **How long it takes:** an hour or more the first time.
- **Running it again:** cheap. When the game in the folder is already built for this release, it finishes at once with
  `Already built`.
- **Stopping it:** a run that is cancelled or fails keeps the steps it finished.
- **Build processes:** `--jobs N` sets them. Without it, the value from Crest-launcher's own Settings is used, else one fewer than
  the CPU threads.

With `--json`, every stdout line is one JSON object, and nothing else is printed there:

| Line | Meaning |
|---|---|
| `{"state":"progress","pct":42.5,"message":"Translating the shaders"}` | How far it is (0 to 100, one decimal; never goes back) and what it does. Repeated every 5 minutes while a long step prints nothing. |
| `{"state":"log","message":"..."}` | A line of Set up's own log (all of it is also in `setup.log` in the install folder). |
| `{"state":"done","message":"Ready to play"}` | The last line on success (`Already built` when there was nothing to do). Exit code 0. |
| `{"state":"error","kind":"...","message":"..."}` | The last line on failure. Exit code 1. `message` is for the player and may have several lines. |

The error `kind` says what to do next:

- `input`: the game files are missing, unusable or the wrong version. Ask the player for them again.
- `cpu`: this processor can't run the game.
- `setup`: the build failed or stopped. Offer to try again, and point at `setup.log`.
- `cancelled`: the host asked it to stop (see below).

**Cancelling:** with `--json`, write the line `cancel` to prepare's stdin. It stops the build and everything it started, then ends
with `kind: cancelled`. Don't stop it by ending `Crest-launcher.exe` alone. The build's compilers would keep running: on Linux they
are in a process group of their own, and on Windows only a kill of the whole process tree reaches them. Closing stdin, or starting
prepare with no stdin, does not cancel it.

stderr is not part of the contract: it may carry diagnostics. Read it and discard it (or log it), so a full pipe never blocks the run.

Without `--json` the output is RecompLauncher's format:

- `progress <0..1> <text>` lines;
- the log lines as they are;
- on failure, the reason as the last line.

## Is it set up? `--status`

    Crest-launcher.exe --status --game=<dump>

This prints one JSON object and exits 0 when the game is ready to play, and 3 when it isn't. It builds, unpacks and downloads
nothing. In the release package it runs `fefw_build.py --check` with the bundled Python, so it takes a moment: call it when the
game's page opens and after an update or a change of mods, and keep the answer in between.

```json
{
  "format": 1,
  "version": "0.4.0",
  "state": "ready",
  "message": "Ready to play",
  "steps": [{ "id": "build", "title": "Recompile the game code from your dump", "state": "done" }],
  "paths": {
    "install": "C:/Games/Crest", "exe": "C:/Games/Crest/Crest.exe",
    "config": "C:/Games/Crest/Crest.ini", "controls": "C:/Games/Crest/controls.ini",
    "mods": "C:/Games/Crest/mods", "saves": "C:/Games/Crest/save",
    "log": "C:/Games/Crest/Crest.log", "setup_log": "C:/Games/Crest/setup.log"
  }
}
```

The `state` values:

- `ready`: start `paths.exe`.
- `setup`: run `--prepare` (again). `message` says why, for example after an update: "Set up is needed: Recompile the game code
  from your dump (this release changes ...)."
- `no_game`: the game files given are missing or unusable. Ask for them again.

"Ready" means what Crest-launcher's own Play checks:

- `Crest.exe` and its finished build record (`build/done.json`) match this release, its build tools, the installed mods' code
  patches and this processor (the same check as `tools/build/fefw_build.py --check`);
- the shaders were translated by this release's translator;
- `Crest.ini` points at the game files given.

A `.nup` counts as set up only once `--prepare` has unpacked it. `version` is the release's version. All paths are absolute, with
forward slashes. A host should refuse a `format` it doesn't know.

## Settings: `--describe-settings`

    Crest-launcher.exe --describe-settings

This prints one JSON document that describes every setting the Settings page offers for the game's two files:

- `Crest.ini`: picture, frame rate and input settings;
- `controls.ini`: language, window and sound settings.

The launcher's own options are left out. The document is built from the Settings page's own schema
(`launcher/src/settings-schema.js`, by `launcher/scripts/gen-host-settings.mjs` on every `npm run build`) and compiled into the
exe, so it always matches the release.

```json
{
  "format": 1,
  "languages": ["en", "zh"],
  "files": { "game": { "name": "Crest.ini" }, "controls": { "name": "controls.ini", "created_by_game": true } },
  "sections": [
    { "id": "picture", "title": {...}, "tab": {...}, "file": "game", "fields": [ ... ] }
  ]
}
```

Texts are objects with `en` and `zh`, plus the launcher's locale `key` when there is one, for a host with its own translations.

### Fields

Every field has an `id`, a `type`, a `label` and usually a `help` text. Each field also has `defaults`: the value of each of its keys
when the file doesn't have it. Keys are written `section.key`: `fefw.output` is `output` under `[fefw]`.

| `type` | Shown as | Reading and writing |
|---|---|---|
| `select` | A list of `options`. An option may carry a `group` heading. | Each option has a `set` with every key it writes. The selected option is the first whose `set` matches the file (missing keys take `defaults`). Compare case-insensitively, numbers as numbers (`0.50` is `0.5`), and `1`, `true`, `yes` and `on` as the same (the frame rate's and the preset's switches). For the frame rate, 120 wins when both `fps60` and `fps120` are on. When none matches, show the file's value as it is, or "Custom". Single-key selects also have `key`, and `value` on each option. `stored: false` (the graphics preset) has no key of its own: it shows which option its fields hold. |
| `toggle` | On or off, labelled `on_label` and `off_label`. | `key` holds `on` or `off` (`1` and `0` unless the field says other words). With its own `off` word (such as `off` for Ultrawide), it reads as off for that word, `0`, `false` or `no`, and as on for anything else. With `1` and `0`, it reads as on only for `1`, `true`, `yes` or `on`. |
| `size` | Width x height. | `keys` (width, height); integers from `min` to `max`. |
| `autonum` | An Auto switch (`auto_label`) and a number with a `unit`. | `key` holds `auto`, or an integer from `min` to `max`. Offer `number_default` when Auto is turned off. |
| `range` | A slider in percent (`unit`). | `key` holds a fraction from `min` to `max` (`1.0` is 100%), written with two decimals. |
| `number` | A whole number. | `key`, an integer from `min` to `max`. |
| `path` | A folder. Empty means the default. | `key`; write forward slashes. |
| `text` | Free text. | `key`. |

Rules a host follows:

- **Linux native runner:** fields with `hidden_with_native_runner` (the upscaling tier, the Windows upscaler files and frame generation) are hidden when
  the player runs the native Linux build. `native_runner_options` then limits the upscaler's options.
- **Shared key:** `render_ratio` and `sr_tier` are one key shown two ways, so they always agree.
- **How to edit the files:** change only the keys you write, line by line, and keep comments, order and unknown keys. Crest-launcher
  uses `launcher/src-tauri/src/ini.rs` for this. Never edit the paths Set up owns (`[fs] exefs`, `main`, `romfs`, `mods`,
  `[aoc] dir`, `[nvn] shader_cache`, `bc7_cache`).
- **controls.ini:** the game writes it with its factory bindings at its first start. Until then (`created_by_game`), show its fields
  as unavailable rather than creating the file.
- **When changes apply:** at the next start of the game. Don't write either file while the game runs.

Every key, including those no page shows, is described in `runtime/docs/CONFIG.md`.

## Play

Start `paths.exe` (from `--status`) with the install folder as its working directory: `Crest.exe` reads `Crest.ini` from there.
Nothing has to be written first, because `--prepare` already wrote Crest.ini's paths, relative to the folder so it can move.

- **Upscaler files:** set `NXRT_LAUNCHER_DIR` to the folder with `upscalers/` in it (the install folder). The game also finds them
  next to itself, so this is optional for the release package.
- **On Linux:** `Crest.exe` runs through Proton or Wine like any Windows game. The native build (`Crest`, built only when Crest's
  own launcher is set to its Native runner) is started directly.
- **Exit codes:**
  - 0: the game was closed normally.
  - Anything else: it crashed. Look for fresh report files in the install folder: `Crest_crash.txt`, `Crest_freeze.txt` and
    `Crest_fatal.txt` (its first line is a heading, the rest the explanation for the player).
  - Code 4 with a fresh `Crest_fatal.txt` that starts with "fefw cannot start on this processor": the build doesn't fit this
    processor, so run `--prepare` again.
- **Optional pipeline build:** `Crest.exe --build-pipelines --status pipeline_build.txt --log pipeline_build.log` builds the
  pipelines the player's earlier sessions recorded, with no game running (exit 0, 1 on an error, 5 when stopped by creating
  `pipeline_build.txt.stop`). Crest-launcher runs it before Play only when its "Build pipelines before play" box is ticked (off by
  default).

## Mods, saves and logs

- **Mods:** `paths.mods` holds one folder per mod, with `romfs/` and `exefs/` in it.
  - A name that starts with `-` or `_` is off. A mod's own `mod.ini` (`romfs = on|off`, `exefs = on|off`) switches its parts.
  - When two mods have the same file, `[fs] mod_priority` in Crest.ini decides which one wins.
  - A mod with code patches or hook sites needs Set up again. `--status` then says `setup`.
  - Don't change mods while the game or Set up runs.
- **Saves and logs:** `paths.saves` and `paths.log` come from `[fs] save_dir` and `[log] path` in Crest.ini (`save` and `Crest.log`
  by default).

## Updates

A new release is a new package. Download the asset for the platform and check it against the SHA-256 digest GitHub lists. Then put
it in place the way Crest-launcher's own updater does (`launcher/src-tauri/src/update.rs` `install`):

- Every file of the new package replaces the old one.
- Inside the package's own folders (such as `tools/`), files the new package no longer has are removed.
- `locales/` is the exception: a table already there is kept, because it may be the player's own translation.
- Everything else in the folder is the player's and stays as it is: `Crest.exe` (or `Crest`), `Crest.ini`, `controls.ini`,
  `save/`, `shader_cache/`, `build/`, `mods/`, `nup_dump/` and the logs.

Afterwards `--status` says whether the new release needs `--prepare`. When it does, prepare reuses what the release did not change
(the unpacked `.nup`, the build's object cache, translated shaders the translator did not change).

## Steam

Crest-launcher's Add to Steam (Linux only) adds a shortcut to its own install. A host that adds Steam shortcuts makes its own,
pointing at itself or at `Crest.exe` with the install folder as the start folder.

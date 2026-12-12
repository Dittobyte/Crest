# Crest

The launcher of Crest. The updater and the release scripts look for the file and package names
(`Crest-launcher.exe`, `Crest-<version>-win64.zip`).

Tauri 2 launcher for this repository's `Crest.exe`. It ships no game files and never writes to your dump. It works on a checkout of
the repository: it finds the checkout from its own location (or Settings, Repository folder), checks your dump, runs the repository's
own setup steps on your PC (see docs/BUILDING.md), writes `Crest.ini` in a run folder (`work/play` by default) and starts the game.

- Build: `npm install`, then `npm run tauri build -- --no-bundle`; the exe is `src-tauri/target/release/Crest-launcher.exe`.
- Development: `npm run tauri dev`; `cargo test` in `src-tauri` runs the unit tests.
- On Linux, file and folder dialogs use the desktop's XDG Desktop Portal backend. If the portal is unavailable, the launcher
  falls back to `zenity` when installed.
- Setup state is read from what exists on disk (the copied ExeFS, the lifted libraries, `Crest.exe`, the shader cache and its
  `work/shaders/setup.json`), so a paused setup continues where it stopped. The full log is `work/setup.log`.
- The look follows the game's own menus (a title list, framed panels with tabs, a help box, key help), redrawn from scratch in
  `src/theme.css`, `src/layout.css` and `src/components.css`; `src/menu.js` adds the cursor and keyboard / controller navigation
  (arrows or the D-pad to move, left / right to change a value, Enter / A to confirm, Esc / B to go back, Q and E or L and R for tabs).
- Settings, Launcher, "Use the game's assets for the launcher" (`game_art` in launcher.json, read when the launcher starts): the
  title light, the windows and the buttons are then drawn with the game's own menu art. `read_game_layout` (main.rs) hands the page a
  layout archive from the dump's `romfs/Layout` (`Title.arc`, `CommonMenu.arc`, `Common.arc`, `Textures/Common.arc`), `src/gameart.js`
  reads the textures (SARC, BNTX, BC1 / BC3) and sets them as CSS variables: the title light, windows, buttons, the Settings rows
  and value boxes, the arrows and the cursor. Nothing is copied or cached, and any part that cannot be read keeps the drawn look.
- Saves (Play page, `src-tauri/src/saves.rs`): before Play the launcher copies the game's save folder (`[fs] save_dir`) into
  `save-backups/` of the run folder when a copy is due (the first time, a new launcher version, Set up built the game again, a day
  passed) and keeps the newest 5 of those; Settings, Launcher, "Back up saves before Play" (`no_save_backups` in launcher.json) turns
  that off. Back up now, Restore and Import (the saves of another install) are on the Play page; Restore and Import first copy the
  current saves, and replace the save folder as a whole.
- Code mods (Mods page): after a run the page shows what each code mod's DLL did, from the game's `Crest_mods.json`
  (`[fs] mod_status`): started, could not be loaded and why, declined, or hooks this build lacks.
- The icon is drawn by `icon/make_icon.py` (no outside artwork, needs Pillow); it writes every size the build uses and the game's
  `fefw.ico`.

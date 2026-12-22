# Achievements

Part of the [configuration reference](../CONFIG.md), which has the lookup order, the ini and environment variable rules, and what the Kind column means. A key keeps its ini section whatever topic it is listed under.

RecompLauncher's achievements are a separate system with their own switch, `[fefw] achievements` ([game-options.md](game-options.md)). These settings are read at start. Achievement checks default to on as an exception to the off-by-default rule. With usable rules, the default interval costs a few hundred guest reads per second.

| Section | Key | Kind | Default | Environment variable | Read by | Meaning |
|---|---|---|---|---|---|---|
| `achievements` | `enable` | Setting | `1` | `NXRT_ACHIEVEMENTS_ENABLE` | `src/achievements/achievements.cpp` | `0` disables achievement checks, storage, notices and service requests. |
| `achievements` | `share` | Setting | `1` | `NXRT_ACHIEVEMENTS_SHARE` | `src/achievements/achievements.cpp` | Report earned IDs to the configured service after the one-time on-screen notice. `0` keeps progress local and still permits rule downloads. |
| `achievements` | `service` | Setting | empty | `NXRT_ACHIEVEMENTS_SERVICE` | `src/achievements/achievements.cpp` | Base URL for automatic rule downloads and shared counts. Empty disables service requests. Use HTTPS, or HTTP to `127.0.0.1:<port>` or `localhost:<port>` for local tests. |
| `achievements` | `messages` | Setting | `1` | `NXRT_ACHIEVEMENTS_MESSAGES` | `src/achievements/achievements.cpp` | Show unlock and save progress notices in the overlay. The one-time sharing notice is controlled by sharing. |
| `achievements` | `sound` | Setting | `1` | `NXRT_ACHIEVEMENTS_SOUND` | `src/achievements/achievements.cpp`, `src/achievements/chime.cpp`, `src/services/audio_ui.cpp` | Unlock and save messages play the Opus sound named by the rules from RomFS, with a synthesized chime as the fallback. The game audio is ducked during playback. `0`: messages without sound. Needs `messages = 1`. |
| `achievements` | `rules` | Setting | empty | `NXRT_ACHIEVEMENTS_RULES` | `src/achievements/achievements.cpp` | A `crest-achievement-rules/2` or `/1` JSON file, relative to the run folder unless absolute. Empty: `data/achievements.json`, else `achievements/achievements.json` (with a `service` the other way round). |
| `achievements` | `interval_ms` | Setting | `1000` | `NXRT_ACHIEVEMENTS_INTERVAL_MS` | `src/achievements/achievements.cpp` | Minimum time between rule checks, in milliseconds (at least 1). Checks happen on game presents. |
| `achievements` | `settle_ms` | Setting | `10000` | `NXRT_ACHIEVEMENTS_SETTLE_MS` | `src/achievements/achievements.cpp` | For this many milliseconds after start or a save read, new matches are reported as already earned. `0` disables the window. |

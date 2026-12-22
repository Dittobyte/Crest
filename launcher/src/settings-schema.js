/*
 * Settings schema. Every key is described in runtime/docs/CONFIG.md.
 *   file: "game" (Crest.ini), "controls" (controls.ini, written by the game on its first start) or "config" (the launcher's own options);
 *   a field may give its own `file`, which wins over its section's
 * Types: select, toggle, size, autonum, range (0 to `max`, default 1, shown as a percentage), path, text, number, language. A toggle with `on` / `off` writes those words
 * instead of 1 / 0 (`off`, 0, false or no read as off, anything else as on).
 * Text is a key into src/locales: `label` and `hint` are always translated, and an option name that contains a dot is a key
 * too (a plain name such as "720p" or "DLAA" is shown as it is).
 * `linuxOnly`: shown only in the Linux launcher. WINDOWS_PICTURE: hidden when the native Linux runner plays the game, which then
 * offers only NATIVE_UPSCALERS.
 *
 * Pure data, no DOM and no Tauri: the Settings page draws it, and scripts/gen-host-settings.mjs turns the game's sections into
 * src-tauri/host-settings.json, what `Crest-launcher.exe --describe-settings` prints for a launcher that hosts Crest (docs/HOSTING.md).
 */
export const WINDOWS_PICTURE = new Set(['sr_tier', 'fsr_dll', 'dlss_dll', 'xess_dll', 'frame_gen']);
export const NATIVE_UPSCALERS = ['taau', 'bilinear'];

export const SECTIONS = [
  {
    title: 'settings.sec.picture', tab: 'settings.tab.picture', icon: 'monitor', file: 'game',
    fields: [
      // Low / Handheld / Medium / High / Ultra: render scale, shadow map size, quality and the four detail keys together (PRESETS below). Not a key of its
      // own: it shows the preset those seven hold, Custom when they hold anything else, as the F1 menu and Recomp Options do (games/Crest/Crest_presets.h).
      { id: 'preset', type: 'preset', label: 'settings.preset.label', hint: 'settings.preset.hint' },
      // grouped by shape ('--' starts a group): an ultrawide monitor needs a 21:9 or 32:9 size here, not a wide window
      { id: 'output', type: 'select', label: 'settings.output.label', sec: 'fefw', key: 'output', def: 'console', note: 'output',
        options: [['screen', 'settings.output.screen'], ['--', 'settings.output.group169'], ['720p', '1280 x 720'], ['1080p', '1920 x 1080'], ['1440p', '2560 x 1440'], ['2160p', '3840 x 2160 (4K)'],
          ['--', 'settings.output.group219'], ['2560x1080', '2560 x 1080'], ['3440x1440', '3440 x 1440'], ['3840x1600', '3840 x 1600'],
          ['5120x2160', 'settings.output.uw5120x2160'],
          ['--', 'settings.output.group329'], ['3840x1080', '3840 x 1080'], ['5120x1440', 'settings.output.uw5120'],
          ['--', 'settings.output.groupOther'], ['console', 'settings.output.console'], ['window', 'settings.output.window']],
        hint: 'settings.output.hint' },
      { id: 'ultrawide', type: 'toggle', label: 'settings.ultrawide.label', sec: 'fefw', key: 'ultrawide', def: 'auto', on: 'auto', off: 'off',
        onLabel: 'settings.ultrawide.auto', offLabel: 'settings.ultrawide.off', hint: 'settings.ultrawide.hint', note: 'ultrawide' },
      { id: 'render_ratio', type: 'select', label: 'settings.renderRatio.label', sec: 'fefw', key: 'render_ratio', def: '0',
        options: [['0', 'settings.renderRatio.game'], ['0.5', '50%'], ['0.67', '67%'], ['0.75', '75%'], ['0.98', '98%'], ['1.0', 'settings.renderRatio.full'],
          ['handheld', 'settings.renderRatio.handheld']],
        hint: 'settings.renderRatio.hint' },
      { id: 'sr_tier', type: 'select', label: 'settings.srTier.label', sec: 'fefw', key: 'render_ratio', def: '0',
        options: [['0', 'settings.srTier.game'], ['0.33', 'settings.srTier.ultraPerformance'], ['0.5', 'settings.srTier.performance'],
          ['0.59', 'settings.srTier.balanced'], ['0.67', 'settings.srTier.quality'], ['0.75', 'settings.srTier.ultraQuality'],
          ['0.85', 'settings.srTier.highQuality'], ['0.98', 'settings.srTier.nearNative'], ['1.0', 'settings.srTier.dlaa'],
          ['handheld', 'settings.renderRatio.handheld']],
        hint: 'settings.srTier.hint' },
      { id: 'quality', type: 'select', label: 'settings.quality.label', sec: 'fefw', key: 'quality', def: 'console',
        options: [['console', 'settings.quality.console'], ['docked', 'settings.quality.docked'], ['handheld', 'settings.quality.handheld']] },
      { id: 'shadow_size', type: 'select', label: 'settings.shadowSize.label', sec: 'fefw', key: 'shadow_size', def: '0',
        options: [['0', 'settings.shadowSize.game'], ['1024', '1024'], ['1536', '1536'], ['2048', '2048'], ['3072', '3072'], ['4096', '4096'],
          ['6144', '6144'], ['8192', '8192']] },
      // the game's own graphics data, edited as it loads (games/Crest/Crest_detail.cpp): applies at the next start
      { id: 'reflections', type: 'select', label: 'settings.reflections.label', sec: 'fefw', key: 'reflections', def: 'full',
        options: [['full', 'settings.detail.full'], ['reduced', 'settings.reflections.reduced'], ['off', 'settings.detail.off']], hint: 'settings.reflections.hint' },
      { id: 'ambient_occlusion', type: 'select', label: 'settings.ao.label', sec: 'fefw', key: 'ambient_occlusion', def: '1',
        options: [['1', 'settings.detail.on'], ['0', 'settings.detail.off']], hint: 'settings.ao.hint' },
      { id: 'crowd_detail', type: 'select', label: 'settings.crowdDetail.label', sec: 'fefw', key: 'crowd_detail', def: 'full',
        options: [['full', 'settings.detail.full'], ['reduced', 'settings.detail.reduced']], hint: 'settings.crowdDetail.hint' },
      { id: 'scenery_detail', type: 'select', label: 'settings.sceneryDetail.label', sec: 'fefw', key: 'scenery_detail', def: 'full',
        options: [['full', 'settings.detail.full'], ['reduced', 'settings.detail.reduced']], hint: 'settings.sceneryDetail.hint' },
      { id: 'upscaler', type: 'select', label: 'settings.upscaler.label', sec: 'dlss', key: 'upscaler', def: 'taau',
        options: [['taau', 'settings.upscaler.taau'], ['dlss', 'settings.upscaler.dlss'], ['fsr3', 'settings.upscaler.fsr3'],
          ['xess', 'settings.upscaler.xess'], ['bilinear', 'settings.upscaler.bilinear'], ['auto', 'settings.upscaler.auto']],
        hint: 'settings.upscaler.hint' },
      { id: 'fsr_dll', type: 'path', label: 'settings.fsrDll.label', sec: 'upscale', key: 'fsr_dll', def: '', placeholder: 'settings.fsrDll.placeholder', status: 'fsr',
        hint: 'settings.fsrDll.hint' },
      { id: 'dlss_dll', type: 'path', label: 'settings.dlssDll.label', sec: 'upscale', key: 'dlss_dll', def: '', placeholder: 'settings.dlssDll.placeholder', status: 'dlss',
        hint: 'settings.dlssDll.hint' },
      { id: 'xess_dll', type: 'path', label: 'settings.xessDll.label', sec: 'upscale', key: 'xess_dll', def: '', placeholder: 'settings.xessDll.placeholder', status: 'xess',
        hint: 'settings.xessDll.hint' },
      { id: 'texture_detail', type: 'select', label: 'settings.textureDetail.label', sec: 'gfx', key: 'texture_detail', def: 'auto',
        options: [['auto', 'settings.textureDetail.auto'], ['full', 'settings.textureDetail.full'], ['half', 'settings.textureDetail.half']],
        hint: 'settings.textureDetail.hint' },
      // [display] anisotropy of controls.ini (runtime/src/gfx/nvn/nvn_gpu_texture.cpp tuned_sampler): a minimum on every filtered texture; the
      // F1 menu and Recomp Options change it while the game runs
      { id: 'anisotropy', type: 'select', file: 'controls', label: 'settings.anisotropy.label', sec: 'display', key: 'anisotropy', def: '0',
        options: [['0', 'settings.anisotropy.game'], ['2', '2x'], ['4', '4x'], ['8', '8x'], ['16', '16x']], hint: 'settings.anisotropy.hint' },
      // [gfx] astc_bc (runtime/src/gfx/nvn/nvn_texdata.h): opaque ASTC textures as BC1, half the video memory of BC7
      { id: 'astc_bc', type: 'select', label: 'settings.astcBc.label', sec: 'gfx', key: 'astc_bc', def: 'auto',
        options: [['auto', 'settings.astcBc.auto'], ['off', 'settings.astcBc.off'], ['bc1', 'settings.astcBc.bc1']],
        hint: 'settings.astcBc.hint' },
    ],
  },
  {
    // [tweaks] language of controls.ini (runtime/docs/CONFIG.md). The names are the ones the runtime reads (services/common.cpp); the list is
    // the languages the game ships (games/Crest/Crest_data.cpp). A [system] language in Crest.ini wins over this.
    title: 'settings.sec.language', tab: 'settings.tab.language', icon: 'languages', file: 'controls',
    fields: [
      { id: 'language', type: 'select', label: 'settings.gameLang.label', sec: 'tweaks', key: 'language', def: 'auto',
        options: [
          ['auto', 'settings.gameLang.auto'],
          ['AmericanEnglish', 'settings.gameLang.americanEnglish'], ['BritishEnglish', 'settings.gameLang.britishEnglish'],
          ['Japanese', 'settings.gameLang.japanese'], ['French', 'settings.gameLang.french'],
          ['CanadianFrench', 'settings.gameLang.canadianFrench'], ['German', 'settings.gameLang.german'],
          ['Italian', 'settings.gameLang.italian'], ['Spanish', 'settings.gameLang.spanish'],
          ['LatinAmericanSpanish', 'settings.gameLang.latinSpanish'], ['Korean', 'settings.gameLang.korean'],
          ['SimplifiedChinese', 'settings.gameLang.simplifiedChinese'], ['TraditionalChinese', 'settings.gameLang.traditionalChinese'],
        ],
        hint: 'settings.gameLang.hint' },
    ],
  },
  {
    title: 'settings.sec.frameRate', tab: 'settings.tab.frameRate', icon: 'gauge', file: 'game',
    fields: [
      // one choice over the game's two switches ([fefw] fps60 and fps120; 120 wins when both are on), as in the game's Recomp Options
      { id: 'fps_target', type: 'rate', label: 'settings.fpsTarget.label', sec: 'fefw', keys: ['fps60', 'fps120'],
        options: [['30', 'settings.fpsTarget.30'], ['60', 'settings.fpsTarget.60'], ['120', 'settings.fpsTarget.120']],
        hint: 'settings.fpsTarget.hint' },
      { id: 'smooth_step', type: 'toggle', label: 'settings.smoothStep.label', sec: 'fefw', key: 'smooth_step', def: '0', hint: 'settings.smoothStep.hint' },
      { id: 'frame_gen', type: 'select', label: 'settings.frameGen.label', sec: 'dlss', key: 'frame_gen', def: '0',
        options: [['0', 'settings.frameGen.off'], ['dlss', 'settings.frameGen.dlss'], ['fsr3', 'settings.frameGen.fsr3']],
        hint: 'settings.frameGen.hint' },
    ],
  },
  {
    title: 'settings.sec.window', tab: 'settings.tab.window', icon: 'monitor', file: 'controls',
    fields: [
      { id: 'window_mode', type: 'select', label: 'settings.windowMode.label', sec: 'display', key: 'window_mode', def: 'windowed',
        options: [['windowed', 'settings.windowMode.windowed'], ['borderless', 'settings.windowMode.borderless'], ['exclusive', 'settings.windowMode.exclusive']],
        hint: 'settings.windowMode.hint' },
      { id: 'size', type: 'size', label: 'settings.windowSize.label', sec: 'display', keys: ['width', 'height'], def: ['1280', '720'] },
      { id: 'fps_limit', type: 'autonum', label: 'settings.fpsLimit.label', sec: 'display', key: 'fps_limit', def: 'auto',
        min: 0, max: 1000, numDefault: 60, unit: 'settings.fpsLimit.unit', autoLabel: 'settings.fpsLimit.auto', hint: 'settings.fpsLimit.hint' },
      { id: 'vsync', type: 'toggle', label: 'settings.vsync.label', sec: 'display', key: 'vsync', def: '1' },
    ],
  },
  {
    title: 'settings.sec.sound', tab: 'settings.tab.sound', icon: 'volume-2', file: 'controls',
    fields: [
      { id: 'volume', type: 'range', label: 'settings.volume.label', sec: 'audio', key: 'volume', def: '1.0', max: 2, unit: 'settings.volume.unit' },
      { id: 'mute_unfocused', type: 'toggle', label: 'settings.muteUnfocused.label', sec: 'audio', key: 'mute_unfocused', def: '0' },
      // [audio] channels of controls.ini: the game's mix, stereo or 5.1 (runtime/gfx/play/play.cpp maps it to the audio services at start).
      { id: 'audio_channels', type: 'select', label: 'settings.audioChannels.label', sec: 'audio', key: 'channels', def: '2',
        options: [['2', 'settings.audioChannels.stereo'], ['6', 'settings.audioChannels.surround']],
        hint: 'settings.audioChannels.hint' },
      { id: 'prompt_style', type: 'select', label: 'settings.promptStyle.label', sec: 'prompts', key: 'style', def: 'auto',
        options: [['auto', 'settings.promptStyle.auto'], ['switch', 'settings.promptStyle.switch'], ['xbox', 'settings.promptStyle.xbox'],
          ['playstation', 'settings.promptStyle.playstation'], ['keyboard', 'settings.promptStyle.keyboard']],
        hint: 'settings.promptStyle.hint' },
      // [pad] label_abxy: which physical button the Switch's A is mapped from. The button prompts follow it (runtime/gfx/play/prompt_resolve.cpp).
      { id: 'face_buttons', type: 'select', label: 'settings.faceButtons.label', sec: 'pad', key: 'label_abxy', def: '1',
        options: [['1', 'settings.faceButtons.label_'], ['0', 'settings.faceButtons.position']],
        hint: 'settings.faceButtons.hint' },
      // [pad] haptic: how the game's HD Rumble value reaches the pad (runtime/gfx/haptic.cpp). The launcher only writes the
      // setting; the game reads it when it starts, so a change lands on the next run.
      { id: 'haptic', type: 'select', label: 'settings.haptic.label', sec: 'pad', key: 'haptic', def: 'auto',
        options: [['auto', 'settings.haptic.auto'], ['off', 'settings.haptic.off'], ['rumble', 'settings.haptic.rumble'],
          ['dualsense', 'settings.haptic.dualsense']],
        hint: 'settings.haptic.hint' },
      // [pad] haptic_strength: 0..100 percent for the haptic backends, or -1 to keep using the rumble strength above.
      { id: 'haptic_strength', type: 'number', label: 'settings.hapticStrength.label', sec: 'pad', key: 'haptic_strength',
        def: '-1', min: -1, max: 100, hint: 'settings.hapticStrength.hint' },
    ],
  },
  {
    title: 'settings.sec.input', tab: 'settings.tab.input', icon: 'folder', file: 'game',
    fields: [
      { id: 'jc2_mouse', type: 'select', label: 'settings.jc2Mouse.label', sec: 'input', key: 'jc2_mouse', def: 'auto',
        options: [['auto', 'settings.jc2Mouse.auto'], ['on', 'settings.jc2Mouse.on'], ['off', 'settings.jc2Mouse.off']], hint: 'settings.jc2Mouse.hint' },
      { id: 'save_dir', type: 'path', label: 'settings.saveDir.label', sec: 'fs', key: 'save_dir', def: '', placeholder: 'settings.saveDir.placeholder' },
      { id: 'log_level', type: 'select', label: 'settings.logLevel.label', sec: 'log', key: 'level', def: 'info',
        options: [['error', 'settings.logLevel.error'], ['warn', 'settings.logLevel.warn'], ['info', 'settings.logLevel.info'], ['debug', 'settings.logLevel.debug']] },
    ],
  },
  {
    title: 'settings.sec.launcher', tab: 'settings.tab.launcher', icon: 'wrench', file: 'config',
    fields: [
      // The launcher's own interface language: kept in launcher.json, applied at once, no file patching involved.
      { id: 'lang', type: 'language', label: 'settings.lang.label', hint: 'settings.lang.hint' },
      { id: 'repo_dir', type: 'path', label: 'settings.repoDir.label', sec: '', key: 'repo_dir', def: '', placeholder: 'settings.repoDir.placeholder', hint: 'settings.repoDir.hint' },
      { id: 'game_dir', type: 'path', label: 'settings.gameDir.label', sec: '', key: 'game_dir', def: '', placeholder: 'settings.gameDir.placeholder', hint: 'settings.gameDir.hint' },
      { id: 'jobs', type: 'number', label: 'settings.jobs.label', sec: '', key: 'jobs', def: '0', min: 0, max: 256, hint: 'settings.jobs.hint' },
      { id: 'minimize_on_play', type: 'toggle', label: 'settings.minimizeOnPlay.label', sec: '', key: 'minimize_on_play', def: '0' },
      // A copy of the saves in save-backups/ before Play when one is due (launcher/src-tauri/src/saves.rs). On unless unticked (launcher.json no_save_backups).
      { id: 'save_backups', type: 'toggle', label: 'settings.saveBackups.label', sec: '', key: 'save_backups', def: '1', hint: 'settings.saveBackups.hint' },
      // S1: Play first runs Crest.exe --build-pipelines when a build is due (launcher/src-tauri/src/pipelines.rs). Off unless ticked.
      { id: 'build_pipelines', type: 'toggle', label: 'settings.buildPipelines.label', sec: '', key: 'build_pipelines', def: '0', hint: 'settings.buildPipelines.hint' },
      // The launcher drawn with the game's own menu art, read from the dump at start (src/gameart.js). Read once, when the launcher starts.
      { id: 'game_art', type: 'toggle', label: 'settings.gameArt.label', sec: '', key: 'game_art', def: '0', hint: 'settings.gameArt.hint' },
      // The Mods page's Browse tab (pages/mods.js, src-tauri/src/mod_browse.rs): off unless ticked; the featured list is the player's own choice.
      { id: 'mods_browse', type: 'toggle', label: 'settings.modsBrowse.label', sec: '', key: 'mods_browse', def: '0', hint: 'settings.modsBrowse.hint' },
      { id: 'mods_registry', type: 'text', label: 'settings.modsRegistry.label', sec: '', key: 'mods_registry', def: '', placeholder: 'settings.modsRegistry.placeholder', hint: 'settings.modsRegistry.hint' },
      { id: 'runner', type: 'runner', linuxOnly: true, label: 'settings.runner.label', sec: '', key: 'runner', def: '', placeholder: 'settings.runner.placeholder', hint: 'settings.runner.hint' },
    ],
  },
];

// The graphics presets: the same table as runtime/games/Crest/Crest_presets.h (and runtime/docs/CONFIG.md). A preset sets
// these fields of the Picture tab; render_ratio and sr_tier are one key shown twice, so both move.
const DETAIL_FULL = { reflections: 'full', ambient_occlusion: '1', crowd_detail: 'full', scenery_detail: 'full' };
export const PRESETS = [
  ['low', 'settings.preset.low', { render_ratio: '0.5', shadow_size: '1024', quality: 'handheld',
    reflections: 'reduced', ambient_occlusion: '0', crowd_detail: 'reduced', scenery_detail: 'reduced' }],
  // render_ratio = handheld: 540 lines, at least half the output (handheld_render_ratio in Crest_presets.h)
  ['handheld', 'settings.preset.handheld', { render_ratio: 'handheld', shadow_size: '0', quality: 'handheld',
    reflections: 'reduced', ambient_occlusion: '0', crowd_detail: 'full', scenery_detail: 'reduced' }],
  ['medium', 'settings.preset.medium', { render_ratio: '0', shadow_size: '0', quality: 'console', ...DETAIL_FULL }],
  ['high', 'settings.preset.high', { render_ratio: '0.67', shadow_size: '2048', quality: 'docked', ...DETAIL_FULL }],
  ['ultra', 'settings.preset.ultra', { render_ratio: '1.0', shadow_size: '2048', quality: 'docked', ...DETAIL_FULL }],
];
export const DETAIL_KEYS = ['reflections', 'crowd_detail', 'scenery_detail'];

// SPDX-License-Identifier: GPL-3.0-or-later
// Writes src-tauri/host-settings.json from the Settings page's own schema (src/settings-schema.js) and the built-in languages
// (src/locales), so a launcher that hosts Crest offers the same settings, defaults and texts as this launcher's Settings page.
// `Crest-launcher.exe --describe-settings` prints the file (src-tauri/src/host_settings.rs); the format is in docs/HOSTING.md.
// Only the game's files (Crest.ini, controls.ini) are described: this launcher's own options are not a host's business.
//
//   node scripts/gen-host-settings.mjs          write it (npm run build does, before Vite)
//   node scripts/gen-host-settings.mjs --check  exit 1 when the file differs from what the schema gives
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { SECTIONS, PRESETS, WINDOWS_PICTURE, NATIVE_UPSCALERS } from '../src/settings-schema.js';
import { en } from '../src/locales/en.js';
import { zh } from '../src/locales/zh.js';

const OUT = fileURLToPath(new URL('../src-tauri/host-settings.json', import.meta.url));
const FORMAT = 1;
const FILES = {
  game: { name: 'Crest.ini' },
  // the game writes it with its factory bindings at its first start; until then its settings cannot be written
  controls: { name: 'controls.ini', created_by_game: true },
};

/** A text in every built-in language. A dotted name is a locale key (it must exist in English); anything else is shown as written. */
function text(name) {
  if (name === undefined || name === null || name === '') return undefined;
  if (!String(name).includes('.')) return { en: String(name), zh: String(name) };
  const english = en.strings[name];
  if (english === undefined) throw new Error(`settings-schema.js names ${name}, which src/locales/en.js does not have`);
  return { key: name, en: english, zh: zh.strings[name] ?? english };
}

const k = (sec, key) => `${sec}.${key}`;

/** A select's options; '--' rows start a group, carried on the options under it. */
function options(f, setOf) {
  const out = [];
  let group;
  for (const [value, label] of f.options) {
    if (value === '--') {
      group = text(label);
      continue;
    }
    out.push({ value, label: text(label), ...(group ? { group } : {}), set: setOf(value) });
  }
  return out;
}

function field(f, all) {
  const base = { id: f.id, label: text(f.label), help: text(f.hint) };
  if (WINDOWS_PICTURE.has(f.id)) base.hidden_with_native_runner = true;
  switch (f.type) {
    case 'select':
      return {
        ...base, type: 'select', key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def },
        options: options(f, (v) => ({ [k(f.sec, f.key)]: v })),
        ...(f.id === 'upscaler' ? { native_runner_options: NATIVE_UPSCALERS } : {}),
      };
    case 'rate': {
      // one choice over [fefw] fps60 and fps120 (120 wins when both are on); a choice also turns off fps240, the F1 menu's test rate
      const [k60, k120, k240] = [k(f.sec, f.keys[0]), k(f.sec, f.keys[1]), k(f.sec, 'fps240')];
      return {
        ...base, type: 'select', defaults: { [k60]: '0', [k120]: '0', [k240]: '0' },
        options: options(f, (v) => ({ [k60]: v === '60' ? '1' : '0', [k120]: v === '120' ? '1' : '0', [k240]: '0' })),
      };
    }
    case 'preset': {
      // not a key of its own: each preset sets these fields together; the one whose values the file holds is shown, else none (Custom)
      const byId = Object.fromEntries(all.map((x) => [x.id, x]));
      const keyOf = (id) => k(byId[id].sec, byId[id].key);
      const ids = Object.keys(PRESETS[0][2]);
      return {
        ...base, type: 'select', stored: false, defaults: Object.fromEntries(ids.map((id) => [keyOf(id), byId[id].def])),
        options: PRESETS.map(([value, label, set]) => ({ value, label: text(label), set: Object.fromEntries(ids.map((id) => [keyOf(id), set[id]])) })),
      };
    }
    case 'toggle':
      return {
        ...base, type: 'toggle', key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def }, on: f.on ?? '1', off: f.off ?? '0',
        on_label: text(f.onLabel ?? 'common.on'), off_label: text(f.offLabel ?? 'common.off'),
      };
    case 'size':
      return {
        ...base, type: 'size', keys: f.keys.map((x) => k(f.sec, x)), defaults: { [k(f.sec, f.keys[0])]: f.def[0], [k(f.sec, f.keys[1])]: f.def[1] },
        min: 320, max: 16384,
      };
    case 'autonum':
      return {
        ...base, type: 'autonum', key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def }, auto: 'auto', min: f.min, max: f.max,
        number_default: f.numDefault, auto_label: text(f.autoLabel), unit: text(f.unit),
      };
    case 'range':
      return { ...base, type: 'range', key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def }, min: 0, max: f.max ?? 1, unit: text(f.unit ?? '%') };
    case 'number':
      return { ...base, type: 'number', key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def }, min: f.min, max: f.max };
    case 'path':
    case 'text':
      return { ...base, type: f.type, key: k(f.sec, f.key), defaults: { [k(f.sec, f.key)]: f.def }, placeholder: text(f.placeholder) };
    default:
      throw new Error(`settings-schema.js field ${f.id} has type ${f.type}, which gen-host-settings.mjs does not describe`);
  }
}

function describe() {
  const game = SECTIONS.filter((s) => s.file !== 'config');
  const all = game.flatMap((s) => s.fields);
  return {
    format: FORMAT,
    generated_by: 'launcher/scripts/gen-host-settings.mjs from launcher/src/settings-schema.js',
    languages: ['en', 'zh'],
    files: FILES,
    sections: game.map((s) => ({
      id: s.title.replace(/^settings\.sec\./, ''),
      title: text(s.title),
      tab: text(s.tab),
      file: s.file,
      fields: s.fields.filter((f) => !f.linuxOnly).map((f) => field(f, all)),
    })),
  };
}

const want = `${JSON.stringify(describe(), null, 2)}\n`;
if (process.argv.includes('--check')) {
  let have = '';
  try {
    have = readFileSync(OUT, 'utf8').replace(/\r\n/g, '\n');
  } catch {
    // missing: stale
  }
  if (have !== want) {
    console.error('src-tauri/host-settings.json is stale: run node scripts/gen-host-settings.mjs');
    process.exit(1);
  }
} else {
  writeFileSync(OUT, want);
}

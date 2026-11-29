import { api, esc, icon, refreshIcons, toast, errText } from '../util.js';
import { t } from '../i18n.js';

/*
 * Mods: the installed mods as the game finds them (mods.rs), in the order the game uses them, with their parts, their RomFS clashes,
 * and what a player can change: a part on or off (the mod's mod.ini, as the game's Mods menu writes it), which mod wins (the folders
 * are renamed NN-name, the order Eden uses too), delete, open the folder.
 * Layout and features after metrist38/fefw-recomp #272 (launcher mod manager, GPL-3), in this launcher's look and with the game's rules.
 */

const size = (b) =>
  b >= 1024 ** 3 ? `${(b / 1024 ** 3).toFixed(1)} GB` : b >= 1024 ** 2 ? `${(b / 1024 ** 2).toFixed(1)} MB` : `${Math.max(1, Math.round(b / 1024))} KB`;

export async function render(el, ctx) {
  let snap = null;
  let status = await api('game_status').catch(() => ({ state: 'idle' }));
  let busy = false;
  let error = '';
  let preview = null; // an inspected source waiting for Install (mod_install.rs)
  let setupNeeded = false;

  async function load() {
    try {
      snap = await api('mods_list');
      error = '';
    } catch (e) {
      error = errText(e);
    }
  }

  const running = () => status.state === 'running' || status.state === 'building';
  const locked = () => running() || busy;
  const short = (folder) => {
    const m = snap.mods.find((x) => x.folder === folder);
    return m ? m.name : folder;
  };

  function partsChips(m) {
    const chips = [];
    if (m.off_by_name) chips.push(`<span class="chip warn">${esc(t('mods.offByName'))}</span>`);
    if (m.has_romfs) chips.push(`<span class="chip ${m.romfs_on && !m.off_by_name ? 'ok' : ''}">${icon('layers')}${esc(t('mods.partRomfs'))}</span>`);
    if (m.patches) chips.push(`<span class="chip ${m.exefs_on && !m.off_by_name ? 'ok' : ''}">${icon('file-code')}${esc(t(m.patches === 1 ? 'mods.partPatch' : 'mods.partPatches', { count: m.patches }))}</span>`);
    if (m.dlls) chips.push(`<span class="chip ${m.exefs_on && !m.off_by_name && snap.dll_mods ? 'ok' : 'warn'}">${icon('plug')}${esc(t('mods.partDll'))}</span>`);
    if (m.sites) chips.push(`<span class="chip">${esc(t('mods.partSites'))}</span>`);
    return chips.join('');
  }

  function modCard(m, rank, tops) {
    const top = m.top_level;
    const used = !m.off_by_name && ((m.has_romfs && m.romfs_on) || (m.has_exefs && m.exefs_on));
    const pos = tops.indexOf(m.folder);
    const meta = [m.folder, m.author, m.version ? `v${m.version}` : '', size(m.bytes), m.romfs_files ? t('mods.files', { count: m.romfs_files }) : '']
      .filter(Boolean)
      .map(esc)
      .join(' · ');
    const dis = locked() ? 'disabled' : '';
    return `
      <div class="card mod-card ${used ? '' : 'mod-off'}" data-mod="${esc(m.folder)}">
        <div class="mod-head">
          ${m.thumb ? `<img class="mod-thumb" src="${esc(m.thumb)}" alt="">` : `<div class="mod-thumb none">${icon('package')}</div>`}
          <div class="mod-title">
            <h3>${used ? `<span class="mod-rank">${rank}</span>` : ''}${esc(m.name)}</h3>
            <div class="chips">${partsChips(m)}</div>
            <div class="faint mod-meta">${meta}</div>
            ${m.description ? `<p class="dim mod-desc">${esc(m.description)}</p>` : ''}
          </div>
        </div>
        <div class="row wrap">
          ${m.has_romfs ? `<button class="btn" data-act="romfs" data-help="${esc(t('mods.romfsHint'))}" ${dis}>${icon(m.romfs_on && !m.off_by_name ? 'circle-check' : 'circle')}${esc(t('mods.partRomfs'))}</button>` : ''}
          ${m.has_exefs ? `<button class="btn" data-act="exefs" data-help="${esc(t('mods.exefsHint'))}" ${dis}>${icon(m.exefs_on && !m.off_by_name ? 'circle-check' : 'circle')}${esc(t('mods.partExefs'))}</button>` : ''}
          ${top ? `<button class="btn quiet" data-act="up" data-help="${esc(t('mods.upHint'))}" ${dis || pos <= 0 ? 'disabled' : ''}>${icon('arrow-up')}${esc(t('mods.up'))}</button>
          <button class="btn quiet" data-act="down" data-help="${esc(t('mods.downHint'))}" ${dis || pos < 0 || pos >= tops.length - 1 ? 'disabled' : ''}>${icon('arrow-down')}${esc(t('mods.down'))}</button>` : ''}
          <button class="btn quiet" data-act="open">${icon('folder-open')}${esc(t('mods.open'))}</button>
          <button class="btn quiet" data-act="delete" ${dis}>${icon('trash-2')}${esc(t('mods.delete'))}</button>
        </div>
      </div>`;
  }

  function installCard() {
    if (!preview) return '';
    const rows = preview.candidates
      .map(
        (c, i) => `<div class="field install-pick" data-i="${i}">
          <label class="switch"><input type="checkbox" data-pick="${i}" checked>${esc(t('mods.installThis'))}</label>
          <div class="install-name">
            <input type="text" data-name="${i}" value="${esc(c.name)}" maxlength="100" aria-label="${esc(t('mods.installName'))}">
            <div class="chips">
              ${c.has_romfs ? `<span class="chip">${icon('layers')}${esc(t('mods.partRomfs'))}</span>` : ''}
              ${c.patches ? `<span class="chip">${icon('file-code')}${esc(t(c.patches === 1 ? 'mods.partPatch' : 'mods.partPatches', { count: c.patches }))}</span>` : ''}
              ${c.dlls ? `<span class="chip">${icon('plug')}${esc(t('mods.partDll'))}</span>` : ''}
              <span class="chip">${esc(size(c.bytes))}</span>
              ${c.exists ? `<span class="chip warn">${esc(t('mods.installReplaces'))}</span>` : ''}
            </div>
            ${c.rel ? `<div class="faint mod-meta">${esc(c.rel)}</div>` : ''}
          </div>
        </div>`,
      )
      .join('');
    return `
      <div class="card install-card">
        <h2>${icon('download')}${esc(t('mods.installTitle'))}</h2>
        <div class="path">${esc(preview.source)}</div>
        <p class="dim">${esc(t(preview.candidates.length === 1 ? 'mods.installFoundOne' : 'mods.installFoundMany', { count: preview.candidates.length }))}</p>
        <div class="fields">${rows}</div>
        <div class="field"><label class="name">${esc(t('mods.installWin'))}</label><div class="control"><label class="switch"><input type="checkbox" id="install-win" checked>${esc(t('common.on'))}</label></div></div>
        <div class="row"><button class="btn primary" id="install-go" ${busy ? 'disabled' : ''}>${icon('download')}${esc(t('mods.install'))}</button>
          <button class="btn quiet" id="install-cancel" ${busy ? 'disabled' : ''}>${esc(t('common.cancel'))}</button></div>
      </div>`;
  }

  async function addFrom(kind) {
    const path = await api(kind === 'archive' ? 'mods_pick_archive' : 'mods_pick_folder').catch((e) => (toast(errText(e), 'error'), null));
    if (!path) return;
    busy = true;
    draw();
    try {
      preview = await api('mods_inspect', { path });
    } catch (e) {
      toast(errText(e), 'error');
    }
    busy = false;
    draw();
  }

  async function installNow() {
    const picks = preview.candidates
      .map((c, i) => ({ c, i }))
      .filter(({ i }) => el.querySelector(`[data-pick="${i}"]`)?.checked)
      .map(({ c, i }) => ({ rel: c.rel, name: (el.querySelector(`[data-name="${i}"]`)?.value || c.name).trim() }));
    if (!picks.length) return toast(t('mods.installNone'), 'error');
    const win = !!el.querySelector('#install-win')?.checked;
    const session = preview.session;
    busy = true;
    draw();
    try {
      const r = await api('mods_install', { session, picks, win });
      toast(t('mods.installed', { list: r.names.join(', ') }), 'ok');
      if (r.needs_setup) setupNeeded = true;
      preview = null;
    } catch (e) {
      toast(errText(e), 'error');
    }
    busy = false;
    await load();
    draw();
  }

  // the rank is the place among the mods the game uses (an off mod has none)
  function modCards(tops) {
    let rank = 0;
    return snap.mods
      .map((m) => {
        const used = !m.off_by_name && ((m.has_romfs && m.romfs_on) || (m.has_exefs && m.exefs_on));
        return modCard(m, used ? ++rank : 0, tops);
      })
      .join('');
  }

  function clashesCard() {
    if (!snap.clashes.length) return '';
    return `
      <div class="card">
        <h2>${icon('triangle-alert')}${esc(t('mods.clashes'))}</h2>
        <p class="dim">${esc(t(snap.priority === 'first' ? 'mods.clashesFirst' : 'mods.clashesLast'))}</p>
        ${snap.clashes
          .map(
            (c) => `<details class="clash"><summary>${esc(t(c.files === 1 ? 'mods.clashOne' : 'mods.clashMany', { winner: short(c.winner), loser: short(c.loser), count: c.files }))}</summary>
              <ul class="notes">${c.examples.map((p) => `<li><code>${esc(p)}</code></li>`).join('')}${c.files > c.examples.length ? `<li class="faint">${esc(t('mods.andMore', { count: c.files - c.examples.length }))}</li>` : ''}</ul></details>`,
          )
          .join('')}
      </div>`;
  }

  function draw() {
    if (!snap) {
      el.innerHTML = `<div class="page">${error ? `<div class="banner danger">${icon('circle-x')}<div>${esc(error)}</div></div>` : `<p class="dim">${icon('loader-circle', 'spin')}${esc(t('mods.reading'))}</p>`}</div>`;
      refreshIcons();
      return;
    }
    const tops = snap.mods.filter((m) => m.top_level).map((m) => m.folder);
    const patches = snap.mods.some((m) => m.patches || m.sites);
    el.innerHTML = `
      <div class="page">
        ${error ? `<div class="banner danger">${icon('circle-x')}<div>${esc(error)}</div></div>` : ''}
        ${running() ? `<div class="banner warn">${icon('triangle-alert')}<div>${esc(t('mods.gameRunning'))}</div></div>` : ''}
        ${snap.recovered ? `<div class="banner ok">${icon('circle-check')}<div>${esc(t('mods.recovered', { count: snap.recovered }))}</div></div>` : ''}
        <div class="card">
          <h2>${icon('package')}${esc(t('mods.title'))}<span class="grow"></span>
            <span class="row"><button class="btn primary" id="mods-add-archive" data-help="${esc(t('mods.addArchiveHint'))}" ${locked() || preview ? 'disabled' : ''}>${icon('file-archive')}${esc(t('mods.addArchive'))}</button>
            <button class="btn" id="mods-add-folder" data-help="${esc(t('mods.addFolderHint'))}" ${locked() || preview ? 'disabled' : ''}>${icon('folder-search')}${esc(t('mods.addFolder'))}</button>
            <button class="btn" id="mods-folder">${icon('folder-open')}${esc(t('mods.openFolder'))}</button>
            <button class="btn quiet" id="mods-refresh">${icon('refresh-cw')}${esc(t('mods.refresh'))}</button></span></h2>
          <p class="dim">${esc(t(snap.priority === 'first' ? 'mods.introFirst' : 'mods.introLast'))}</p>
          ${patches ? `<div class="banner info">${icon('hammer')}<div>${esc(t('mods.patchesNote'))}</div></div>` : ''}
          ${snap.mods.some((m) => m.dlls) && !snap.dll_mods ? `<div class="banner warn">${icon('plug')}<div>${esc(t('mods.dllOff'))}</div></div>` : ''}
        </div>
        ${setupNeeded ? `<div class="banner warn">${icon('hammer')}<div>${esc(t('mods.setupNeeded'))}</div><button class="btn" id="mods-to-setup">${icon('hammer')}${esc(t('mods.openSetup'))}</button></div>` : ''}
        ${installCard()}
        ${clashesCard()}
        ${snap.mods.length ? modCards(tops) : `<div class="card"><p class="dim">${esc(t('mods.none', { dir: snap.mods_dir }))}</p></div>`}
      </div>`;
    refreshIcons();
    wire(tops);
  }

  async function act(fn, okText) {
    busy = true;
    draw();
    try {
      await fn();
      if (okText) toast(okText, 'ok');
    } catch (e) {
      toast(errText(e), 'error');
    }
    busy = false;
    await load();
    draw();
  }

  function wire(tops) {
    el.querySelector('#mods-folder')?.addEventListener('click', () => api('open_mods_dir').catch((e) => toast(errText(e), 'error')));
    el.querySelector('#mods-add-archive')?.addEventListener('click', () => addFrom('archive'));
    el.querySelector('#mods-add-folder')?.addEventListener('click', () => addFrom('folder'));
    el.querySelector('#mods-to-setup')?.addEventListener('click', () => ctx.go('setup'));
    el.querySelector('#install-go')?.addEventListener('click', installNow);
    el.querySelectorAll('[data-pick]').forEach((c) => c.addEventListener('change', () => c.closest('.install-pick')?.classList.toggle('mod-off', !c.checked)));
    el.querySelector('#install-win')?.addEventListener('change', (e) => {
      e.target.parentElement.lastChild.textContent = t(e.target.checked ? 'common.on' : 'common.off');
    });
    el.querySelector('#install-cancel')?.addEventListener('click', () => {
      api('mods_cancel_install', { session: preview.session }).catch(() => {});
      preview = null;
      draw();
    });
    el.querySelector('#mods-refresh')?.addEventListener('click', async () => {
      await load();
      draw();
    });
    el.querySelectorAll('[data-mod]').forEach((card) => {
      const folder = card.dataset.mod;
      const m = snap.mods.find((x) => x.folder === folder);
      card.querySelectorAll('[data-act]').forEach((b) =>
        b.addEventListener('click', async () => {
          const a = b.dataset.act;
          const on = !m.off_by_name;
          if (a === 'romfs') return act(() => api('mods_set_parts', { folder, romfs: !(m.romfs_on && on), exefs: on ? m.exefs_on : false }));
          if (a === 'exefs') return act(() => api('mods_set_parts', { folder, romfs: on ? m.romfs_on : false, exefs: !(m.exefs_on && on) }));
          if (a === 'open') return api('mods_open', { folder }).catch((e) => toast(errText(e), 'error'));
          if (a === 'up' || a === 'down') {
            const order = [...tops];
            const i = order.indexOf(folder);
            const j = a === 'up' ? i - 1 : i + 1;
            if (i < 0 || j < 0 || j >= order.length) return;
            [order[i], order[j]] = [order[j], order[i]];
            const ok = await ctx.confirm(t('mods.reorderAsk'), t('common.yes'), t('common.no'));
            if (ok) return act(() => api('mods_reorder', { order }));
            return;
          }
          if (a === 'delete') {
            const ok = await ctx.confirm(t('mods.deleteAsk', { name: m.name }), t('mods.delete'), t('common.no'));
            if (ok) return act(() => api('mods_delete', { folder }), t('mods.deleted', { name: m.name }));
          }
        }),
      );
    });
  }

  ctx.onStatus(async (s) => {
    const was = running();
    status = s;
    if (was && !running()) await load();
    draw();
  });
  // leaving the page with an inspected archive drops its staging folder
  ctx.guard(async () => {
    if (preview) api('mods_cancel_install', { session: preview.session }).catch(() => {});
    preview = null;
    return true;
  });
  ctx.help(t('mods.help'));
  draw();
  await load();
  draw();
}

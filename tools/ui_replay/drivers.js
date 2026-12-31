// UI paths per op: this is how a human would trigger the op in the Flow UI. Each
// driver operates only via ctx.m (measurement) and reads position/state from the
// page (global variables of the Flow UI: lastState, tree, pps …).
// No UI path → throw new NoUi(reason); partial (parameters missing in the UI)
// → rec.partial.push(reason) and run the reachable part.

const fs = require('fs');
const path = require('path');
const { spawn } = require('child_process');

class NoUi extends Error {}

const sleep = (ms) => new Promise(r => setTimeout(r, ms));
const q = (s) => s.replace(/["\\]/g, '\\$&');

// ── Reading from the page ─────────────────────────────────────────────
const ev = (ctx, fn, arg) => ctx.page.evaluate(fn, arg);
const shown = (ctx, sel) => ev(ctx, (s) => { const e = document.querySelector(s); return !!e && e.getClientRects().length > 0 && getComputedStyle(e).display !== 'none'; }, sel);
const stateOf = (ctx) => ev(ctx, () => lastState);
async function trackOf (ctx, idx) {
  return ev(ctx, (i) => (lastState.trackList || []).find(t => t.index === i) || null, idx);
}
// The API takes a track name as address (any case, like trackIndexFor in the
// backend); the drivers find rows by index — translate the name from the state
async function trackNamesToIndex (ctx, p) {
  for (const k of ['track', 'insertTrack']) {
    const v = p[k];
    if (typeof v !== 'string' || /^[-0-9]+$/.test(v.trim())) continue;
    const i = await ev(ctx, (n) => { const t = (lastState.trackList || []).find(x => (x.name || '').toLowerCase() === n); return t ? t.index : null; },
                       v.trim().toLowerCase());
    if (i !== null) p[k] = i;
  }
}
// The API takes the main track and includes its lanes: search the clip there
const LANE_JS = `(i, n) => { const ts = lastState.trackList || []; const t = ts.find(x => x.index === i);
  if (t && (t.clips || []).some(c => c.name === n)) return i;
  const l = ts.find(x => x.dest === i && (x.clips || []).some(c => c.name === n)); return l ? l.index : i; }`;
async function clipTrack (ctx, idx, name) { return ev(ctx, ([i, n, f]) => eval(f)(i, n), [idx, name, LANE_JS]); }
async function clipOf (ctx, idx, name) {
  const real = await clipTrack(ctx, idx, name);
  return ev(ctx, ([i, n]) => { const t = (lastState.trackList || []).find(x => x.index === i); return t ? (t.clips || []).find(c => c.name === n) || null : null; }, [real, name]);
}
async function xOfTime (ctx, t) { return ev(ctx, (s) => laneOffsetPx() + s * pps, t); }
async function timeOfSongBeat (ctx, b) { return ev(ctx, (x) => timeOfBeat(x, tempoSegs()), b); }

async function waitUi (ctx, ms = 30000) { await ctx.settle(ms); }

// Element by selector and text (without waiting, as with locator)
async function byText (ctx, sel, text) {
  const h = await ctx.page.evaluateHandle(([s, t]) => [...document.querySelectorAll(s)].find(e => e.textContent.trim() === t)
    || [...document.querySelectorAll(s)].find(e => e.textContent.includes(t)) || null, [sel, text]);
  return h.asElement();
}

// ── Project, strips, routing view ─────────────────────────────────────
// Since 2026-10-30 without mode switch (everything always visible): only an
// open project needed
async function ensureProject (ctx) {
  if (!await ev(ctx, () => !!tree)) throw new NoUi('no project open yet (the UI shows only the folder picker)');
}

// Tabs of a layout area (default: Routing · Mixer · MIDI editor · Recipes below the timeline). A click on the
// open tab folds the area — so read the state first; a closed component comes back through the layout
async function ensureTab (ctx, tab) {
  if (!await ev(ctx, () => !!tree)) throw new NoUi('no project open yet (the UI shows only the folder picker)');
  if (await ev(ctx, t => shown(t), tab)) return;
  if (await ev(ctx, t => !!document.querySelector('.docktab[data-tab="' + t + '"]'), tab))
    await ctx.m.click('.docktab[data-tab="' + tab + '"]', { desc: 'tab ' + tab, view: 'tab ' + tab });
  if (!await ev(ctx, t => shown(t), tab)) await ev(ctx, t => showComponent(t), tab);
  await waitUi(ctx);
}

async function ensureRouting (ctx, mode = 'simple') {
  if (mode === 'mixer') return ensureTab(ctx, 'mixer');
  await ensureTab(ctx, 'routing');
  const cur = await ev(ctx, () => routingMode);
  if (cur === mode) return;
  const label = { simple: 'Simple', complex: 'Complex' }[mode];
  await ctx.m.click(() => byText(ctx, '#routing .rmodes button', label),
                    { desc: 'routing ' + label, view: 'routing ' + label });
  await waitUi(ctx);
}

// ── Song tree ─────────────────────────────────────────────────────────
async function nodeHandle (ctx, id) { return ctx.page.$('#tree .node[data-node="' + id + '"]'); }

async function nodeData (ctx, id) { return ev(ctx, (nid) => tree.nodes.find(n => n.id === nid) || null, id); }
async function currentNode (ctx) { return ev(ctx, () => tree && tree.current); }

// Click a node button: hidden and "⋯" there (since 2026-10-30) → "⋯" first
// (one click instead of hover); without "⋯" (older UI) hover as before
async function clickNodeButton (ctx, id, pick, desc, opts = {}) {
  const hidden = await (await nodeButton(ctx, id, pick)).evaluate(b => {
    const cs = getComputedStyle(b.closest('.nbtns'));
    return parseFloat(cs.opacity) < 0.05 || cs.pointerEvents === 'none';
  });
  const more = hidden && await (await nodeHandle(ctx, id)).$('.nmore');
  if (more) {
    await ctx.m.click(async () => (await nodeHandle(ctx, id)).$('.nmore'), { desc: 'node actions ⋯' });
    return ctx.m.click(() => nodeButton(ctx, id, pick), { desc, ...opts });
  }
  return ctx.m.click(() => nodeButton(ctx, id, pick), { desc, hover: () => nodeHandle(ctx, id), ...opts });
}

async function nodeButton (ctx, id, pick) {
  const nh = await nodeHandle(ctx, id);
  if (!nh) return null;
  const b = await nh.evaluateHandle((el, how) => [...el.querySelectorAll('.nbtns button')].find(b =>
    how.title ? b.title.startsWith(how.title) : b.textContent === how.text) || null, pick);
  return b.asElement();
}

// ── Timeline ─────────────────────────────────────────────────────────
// Row of track i — a track with one lane draws the lane's clips in its own
// row (data-lane), so a lane index finds that row too (like flow.html)
const rowSel = (i) => '#linearTracks :is(.ltrow[data-track="' + i + '"], .ltrow[data-lane="' + i + '"])';

async function clipHandle (ctx, track, name) {
  track = await clipTrack(ctx, track, name);
  const h = await ctx.page.evaluateHandle(([rs, n]) => {
    const row = document.querySelector(rs);
    if (!row) return null;
    return [...row.querySelectorAll('.clip')].find(c => {
      const cn = c.querySelector('.cname');
      return cn && cn.textContent.replace(/^(\+\d+|⟲ |ƒx |⚠ )+/, '') === n;
    }) || null;
  }, [rowSel(track), name]);
  return h.asElement();
}

async function clipButton (ctx, track, name, titleStart) {
  track = await clipTrack(ctx, track, name);
  const h = await ctx.page.evaluateHandle(([rs, n, ti]) => {
    const row = document.querySelector(rs);
    if (!row) return null;
    const clip = [...row.querySelectorAll('.clip')].find(c => c.querySelector('.cname').textContent.replace(/^(\+\d+|⟲ |ƒx |⚠ )+/, '') === n);
    if (!clip) return null;
    let bar = clip.querySelector('.clbtns');
    if (!bar && clip.nextElementSibling && clip.nextElementSibling.classList.contains('clbtns')) bar = clip.nextElementSibling;
    if (!bar) return null;
    return [...bar.querySelectorAll('button')].find(b => b.title.startsWith(ti)) || null;
  }, [rowSel(track), name, titleStart]);
  return h.asElement();
}

// Make a clip graspable like a hand: too narrow (< 24 px) → zoom in;
// fully covered → the mark +N on the clip above selects it (brings it to
// the top). Returns a free point in the clip (relative), else NoUi.
// Box of a clip; null while the row is being redrawn: look again
async function clipBox (ctx, track, name) {
  for (let i = 0; i < 10; i++) {
    const h = await clipHandle(ctx, track, name), b = h && await h.boundingBox();
    if (b) return b;
    await sleep(100);
  }
  throw new Error('clip not in the timeline: ' + name);
}
async function uncover (ctx, track, name) {
  // Search from the right (hover at the end); with a sticky bar from the left — on
  // the right of the visible part the bar appears under the mouse when moving there
  let fromLeft = false;
  // The clip's own bar is shown while searching (it appears under the mouse
  // when moving there); at the bottom of the clip there is still room next to a bar beside it
  const freeAt = async () => (await clipHandle(ctx, track, name)).evaluate((el, left) => {
    const own = el.querySelector(':scope > .clbtns') || (el.nextElementSibling && el.nextElementSibling.classList.contains('clbtns') ? el.nextElementSibling : null);
    const was = own ? own.style.display : '';
    if (own) own.style.display = 'flex';
    const r = el.getBoundingClientRect();
    const xs = [];
    for (let x = r.right - 6; x > r.left + 2; x -= 4) xs.push(x);
    if (left) xs.reverse().splice(0, 3);   // not into the trim zone on the left
    let hit = null;
    for (const x of xs) {
      for (const y of [r.height / 2, 6, r.height - 5]) {
        const px = x, py = r.top + y;
        if (px < 0 || px > innerWidth) continue;
        const t = document.elementFromPoint(px, py);
        if (t && (t === el || el.contains(t)) && !t.closest('.clbtns, .cwarp, .cunder')) { hit = { x: px - r.left, y }; break; }
      }
      if (hit) break;
    }
    if (own) own.style.display = was;
    return hit;
  }, fromLeft);
  for (let i = 0; i < 6 && (await clipBox(ctx, track, name)).width < 24; i++) await zoomStep(ctx, +1);
  // bring the right end into view (counted), then search the free spot.
  // Since 2026-10-30 the bar sticks to the visible part (sticky): then
  // the visible part of the clip is enough, no way to the end
  const sticky = await ev(ctx, () => { const b = document.querySelector('.clip > .clbtns'); return !!b && getComputedStyle(b).position === 'sticky'; });
  if (sticky) {
    fromLeft = true;
    await ctx.m.prepare(() => clipHandle(ctx, track, name), { desc: 'clip (for its buttons)', noSize: true });
  } else {
    const cl = await clipOf(ctx, track, name);
    if (cl) await reachTime(ctx, cl.start + cl.length);
    const w = (await clipBox(ctx, track, name)).width;
    await ctx.m.prepare(() => clipHandle(ctx, track, name), { desc: 'clip end (for its buttons)', at: { x: Math.max(4, w - 24), y: 8 }, noSize: true });
  }
  let free = await freeAt();
  if (!free && sticky) {
    // visible part too narrow (the bar covers it): clip middle into view
    const w = (await clipBox(ctx, track, name)).width;
    await ctx.m.prepare(() => clipHandle(ctx, track, name), { desc: 'clip middle', at: { x: w / 2, y: 8 }, noSize: true });
    free = await freeAt();
  }
  // Partly covered and too narrow: zoom in until the free part has room
  for (let i = 0; !free && i < 4; i++) {
    const part = await (await clipHandle(ctx, track, name)).evaluate((el) => {
      const r = el.getBoundingClientRect();
      const over = [...el.parentElement.querySelectorAll(':scope > .clip')].filter(c => c !== el && (el.compareDocumentPosition(c) & 4)).map(c => c.getBoundingClientRect());
      for (let x = r.left + 1; x < r.right; x += 2) if (!over.some(q => q.left <= x && q.right > x)) return true;
      return false;
    });
    if (!part) break;
    await zoomStep(ctx, +1);
    await ctx.m.prepare(() => clipHandle(ctx, track, name), { desc: 'clip (for its buttons)', noSize: true, noZoom: true });
    free = await freeAt();
  }
  for (let i = 0; !free && i < 6; i++) {
    const chip = await ctx.page.evaluateHandle(([rs, n]) => {
      const row = document.querySelector(rs);
      return row && [...row.querySelectorAll('.cunder')].find(b => b.title.includes('"' + n + '"')) || null;
    }, [rowSel(await clipTrack(ctx, track, name)), name]).then(x => x.asElement());
    if (!chip) break;
    await ctx.m.click(() => Promise.resolve(chip), { desc: 'covered clips +N' });
    await waitUi(ctx);
    if (await ev(ctx, (n) => selectedClip && selectedClip.name === n, name)) free = await freeAt();
  }
  if (!free) {
    // Who covers it? (clips of the row that overlap the clip, with position)
    ctx.m.rec.ui.notes.push('covered by: ' + await (await clipHandle(ctx, track, name)).evaluate((el) => {
      const r = el.getBoundingClientRect();
      return [...el.parentElement.children].filter(c => c !== el && (c.classList.contains('clip') || c.classList.contains('clbtns'))).map(c => [c, c.getBoundingClientRect()])
        .filter(([, q]) => q.right > r.left && q.left < r.right && q.bottom > r.top && q.top < r.bottom)
        .map(([c, q]) => (c.querySelector('.cname') ? c.querySelector('.cname').textContent : c.className) + ' ' + Math.round(q.left - r.left) + '..' + Math.round(q.right - r.left) + '/' + Math.round(r.width)).join('; ');
    }));
    throw new NoUi('clip fully covered by an overlapping clip on its lane — not clickable');
  }
  return free;
}

async function clickClipButton (ctx, track, name, titleStart, desc, opts = {}) {
  const b = await clipButton(ctx, track, name, titleStart);
  if (!b) throw new Error('clip button not found: ' + desc + ' on ' + name);
  // The button bar only appears while the mouse is on the clip (or
  // it is selected); it sits at the right end. So: clip end into view,
  // hover there — at a spot no other clip covers.
  const free = await uncover(ctx, track, name);
  // fetch fresh: the click on +N redraws the row (b is then detached)
  const hid = await (await clipButton(ctx, track, name, titleStart)).evaluate(e => getComputedStyle(e.closest('.clbtns')).display === 'none');
  // Since 2026-10-30 (bar on the visible part): select the clip instead of hovering —
  // the bar then stays; HOVER_CLIPS=1 = old way (hover)
  if (hid && !process.env.HOVER_CLIPS) {
    await ctx.m.click(() => clipHandle(ctx, track, name), { desc: 'clip (select)', at: free, wait: 320 });
  } else if (hid) {
    await ctx.m.hover(() => clipHandle(ctx, track, name), { at: free, desc: 'hover clip' });
    ctx.m.rec.ui.hoverOnly.push(desc);
    const still = await (await clipButton(ctx, track, name, titleStart)).evaluate(e => getComputedStyle(e.closest('.clbtns')).display === 'none');
    if (still) {
      ctx.m.rec.ui.notes.push('clip buttons need a selected clip (hover shows another clip): click it first');
      await ctx.m.click(() => clipHandle(ctx, track, name), { desc: 'clip (select)', at: free, wait: 320 });
    }
  }
  // single clicks on the bar act after 250 ms (a double-click there opens the editor)
  await ctx.m.click(() => clipButton(ctx, track, name, titleStart), { desc, wait: 320, ...opts });
}

async function selectTrack (ctx, idx) {
  const isSel = await ev(ctx, (s) => { const r = document.querySelector(s); return r ? r.classList.contains('sel') : null; }, rowSel(idx));
  if (isSel === null) throw new Error('track row not found: ' + idx);
  // For Voice/Drums/Match/Tune selectedTrack counts (audio target) — the click
  // on a MIDI track only sets selectedMidiTrack (measured, not corrected)
  // An audio and a MIDI track can be marked at the same time: the one clicked last counts
  if (isSel && await ev(ctx, (i) => { const c = chosenTrack(); return !!c && c.index === i; }, idx)) return;
  await ctx.m.click(rowSel(idx) + ' .ltname', { desc: 'track header', wait: 320 });
  // The click also opens the track window over the timeline: close it, the track stays selected
  if (await ev(ctx, () => { const w = document.querySelector('#trackWin'); return !!w && w.getClientRects().length > 0; })) {
    await ctx.m.press('Escape');
    await sleep(80);
  }
  if (!await ev(ctx, (s) => { const r = document.querySelector(s); return !!r && r.classList.contains('sel'); }, rowSel(idx)))
    throw new Error('track not selected by the click on its header: ' + idx);
}

async function selectSection (ctx, name) {
  await toggleSection(ctx, name, true);
}

// Zoom in until name, tempo tag and buttons of the section have room
// (a narrow section cuts them off), then bring it into view
async function wideSection (ctx, name) {
  const sel = '#linearSections .section[data-name="' + q(name) + '"]';
  const need = 215 + 8 * name.length;
  for (let i = 0; i < 8; i++) {
    const h = await ctx.m.resolve(sel);
    if (!h) throw new Error('no such section: ' + name);
    const w = await h.evaluate(e => e.offsetWidth), before = await ev(ctx, () => pps);
    if (w >= need) break;
    await zoomStep(ctx, +1);
    if (await ev(ctx, () => pps) === before) break;
  }
  return sel;
}
// Click on the name of a section, until it is selected (or not any more)
async function toggleSection (ctx, name, on) {
  for (let i = 0; i < 3; i++) {
    if ((await ev(ctx, () => selectedSection) === name) === on) return;
    const sel = await wideSection(ctx, name);
    await ctx.m.click(sel + ' .secname', { desc: on ? 'section' : 'section (deselect)', noZoom: true, wait: 420 });
    await waitUi(ctx);
  }
  if ((await ev(ctx, () => selectedSection) === name) !== on) throw new Error('section not ' + (on ? '' : 'de') + 'selected by the click: ' + name);
}
async function deselectSection (ctx) {
  const sel = await ev(ctx, () => selectedSection);
  // The name can be left over from the project open before
  if (!sel || !((await stateOf(ctx)).sections || []).some(x => x.name === sel)) return;
  await toggleSection(ctx, sel, false);
}

// Cursor into the ruler (snaps to the clip grid of the zoom)
async function setCursor (ctx, t) {
  const cur = await ev(ctx, () => cursorPos);
  if (cur !== null && Math.abs(cur - t) < 0.001) return;
  await reachTime(ctx, t);
  const x0 = await ev(ctx, () => document.querySelector('#linearRuler').getBoundingClientRect().left);
  await ctx.m.click('#linearRuler', { desc: 'ruler (cursor)', at: { x: t * (await ev(ctx, () => pps)) + 1, y: 10 }, noSize: true });
}

// Popover field by its label (span before it)
async function popField (ctx, label) {
  const h = await ctx.page.evaluateHandle((l) => {
    const pop = document.querySelector('#swatchPop');
    if (!pop) return null;
    const sp = [...pop.querySelectorAll(':scope > span')].find(s => s.textContent === l);
    return sp ? sp.nextElementSibling : null;
  }, label);
  return h.asElement();
}

async function fillPop (ctx, label, value) {
  const el = await popField(ctx, label);
  if (!el) throw new Error('popover field missing: ' + label);
  const kind = await el.evaluate(e => e.tagName + ':' + (e.type || ''));
  if (kind === 'INPUT:checkbox') {
    const on = await el.evaluate(e => e.checked);
    if (on !== !!value) await ctx.m.click(() => popField(ctx, label), { desc: 'popover ' + label });
  } else if (kind.startsWith('SELECT')) {
    await ctx.m.select(() => popField(ctx, label), value, { desc: 'popover ' + label });
  } else {
    await ctx.m.fill(() => popField(ctx, label), String(value), { desc: 'popover ' + label });
  }
}

// Apply a popover: Enter in a field; on a select Enter would open its list — then the button
async function applyPop (ctx, ms) {
  const btn = '#swatchPop .tpbtns button.primary';
  if (await ev(ctx, () => { const a = document.activeElement; return !!a && a.tagName === 'SELECT'; }) && await ctx.m.resolve(btn))
    await ctx.m.click(btn, { desc: 'popover Apply' });
  else await ctx.m.press('Enter');
  await waitUi(ctx, ms);
}

// Drag a range slider to a value (horizontal or vertical) — like a
// hand that sees the shown value: drag, read, drag again (up to
// three corrections; whole pixels, so short sliders keep a remainder)
async function dragRange (ctx, target, value, desc) {
  let waited = 0;
  for (let i = 0; i < 4; i++) {
    const h = await ctx.m.resolve(target);
    if (!h) throw new Error('slider missing: ' + desc);
    const info = await h.evaluate((el) => {
      const r = el.getBoundingClientRect();
      const cs = getComputedStyle(el);
      const vert = cs.writingMode.startsWith('vertical') || r.height > r.width * 1.5;
      return { min: +el.min, max: +el.max, step: +el.step || 0, value: +el.value, w: r.width, h: r.height, vert };
    });
    if (!info.w || !info.h) { await sleep(150); i -= waited++ < 10 ? 1 : 0; continue; }   // not laid out yet
    const tol = Math.max(info.step / 2, (info.max - info.min) * 0.002);
    if (Math.abs(info.value - value) <= tol) return;
    const thumb = info.vert ? 4.5 : 5;
    const len = (info.vert ? info.h : info.w) - 2 * thumb;
    const frac = (v) => Math.max(0, Math.min(1, (v - info.min) / (info.max - info.min)));
    const pos = (v) => info.vert ? { x: info.w / 2, y: info.h - thumb - frac(v) * len }
                                 : { x: thumb + frac(v) * len, y: info.h / 2 };
    const a = pos(info.value), b = pos(value);
    const dx = Math.round(b.x - a.x), dy = Math.round(b.y - a.y);
    if ((!dx && !dy) || i === 3) {
      // closer than a pixel: the arrow keys move the slider by its step
      const n = info.step ? Math.round((value - info.value) / info.step) : 0;
      if (n && Math.abs(n) <= 40) {
        await ctx.m.click(target, { desc: desc + ' (focus)', at: a, noSize: true });
        for (let k = 0; k < Math.abs(n); k++) await ctx.m.press(n > 0 ? 'ArrowUp' : 'ArrowDown');
        await sleep(250);
        await waitUi(ctx);
      }
      const end = await (await ctx.m.resolve(target)).evaluate(el => +el.value);
      if (Math.abs(end - value) > tol) ctx.m.rec.ui.notes.push('slider resolution: ' + desc + ' ' + end + ' vs ' + value);
      return;
    }
    await ctx.m.drag(target, { desc: desc + (i ? ' (correct)' : ''), at: a, dx, dy, noSize: true, wait: 200 });
    await waitUi(ctx);
  }
}

// ── Reference in the right column (variant B) ────────────────────────
// Reference file: from the selection #refPick, else Load… (file dialog);
// source Mix | Vocals | Bass | Drums | Other; set range + grid once
// (part chip or fields). Stems of the agent (<config>/stems/<base>[ a-b][ scnet]/
// <stem>.wav) are stems of the reference <base>: source = stem, range shifted
// by a (the UI takes the stems of the whole song from the stem cache).

// Where a file as reference source comes from: { ref, source, offset, end?, stem? }.
// Stem folders: the ones the agent had separated (separateStems with dir) and
// the stem cache <config>/stems/<base>[ a-b][ scnet]/ (without: from before SCNet)
function refSourceOf (ctx, file) {
  const m = /^(.*)\/(vocals|bass|drums|other)\.wav$/.exec(file || '');
  if (!m) return { ref: file, source: 'mix', offset: 0 };
  const own = ctx.stemDirs.get(m[1]);
  if (own && !own.stems) return { ref: own.file, source: m[2], offset: own.start || 0, end: own.end, stem: true };
  const base = path.basename(m[1]).replace(/ scnet$/, '');
  if (path.dirname(m[1]) === path.join(ctx.cfg, 'stems') && !/ (6s|53)$/.test(base)) {
    const rm = / (\d+(?:\.\d+)?)-(\d+(?:\.\d+)?)$/.exec(base);
    const song = rm ? base.slice(0, rm.index) : base;
    const ref = [path.join(ctx.cfg, 'references', song + '.wav'), path.join(ctx.newProj, 'renders', song + '.wav'),
                 path.join(ctx.newProj, 'media', song + '.wav')].find(f => fs.existsSync(f));
    if (ref) return { ref, source: m[2], offset: rm ? +rm[1] : 0, end: rm ? +rm[2] : undefined, stem: true };
  }
  return { ref: file, source: 'mix', offset: 0 };
}

// Pick the reference file: selection (earlier ones of the project) or Load…
async function ensureRefFile (ctx, file) {
  if (!file) throw new NoUi('no reference file');
  if (!fs.existsSync(file)) throw new NoUi('reference file missing: ' + file);
  const proj = await ev(ctx, () => tree && tree.projectDir);
  ctx.refUp = ctx.refUp || {};
  const key = proj + '|' + file;
  const up = ctx.refUp[key];
  const cur = await ev(ctx, () => refFile());
  if (up && cur === up) return up;
  const inList = up && await ev(ctx, (u) => [...document.querySelectorAll('#refPick option')].some(o => o.value === u), up);
  if (inList) {
    await ctx.m.select('#refPick', up, { desc: 'reference list' });
    await waitUi(ctx);
    return up;
  }
  await ctx.m.fileDialog('#refLoad', file, { desc: 'Load reference…' });
  await waitUi(ctx, 120000);
  for (let i = 0; i < 40 && (!await ev(ctx, () => refFile()) || !await shown(ctx, '#refSrc button[data-src="vocals"]')); i++) await sleep(250);
  const now = await ev(ctx, () => refFile());
  ctx.refUp[key] = now;
  return now;
}

// The first click on a stem gets the stems of the whole reference (from the
// stem cache or separated once); wait until the source is switched
async function stemsReady (ctx, source, ms = 900000) {
  for (const t0 = Date.now(); Date.now() - t0 < ms;) {
    await waitUi(ctx);
    if (await ev(ctx, (k) => (refState().source || 'mix') === k, source)) return;
    if (!await ev(ctx, () => !!refStemJob)) { await sleep(500); if (!await ev(ctx, (k) => !!refStemJob || (refState().source || 'mix') === k, source)) break; }
    await sleep(500);
  }
  if (!await ev(ctx, (k) => (refState().source || 'mix') === k, source)) throw new Error('reference source did not switch to ' + source);
}

// Source (Mix or stem) and reference; returns the offset of the stem time
async function ensureSource (ctx, file, opts = {}) {
  const s = refSourceOf(ctx, file);
  const up = await ensureRefFile(ctx, s.ref);
  if (!opts.noSource) {
    const cur = await ev(ctx, () => refState().source || 'mix');
    if (cur !== s.source) {
      await ctx.m.click('#refSrc button[data-src="' + s.source + '"]', { desc: 'reference source ' + s.source });
      await stemsReady(ctx, s.source);
    }
  }
  return s;
}

// Set range and grid of the reference (only what differs): part chip, Whole
// or the fields; r in seconds of the agent's source (offset = stem start)
const near = (a, b) => a !== undefined && b !== undefined && Math.abs(a - b) < 0.006;
async function ensureRange (ctx, r, offset = 0, dflt = {}) {
  const want = {};
  if (r.start !== undefined || r.end !== undefined) {
    want.start = (r.start ?? 0) + offset;
    want.end = r.end !== undefined ? r.end + offset : dflt.end;
  } else if (offset || dflt.end !== undefined) { want.start = offset; want.end = dflt.end; }
  if (r.bpm !== undefined) want.bpm = r.bpm;
  if (r.firstDownbeat !== undefined) want.firstDownbeat = r.firstDownbeat + offset;
  const st = await ev(ctx, () => refState());
  if (want.start === undefined || want.end === undefined) {
    if (st.start !== undefined && want.start === undefined) {
      await ctx.m.click(() => byText(ctx, '#refParts button', 'Whole'), { desc: 'reference range Whole' });
      await waitUi(ctx);
    }
  } else if (!near(st.start, want.start) || !near(st.end, want.end)) {
    const parts = await ev(ctx, () => refParts());
    const i = parts.findIndex(x => near(x.start, want.start) && near(x.end, want.end));
    if (i >= 0) {
      await ctx.m.click(() => ctx.page.evaluateHandle((n) => document.querySelectorAll('#refParts button')[n], i).then(h => h.asElement()), { desc: 'reference part chip' });
      await waitUi(ctx);
    } else {
      const order = st.end !== undefined && want.start >= st.end ? [['#refEnd', 'end'], ['#refStart', 'start']] : [['#refStart', 'start'], ['#refEnd', 'end']];
      for (const [sel, k] of order) {
        if (near(st[k], want[k])) continue;
        await ctx.m.fill(sel, String(Math.round(want[k] * 1000) / 1000), { desc: 'reference range ' + k });
        await ctx.m.press('Enter');
        await waitUi(ctx);
      }
    }
  }
  const st2 = await ev(ctx, () => refState());
  for (const [sel, k] of [['#refBpm', 'bpm'], ['#refDown', 'firstDownbeat']]) {
    if (want[k] === undefined || near(st2[k], want[k])) continue;
    await ctx.m.fill(sel, String(Math.round(want[k] * 1000) / 1000), { desc: 'reference grid ' + k });
    await ctx.m.press('Enter');
    await waitUi(ctx);
  }
}

// Source + range in one (most reference buttons)
async function ensureRef (ctx, file, r = {}, opts = {}) {
  const s = await ensureSource(ctx, file, opts);
  await ensureRange(ctx, r, s.offset, { end: s.end });
  return s;
}

// Parameters the reference bar does not know
function refPart (rec, ref, keys) {
  const miss = keys.filter(k => ref && ref[k] !== undefined);
  if (miss.length) rec.partial.push(miss.join('/') + ' not in UI');
}

// Parameters that only shorten the reply of a read op: the UI leaves them out
// and shows at least what the agent got. Kept apart in rec.replyOnly, so a
// count without them stays possible.
//   limit: the UI shows up to `max` entries, the agent got `got`
function replyLimit (rec, p, max, got) {
  if (p.limit === undefined) return;
  if ((got || []).length <= max) (rec.replyOnly = rec.replyOnly || []).push('limit');
  else rec.partial.push('limit ' + p.limit + ': the UI shows ' + max);
}
function replyOnly (rec, p, key, dflt) {
  if (p[key] === undefined || p[key] === dflt) return;   // the default: same request
  if (p[key] === false) (rec.replyOnly = rec.replyOnly || []).push(key);
  else rec.partial.push(key + ' not in UI');
}

async function openMenu (ctx, sel, name) {
  if (await ev(ctx, (s) => document.querySelector(s).nextElementSibling.classList.contains('open'), sel)) return;
  await ctx.m.click(sel, { desc: name + ' ▾', view: 'menu ' + name });
}

// ── Plugin cards ──────────────────────────────────────────────────────
// One card at a time: in the Routing tab, floating, or in the track window
async function cardHandle (ctx, pid) {
  for (const h of await ctx.page.$$('.plugcard[data-card="' + pid + '"]')) if (await h.boundingBox()) return h;
  return null;
}

async function moduleNameHandle (ctx, pid) {
  return await ctx.page.$('#routing .slot[data-plugin="' + pid + '"] .sname') || ctx.page.$('#routing .chain[data-bus="' + pid + '"] .sname');
}

async function openCard (ctx, pid) {
  await ensureRouting(ctx, 'simple');
  if (await cardHandle(ctx, pid)) return;
  if (!await moduleNameHandle(ctx, pid)) throw new Error('module not in routing view: ' + pid);
  await ctx.m.click(() => moduleNameHandle(ctx, pid), { desc: 'plugin name (card)', view: 'plugin card', wait: 400 });
  await waitUi(ctx);
  // The built-in view is in front; the drivers work on the list
  const all = async () => (await cardHandle(ctx, pid)).$('#dvAll');
  if (await all()) { await ctx.m.click(all, { desc: 'All parameters', view: 'plugin card', wait: 400 }); await waitUi(ctx); }
}

async function paramRow (ctx, pid, name) {
  const card = await cardHandle(ctx, pid);
  if (!card) return null;
  const h = await card.evaluateHandle((c, n) => [...c.querySelectorAll('label.param')].find(l => l.firstChild && l.firstChild.textContent === n) || null, name);
  return h.asElement();
}

// Parameter in the card; if missing (limit 80), the parameter search finds it
async function findParamRow (ctx, pid, name) {
  let row = await paramRow(ctx, pid, name);
  if (row) return row;
  const inp = async () => (await cardHandle(ctx, pid)).$('.paramsearch input[type=search]');
  if (!await inp()) return null;
  await ctx.m.fill(inp, name, { desc: 'parameter search' });
  await sleep(700);
  await waitUi(ctx);
  return paramRow(ctx, pid, name);
}

// Inline editing: after the double click an input field must have the focus
// — otherwise the keys land in the page's shortcuts (R = Record …)
async function editOpen (ctx) {
  return ev(ctx, () => { const a = document.activeElement; return !!a && (a.isContentEditable || a.tagName === 'INPUT' || a.tagName === 'TEXTAREA'); });
}
async function needEdit (ctx, what) {
  if (!await editOpen(ctx)) throw new Error('inline edit did not open: ' + what);
}

async function renameInline (ctx, targetFn, name, desc) {
  await ctx.m.click(targetFn, { desc, dbl: true, wait: 150 });
  await needEdit(ctx, desc);
  await ctx.m.press('Control+a');
  await ctx.m.type(name);
  await ctx.m.press('Enter');
  await waitUi(ctx);
}

// Response of the UI to an op (from the capture)
const sentResult = (rec, op) => { const s = [...rec.sent].reverse().find(x => x.op === op && x.result); return s ? s.result : null; };

// ══ Drivers ═══════════════════════════════════════════════════════════
const D = {};

D.treeSeed = async (ctx, p, rec) => {
  const dir = p.dir.replace(/\/$/, '');
  const parent = path.dirname(dir), name = path.basename(dir);
  const open = await shown(ctx, '#seedPanel') ? '#seedPanel button.primary' : '#projBtn';
  await ctx.m.click(open, { desc: 'open project folder', view: 'folder dialog', wait: 400 });
  await waitUi(ctx);
  // Click from the start folder to the parent folder
  for (let guard = 0; guard < 20; guard++) {
    const at = await ev(ctx, () => browsePath);
    if (at === parent) break;
    if (!parent.startsWith(at.replace(/\/$/, '') + '/')) {
      await ctx.m.click('#dirPick .dirfoot button.ghost', { desc: 'folder up', wait: 300 });
    } else {
      const next = parent.slice(at.replace(/\/$/, '').length + 1).split('/')[0];
      const bh = () => ctx.page.evaluateHandle((n) => [...document.querySelectorAll('#dirList button[data-name]')].find(b => b.dataset.name === n && !b.classList.contains('recentdir')) || null, next).then(x => x.asElement());
      if (!await bh()) throw new Error('folder not listed: ' + next);
      await ctx.m.click(bh, { desc: 'folder ' + next, wait: 450 });
    }
    await waitUi(ctx);
  }
  await ctx.m.click('#dirNewBtn', { desc: '+ New folder' });
  await ctx.m.click('#dirNewName', { desc: 'folder name' });
  await ctx.m.type(name);
  await ctx.m.click('#dirNewRow button', { desc: 'Create', wait: 400 });
  await waitUi(ctx);
  await ctx.m.click('#dirSelBtn', { desc: 'Start a song here', wait: 500 });
  await waitUi(ctx);
  if (p.label) {
    const id = await currentNode(ctx);
    await renameInline(ctx, async () => (await nodeHandle(ctx, id)).$('.nlabel'), p.label, 'node label');
  }
  if (p.file) rec.partial.push('seed file: insert it after the start');
};

// Switch project: folder dialog, recently opened songs at the top
D.treeOpen = async (ctx, p, rec) => {
  const dir = p.dir.replace(/\/$/, '');
  if ((await ev(ctx, () => tree && tree.projectDir.replace(/\/$/, ''))) === dir) return;
  await ctx.m.click('#projBtn', { desc: 'project folder', view: 'folder dialog', wait: 400 });
  await waitUi(ctx);
  // Still open next to the active one (a new song leaves the old one open), else a recent song
  const rh = () => ctx.page.evaluateHandle((d) => [...document.querySelectorAll('#openProjList .openproj, #dirList .recentdir')]
    .find(b => [b, ...b.querySelectorAll('[title]')].some(x => x.title.split(' — ')[0].replace(/\/$/, '') === d || x.title.startsWith(d + ' '))) || null, dir).then(x => x.asElement());
  if (!await rh()) throw new NoUi('project not in the recent list');
  await ctx.m.click(rh, { desc: 'recent song', wait: 500 });
  await waitUi(ctx, 120000);
};

D.treeLabel = async (ctx, p) => {
  if (!await nodeHandle(ctx, p.node)) throw new Error('node not visible: ' + p.node);
  await renameInline(ctx, async () => (await nodeHandle(ctx, p.node)).$('.nlabel'), p.label, 'node label');
};

D.treeNote = async (ctx, p, rec) => {
  const id = p.node ?? await currentNode(ctx);
  const n = await nodeData(ctx, id);
  if (!n) throw new Error('node missing: ' + id);
  if (!await nodeHandle(ctx, id)) throw new NoUi('node hidden in the tree');
  if (n.note) {
    await ctx.m.click(async () => { const h = await nodeHandle(ctx, id); return (await h.evaluateHandle(e => e.nextElementSibling && e.nextElementSibling.classList.contains('nnote') ? e.nextElementSibling : null)).asElement(); },
                      { desc: 'node note', wait: 150 });
    if (p.append) { await ctx.m.press('Control+End'); await ctx.m.press('Enter'); }
    else await ctx.m.press('Control+a');
  } else {
    await clickNodeButton(ctx, id, { text: '✎' }, 'add note ✎', { wait: 150 });
  }
  await ctx.m.type(p.text, { free: true });
  await ctx.m.press('Control+Enter');
  await waitUi(ctx);
};

D.treeBranch = async (ctx, p, rec) => {
  const id = p.node ?? await currentNode(ctx);
  if (!await nodeButton(ctx, id, { title: 'Fork a variant' })) throw new NoUi('no fork button at node ' + id);
  await clickNodeButton(ctx, id, { title: 'Fork a variant' }, 'fork ⑂', { wait: 300 });
  await waitUi(ctx);
  if (p.label) {
    const nid = await currentNode(ctx);
    await renameInline(ctx, async () => (await nodeHandle(ctx, nid)).$('.nlabel'), p.label, 'node label');
  }
};

D.treeCheckout = async (ctx, p) => {
  if ((await currentNode(ctx)) === p.node) return;
  if (!await nodeHandle(ctx, p.node)) throw new NoUi('node hidden in the tree');
  await ctx.m.click(async () => (await nodeHandle(ctx, p.node)).$('.nlabel'), { desc: 'node (checkout)', wait: 450 });
  await waitUi(ctx, 120000);
};

D.treeTerminate = async (ctx, p) => {
  const pick = { title: p.on === false ? 'Activate this node' : 'Terminate this node' };
  if (!await nodeButton(ctx, p.node, pick)) throw new NoUi('terminate only on leaves without favorite');
  await clickNodeButton(ctx, p.node, pick, 'terminate ■ (arm)', { wait: 150 });
  await clickNodeButton(ctx, p.node, { title: 'Click again' }, 'terminate ■ (confirm)', { wait: 150 });
  await waitUi(ctx);
};

D.treeFavorite = async (ctx, p) => {
  const n = await nodeData(ctx, p.node);
  const pick = { title: n && n.favorite ? 'Unfavorite' : 'Favorite' };
  if (!await nodeButton(ctx, p.node, pick)) throw new NoUi('no favorite button');
  await clickNodeButton(ctx, p.node, pick, 'favorite ★');
  await waitUi(ctx);
};

// ── Sections ──
D.updateSection = async (ctx, p, rec) => {
  const secSel = (n) => '#linearSections .section[data-name="' + q(n) + '"]';
  let name = p.name;
  const tempo = ['bpm', 'timeSig', 'bars', 'ramp'].filter(k => p[k] !== undefined);
  if (tempo.length) {
    // a tag that reaches over the middle of the section opens only once that one is selected
    const sel = await wideSection(ctx, name);
    if (await ev(ctx, (s) => { const e = document.querySelector(s), t = e.querySelector('.sectempo');
      return t.offsetLeft + t.offsetWidth > e.clientWidth / 2; }, sel)) await selectSection(ctx, name);
    await ctx.m.click(secSel(name) + ' .sectempo', { desc: 'tempo tag', noZoom: true, view: 'tempo popover', wait: 200 });
    if (p.bpm !== undefined) await fillPop(ctx, 'BPM', p.bpm);
    if (p.timeSig !== undefined) await fillPop(ctx, 'Time', p.timeSig);
    if (p.bars !== undefined) await fillPop(ctx, 'Bars', p.bars);
    if (p.ramp !== undefined) await fillPop(ctx, 'Ramp to next', p.ramp);
    await applyPop(ctx);
  }
  if (p.label && p.label !== name) {
    await wideSection(ctx, name);
    await ctx.m.click(secSel(name) + ' .secname', { desc: 'section name', noZoom: true, dbl: true, wait: 150 });
    await needEdit(ctx, 'section name');
    await ctx.m.press('Control+a');
    await ctx.m.type(p.label);
    await ctx.m.press('Enter');
    await waitUi(ctx);
  }
  if (p.color) {
    const sel = secSel(p.label || name);
    await wideSection(ctx, p.label || name);
    await selectSection(ctx, p.label || name);
    await ctx.m.click(sel + ' .secbtn', { desc: 'section colour', noZoom: true, view: 'colour swatches' });
    const inPal = await ev(ctx, (c) => PALETTE.slice(0, 9).map(x => x.toLowerCase()).includes(c.toLowerCase()), p.color);
    if (inPal) await ctx.m.click('#swatchPop .swatch[title="' + p.color + '"]', { desc: 'swatch' });
    else {
      // own hue: the system color dialog (outside the browser, counted like a file dialog) — value as chosen there
      await ctx.m.click('#swatchPop .swatch.custom', { desc: 'custom colour' });
      rec.ui.fileDialogs++;
      await ev(ctx, (c) => { const i = document.querySelector('#swatchPop input[type=color]'); i.value = c; i.dispatchEvent(new Event('change')); }, p.color.toLowerCase());
    }
    await waitUi(ctx);
  }
  if (p.start !== undefined || p.length !== undefined || p.end !== undefined) {
    const s = (await stateOf(ctx)).sections.find(x => x.name === (p.label || name));
    const pps = await ev(ctx, () => pps);
    if (p.length !== undefined || p.end !== undefined) {
      const end = p.end !== undefined ? p.end : s.start + p.length;
      const box = await (await ctx.m.resolve(secSel(p.label || name))).boundingBox();
      await ctx.m.drag(secSel(p.label || name), { desc: 'section end edge', at: { x: box.width - 2, y: box.height / 2 }, dx: (end - s.end) * pps });
      await waitUi(ctx);
    }
    if (p.start !== undefined) {
      await ctx.m.drag(secSel(p.label || name), { desc: 'section start edge', at: { x: 2, y: 8 }, dx: (p.start - s.start) * pps });
      await waitUi(ctx);
    }
  }
};

// Favorites (since 2026-10-30): star on the section or in the clip popover;
// on = target state (without: toggle)
D.favoriteSection = async (ctx, p) => {
  const sec = ((await stateOf(ctx)).sections || []).find(x => x.name === p.name);
  if (!sec) throw new Error('section missing ' + p.name);
  if (p.on !== undefined && !!sec.favorite === !!p.on) return;
  const sel = '#linearSections .section[data-name="' + q(p.name) + '"]';
  await wideSection(ctx, p.name);
  await selectSection(ctx, p.name);   // its buttons show only then
  await ctx.m.click(sel + ' .secbtn[title*="avorite this section"]', { desc: 'section favorite ★', noZoom: true });
  await waitUi(ctx);
};

D.deleteSection = async (ctx, p) => {
  // an auto-section of material that was trimmed since is gone by itself
  if (!((await stateOf(ctx)).sections || []).some(x => x.name === p.name)) throw new Error('no such section any more: ' + p.name);
  const sel = '#linearSections .section[data-name="' + q(p.name) + '"]';
  await wideSection(ctx, p.name);
  await selectSection(ctx, p.name);
  for (let i = 0; i < 2; i++)
    await ctx.m.click(sel + ' .secbtn.danger', { noZoom: true, desc: 'delete section (' + (i ? 'confirm' : 'arm') + ')', wait: 150 });
  await waitUi(ctx);
};

D.duplicateSection = async (ctx, p, rec) => {
  const sel = '#linearSections .section[data-name="' + q(p.name) + '"]';
  await wideSection(ctx, p.name);
  await selectSection(ctx, p.name);
  await ctx.m.click(() => byText(ctx, sel + ' .secbtn', '⧉'), { desc: 'duplicate section ⧉', noZoom: true });
  await waitUi(ctx);
  const r = sentResult(rec, 'duplicateSection');
  if (r && r.ok && p.newName && r.name !== p.newName) await D.updateSection(ctx, { name: r.name, label: p.newName }, rec);
  if (p.after && p.after !== p.name) rec.partial.push('copy lands right after the original');
};

D.addSection = async (ctx, p, rec) => {
  const secs = (await stateOf(ctx)).sections || [];
  let anchor, edge;
  if (p.position === 'first' || (p.position === 'before' && p.before)) {
    anchor = p.before || secs[0].name; edge = 'left';
  } else {
    anchor = p.after || secs[secs.length - 1].name; edge = 'right';
  }
  const sel = '#linearSections .section[data-name="' + q(anchor) + '"]';
  const box = await (await ctx.m.resolve(sel)).boundingBox();
  await ctx.m.click(sel, { desc: 'section edge (insert)', dbl: true, at: { x: edge === 'left' ? 2 : box.width - 2, y: box.height / 2 } });
  await waitUi(ctx);
  const r = sentResult(rec, 'addSection');
  if (!r || !r.ok) return;
  if (p.name && r.name !== p.name) await D.updateSection(ctx, { name: r.name, label: p.name }, rec);
  const extra = {};
  for (const k of ['bpm', 'timeSig', 'bars']) if (p[k] !== undefined) extra[k] = p[k];
  if (p.length !== undefined) rec.partial.push('length: insert makes 30 s, then drag the edge');
  if (Object.keys(extra).length) await D.updateSection(ctx, { name: p.name || r.name, ...extra }, rec);
  if (p.length !== undefined && p.bars === undefined) await D.updateSection(ctx, { name: p.name || r.name, length: p.length }, rec);
};

D.moveSection = async (ctx, p, rec) => {
  const st = await stateOf(ctx);
  const secs = st.sections;
  const s = secs.find(x => x.name === p.name);
  let to;
  if (p.after) { const a = secs.find(x => x.name === p.after); to = a.end; }
  else if (p.before) { const b = secs.find(x => x.name === p.before); to = b.start; }
  else if (p.position === 'first') to = 0;
  else if (p.position === 'last') to = secs[secs.length - 1].end;
  else throw new NoUi('moveSection target not understood');
  const pps = await ev(ctx, () => pps);
  const sel = '#linearSections .section[data-name="' + q(p.name) + '"]';
  const box = await (await ctx.m.resolve(sel)).boundingBox();
  const dx = (to - s.start) * pps + (to > s.start ? -box.width / 2 + 10 : 10);
  await ctx.m.drag(sel, { desc: 'section body (move)', at: { x: box.width / 2, y: box.height / 2 }, dx });
  await waitUi(ctx);
};

// ── Tracks ──
// The first open waits for the plugin scan ("scanning plugins …")
async function instrumentsReady (ctx) {
  for (let i = 0; i < 480 && await ev(ctx, () => { const b = document.querySelector('#swatchPop .instrlist button'); return !b || b.disabled; }); i++) await sleep(250);
}
D.createTrack = async (ctx, p, rec, op) => {
  if ((p.type || 'audio') === 'midi') {
    await ctx.m.click('#addMidiBtn', { desc: '+ MIDI', view: 'instrument popover', wait: 300 });
    await waitUi(ctx);
    await instrumentsReady(ctx);
    const want = p.instrument;
    if (want) {
      const fmt = ((op && op.result) || {}).format;
      const bh = () => ctx.page.evaluateHandle(([w, f]) => {
        const bs = [...document.querySelectorAll('#swatchPop .instrlist button')];
        return bs.find(b => b.textContent === w + (f && f !== 'builtin' ? ' (' + f + ')' : '')) || bs.find(b => b.textContent.startsWith(w)) || null;
      }, [want, fmt]).then(x => x.asElement());
      if (!await bh()) throw new NoUi('instrument not in the list: ' + want);
      await ctx.m.click(bh, { desc: 'instrument ' + want, wait: 300 });
    } else {
      await ctx.m.click(() => byText(ctx, '#swatchPop .instrlist button', 'No instrument'), { desc: 'no instrument' });
    }
  } else {
    await ctx.m.click('#addAudioBtn', { desc: '+ Audio', wait: 300 });
  }
  await waitUi(ctx);
  const r = sentResult(rec, 'createTrack');
  if (r && r.ok && p.name) await D.renameTrack(ctx, { track: r.index, name: p.name }, rec);
};

D.renameTrack = async (ctx, p) => {
  await ctx.m.click(rowSel(p.track) + ' .ltname', { desc: 'track name', dbl: true, wait: 150 });
  await needEdit(ctx, 'track name');
  await ctx.m.press('Control+a');
  await ctx.m.type(p.name);
  await ctx.m.press('Enter');
  await waitUi(ctx);
};

D.laneActive = async (ctx, p) => {
  await ctx.m.click(rowSel(p.track) + ' .ltlabel', { desc: 'lane header', at: { x: 30, y: 12 } });
  await waitUi(ctx);
};

D.trackMix = async (ctx, p, rec) => {
  const tr = await trackOf(ctx, p.track);
  if (!tr) throw new Error('track missing ' + p.track);
  if (tr.dest >= 0) throw new NoUi('lane: no S/M or fader on a take lane');
  for (const k of ['solo', 'mute']) if (p[k] !== undefined && p[k] !== tr[k]) {
    await ctx.m.click(rowSel(p.track) + ' .ltmixbtn.' + k, { desc: k + ' button' });
    await waitUi(ctx);
  }
  if (p.volumeDb !== undefined || p.pan !== undefined) {
    await ensureRouting(ctx, 'mixer');
    const strip = '.mxstrip[data-mixtrack="' + p.track + '"]';
    if (p.pan !== undefined && Math.abs(p.pan - tr.pan) > 0.005) {
      await dragRange(ctx, strip + ' input.mxpan', p.pan, 'pan slider');
      await waitUi(ctx);
    }
    if (p.volumeDb !== undefined && Math.abs(p.volumeDb - tr.volumeDb) > 0.01) {
      await dragRange(ctx, strip + ' .mxfader input', Math.max(-60, p.volumeDb), 'fader');
      await waitUi(ctx);
    }
  }
};

// ── Clips ──
D.addClip = async (ctx, p, rec) => {
  if (!fs.existsSync(p.file)) throw new NoUi('file missing: ' + p.file);
  await ensureProject(ctx);
  const st = await stateOf(ctx);
  const sec = (st.sections || []).find(x => x.name === p.section) || (st.sections || [])[0];
  if (!sec) throw new NoUi('no section');
  const tr = (st.trackList || []).find(t => t.index === p.track);
  if (tr && tr.type === 'audio') await selectTrack(ctx, tr.dest >= 0 ? tr.dest : p.track);
  else if (p.track !== undefined && p.track >= 0) rec.partial.push('target track not selectable');
  if (await ev(ctx, () => selectedSection) && (await ev(ctx, () => selectedSection)) !== sec.name) await deselectSection(ctx);
  const start = sec.start + (p.start || 0);
  await setCursor(ctx, start);
  await ctx.m.fileDialog('#insertBtn', p.file, { desc: 'Insert file' });
  await waitUi(ctx, 120000);
};

D.deleteClip = async (ctx, p) => {
  await clickClipButton(ctx, p.track, p.name, 'Delete this clip', 'delete clip 🗑');
  await waitUi(ctx);
};

// Copy at position (since 2026-10-30): target on the grid → Ctrl + drag
// of the clip (snaps), else field "Copy at s" in the clip popover; further
// copies (count) with ⧉ right behind it. startBeat counts as in the backend from
// the section (section, else that of the source clip), not from the song start.
D.duplicateClip = async (ctx, p, rec, op) => {
  const count = p.count || 1;
  let src = p.name;
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing ' + p.name);
  let target = p.start;
  if (target === undefined && (p.startBeat !== undefined || p.section !== undefined))
    target = await ev(ctx, ([b, sn, cs]) => {
      const segs = tempoSegs();
      const sec = sn ? lastState.sections.find(x => x.name === sn) : sectionAt(cs + 0.001);
      return sec ? timeOfBeat(songBeat(sec.start, segs) + (b || 0), segs) : null;
    }, [p.startBeat, p.section || null, cl.start]);
  if (target === null) throw new NoUi('no section ' + p.section);
  for (let i = 0; i < count; i++) {
    const k = rec.sent.length;
    if (i === 0 && target !== undefined) {
      // dragging to the same spot is not possible (under 3 px does not count as a drag)
      if (Math.abs(target - cl.start) > 0.005 && await dragWorth(ctx, cl.start, target, cl.length) && await uncoverIfHidden(ctx, p.track, src))
        await timeDrag(ctx, () => clipHandle(ctx, p.track, src), async () => (await clipOf(ctx, p.track, src)).start, target,
                       'clip body (Ctrl+drag: copy)', (pps) => Math.min(14, cl.length * pps / 2), { snap: true, modifiers: ['Control'], once: true, body: true, len: cl.length });
      else await placeByFields(ctx, p.track, src, { 'Copy at s': target });
    } else {
      await clickClipButton(ctx, p.track, src, 'Duplicate right after', 'duplicate ⧉');
      await waitUi(ctx);
    }
    const s = rec.sent.slice(k).reverse().find(x => x.op === 'duplicateClip' && x.result);
    const r = s && s.result;
    if (!r || !r.ok) throw new Error('duplicate failed' + (r ? ': ' + r.error : ''));
    const nc = r.clips[0];
    src = nc.name;
    if (i === 0 && target !== undefined && Math.abs(nc.start - target) > 0.005) {
      rec.ui.notes.push('copy landed at ' + nc.start + ', moved to ' + target);
      await D.moveClip(ctx, { track: r.track ?? p.track, name: nc.name, start: target }, rec);
    }
  }
};

// Grid clips snap to (since 2026-10-30 by zoom: bar down to
// 1/16, clipSnap in the UI): the coarsest one t lies on, and its step in
// seconds at that spot — null = t lies next to every grid. From
// CLIP_SNAP_PX / secs px/s the UI snaps to this grid or finer.
const gridOf = (ctx, t) => ev(ctx, (x) => {
  const segs = tempoSegs();
  for (const [g] of [...CLIP_GRIDS].reverse()) {
    if (Math.abs(clipSnap(x, false, segs, g).t - x) > 1e-3) continue;
    const beats = gridBeats(g, sectionAt(x));
    return { grid: g, secs: timeOfBeat(songBeat(x, segs) + beats, segs) - x, px: CLIP_SNAP_PX };
  }
  return null;
}, t);
const onGrid = async (ctx, t) => !!await gridOf(ctx, t);
// Is dragging worth it (target on a grid and the way fits into one view at
// snap zoom)? Otherwise a hand takes the field in the popover.
// len = length of the clip: narrower than 28 px it has no body to grab
async function dragWorth (ctx, from, to, len = Infinity) {
  const g = await gridOf(ctx, to);
  if (!g) return false;
  const v = await laneView(ctx);
  return Math.abs(to - from) * Math.max(8, g.px / g.secs, 28 / len) <= v.x1 - v.x0 - 40;
}

// Does another clip lie above this one (same lane, overlapping)? Then make it
// graspable first (+N), otherwise the drag would hit the upper clip
async function uncoverIfHidden (ctx, track, name) {
  const over = await ev(ctx, ([i, n, f]) => {
    const t = (lastState.trackList || []).find(x => x.index === eval(f)(i, n));
    const cs = (t && t.clips) || [], k = cs.findIndex(c => c.name === n);
    if (k < 0 || (selectedClip && selectedClip.name === n)) return false;
    const c = cs[k];
    return cs.slice(k + 1).some(o => o.start < c.start + c.length - 0.001 && o.start + o.length > c.start + 0.001);
  }, [track, name, LANE_JS]);
  if (over) await uncover(ctx, track, name);
  return true;
}

// Position exactly via the fields in the clip popover (Start s, Length s, Copy at s)
async function placeByFields (ctx, track, name, fields) {
  const cl = await clipOf(ctx, track, name);
  const midi = cl && cl.type === 'midi';
  await clickClipButton(ctx, track, name, 'Clip name', 'clip ± popover', { view: 'clip popover' });
  for (const [label, v] of Object.entries(fields)) await fillPop(ctx, label, Math.round(v * 1e6) / 1e6);
  await applyPop(ctx);
}

// A human zooms out until start and target of a drag are both in
// view, and scrolls the timeline there (counted)
async function laneView (ctx) {
  return ev(ctx, () => {
    const sc = document.querySelector('#linearScroll');
    const r = sc.getBoundingClientRect();
    const lab = document.querySelector('#linearRulerRow .ltlabel').getBoundingClientRect();
    const x0 = lab.right, x1 = Math.min(r.right, innerWidth);
    return { x0, x1, t0: (x0 - laneOffsetPx()) / pps, t1: (x1 - laneOffsetPx()) / pps, pps };
  });
}
// Far-away time: zoom out first (like a hand), instead of scrolling long
async function reachTime (ctx, t) {
  for (let i = 0; i < 8; i++) {
    const v = await laneView(ctx);
    const w = v.x1 - v.x0;
    const d = t < v.t0 ? (v.t0 - t) * v.pps : t > v.t1 ? (t - v.t1) * v.pps : 0;
    if (d < 1.5 * w || v.pps <= 20) return;
    await zoomStep(ctx, -1);
  }
}

async function zoomStep (ctx, dir) {
  // − is the first, + the second button in the ruler header
  const idx = dir < 0 ? 0 : 1;
  await ctx.m.click(async () => (await ctx.page.$$('#linearRulerRow .ltlabel button'))[idx],
                    { desc: dir < 0 ? 'zoom out −' : 'zoom in +', wait: 150 });
}

// Drag in the timeline until a feature (clip start, end …) lies on the
// target time — like a hand: whole pixels, zoom out until the way fits into
// the view (smallest zoom 8 px/s, else stages with scrolling), zoom in for
// exact placing. Free (Shift, target next to the grid):
// ≥ 100 px/s, 1 px ≤ 0.01 s. With snapping (opts.snap, target on the
// grid): only as far as needed for the UI to snap to the target's coarsest
// grid (or finer) (gridOf). opts.modifiers: keys while dragging (Shift = free,
// Control = copy); opts.once: one drag.
const FINE_PPS = 100;
async function timeDrag (ctx, handleFn, featFn, target, desc, grabPx, opts = {}) {
  const g = opts.snap ? await gridOf(ctx, target) : null;
  const fine = Math.max(g ? g.px / g.secs * 1.01 : FINE_PPS, 28 / (opts.len || Infinity));
  for (let leg = 0; leg < 24; leg++) {
    const cur = await featFn();
    const left = target - cur;
    if (Math.abs(left) < 0.005) return;
    const v = await laneView(ctx);
    const visW = v.x1 - v.x0 - 40;
    if (Math.abs(left) * v.pps > visW && v.pps > 8.01) { await zoomStep(ctx, -1); continue; }
    if (v.pps < fine && Math.abs(left) * v.pps * 1.4 <= visW) { await zoomStep(ctx, +1); continue; }
    // scroll handle and target into view
    const off = await ev(ctx, () => laneOffsetPx());
    const sc = await ev(ctx, () => document.querySelector('#linearScroll').scrollLeft);
    let gx = off + cur * v.pps + grabPx(v.pps), tx = gx + left * v.pps;
    // far left (scrollLeft 0) an edge at 0 s lies right at the
    // track header column — 1 px distance is enough there, scrolling further is not possible
    const lo = v.x0 + (sc <= 0 ? 1 : 10), hi = v.x1 - 10;
    if (Math.min(gx, tx) < lo || Math.max(gx, tx) > hi) {
      let shift;
      if (Math.abs(tx - gx) <= hi - lo) shift = (gx + tx) / 2 - (lo + hi) / 2;
      else shift = left < 0 ? gx - (hi - 10) : gx - (lo + 10);
      await ctx.m.scrollTo('#linearScroll', Math.max(0, sc + shift));
      continue;
    }
    gx = Math.round(gx); tx = Math.round(Math.max(lo, Math.min(hi, tx)));
    if (process.env.DEBUG_DRAG) ctx.m.rec.ui.notes.push('leg cur=' + cur + ' target=' + target + ' pps=' + v.pps.toFixed(1) + ' gx=' + gx + ' tx=' + tx);
    // The UI only counts more than 2 px as a drag: small corrections need more zoom
    if (Math.abs(tx - gx) <= 2) {
      if (v.pps < 400) { await zoomStep(ctx, +1); continue; }
      return;
    }
    const h = await handleFn();
    if (!h) throw new Error('drag handle gone: ' + desc);
    const box = await h.boundingBox();
    // Grab the body in the middle (at the top in the name row sits the mark
    // "+N", top right the button bar), edges at the top
    let y = opts.body ? box.height / 2 : Math.min(8, box.height / 3);
    // Since 2026-10-30 the button bar sticks to the visible part: if it lies
    // (shown when moving there) over the handle, the hand grabs below it
    if (opts.body) y = await h.evaluate((el, [px, y0]) => {
      const own = el.querySelector(':scope > .clbtns');
      if (!own) return y0;
      const was = own.style.display;
      own.style.display = 'flex';
      const r = el.getBoundingClientRect();
      const hit = (yy) => { const t = document.elementFromPoint(px, r.top + yy); return !!t && !!t.closest('.clbtns'); };
      const yy = hit(y0) && !hit(r.height - 5) ? r.height - 5 : y0;
      own.style.display = was;
      return yy;
    }, [gx, y]);
    await ctx.m.drag(handleFn, { desc, at: { x: gx - box.x, y }, dx: tx - gx, noSize: true, modifiers: opts.modifiers });
    await waitUi(ctx);
    if (opts.once) return;
  }
  ctx.m.rec.ui.notes.push('drag did not reach the target: ' + desc);
}

// Since 2026-10-30: target on a grid and way within one view → drag with
// snapping, else the field "Start s" in the clip popover
D.moveClip = async (ctx, p) => {
  const cl0 = await clipOf(ctx, p.track, p.name);
  if (!cl0) throw new Error('clip missing ' + p.name);
  if (Math.abs(cl0.start - p.start) < 0.005) return;
  if (!await dragWorth(ctx, cl0.start, p.start, cl0.length)) return placeByFields(ctx, p.track, p.name, { 'Start s': p.start });
  await uncoverIfHidden(ctx, p.track, p.name);
  // Grab the body: 14 px behind the clip start (edges 8 px), in the middle (mark +N and buttons at the top)
  await timeDrag(ctx, () => clipHandle(ctx, p.track, p.name), async () => (await clipOf(ctx, p.track, p.name)).start, p.start,
                 'clip body (move)', (pps) => Math.min(14, cl0.length * pps / 2), { snap: true, body: true, len: cl0.length });
};

D.trimClip = async (ctx, p) => {
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing ' + p.name);
  const start = p.start !== undefined ? p.start : cl.start;
  const end = p.length !== undefined ? start + p.length : cl.start + cl.length;
  await uncoverIfHidden(ctx, p.track, p.name);
  // Edges snap (target on the grid); left edge next to it: Shift +
  // drag (no field), right edge next to it: field "Length s"
  if (Math.abs(start - cl.start) > 0.005) {
    const snap = await onGrid(ctx, start);
    await timeDrag(ctx, () => clipHandle(ctx, p.track, p.name), async () => (await clipOf(ctx, p.track, p.name)).start, start,
                   'clip left edge (trim)', () => 2, { ...(snap ? { snap } : { modifiers: ['Shift'] }), len: cl.length });
  }
  const fe = async () => { const c = await clipOf(ctx, p.track, p.name); return c.start + c.length; };
  if (Math.abs(end - await fe()) > 0.005) {
    const now = await clipOf(ctx, p.track, p.name);
    if (await dragWorth(ctx, await fe(), end, now.length))
      await timeDrag(ctx, () => clipHandle(ctx, p.track, p.name), fe, end, 'clip right edge (trim)', () => -2, { snap: true, len: now.length });
    else await placeByFields(ctx, p.track, p.name, { 'Length s': end - (await clipOf(ctx, p.track, p.name)).start });
  }
};

D.favoriteClip = async (ctx, p) => {
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing ' + p.name);
  if (p.on !== undefined && !!cl.favorite === !!p.on) return;
  await clickClipButton(ctx, p.track, p.name, 'Clip name', 'clip ± popover', { view: 'clip popover' });
  await ctx.m.click('#swatchPop .cpfav', { desc: 'clip favorite ★ (popover)' });
  await waitUi(ctx);
};

D.setClip = async (ctx, p, rec) => {
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing ' + p.name);
  const midi = cl.type === 'midi';
  // Crossfade and rename: ± in the timeline; the rest: Clip settings of the editor
  const place = { crossfade: 'Crossfade', rename: 'Name' };
  const map = { gainDb: 'Gain dB', transpose: 'Transpose', fadeIn: 'Fade in s', fadeOut: 'Fade out s',
                reverse: 'Reverse', fadeCurve: 'Curve', speed: 'Speed' };
  const keys = Object.keys(p).filter(k => !['track', 'name'].includes(k));
  for (const [part, m] of [['place', place], ['content', map]]) {
    const mine = keys.filter(k => m[k]);
    if (!mine.length) continue;
    if (part === 'place') await clickClipButton(ctx, p.track, p.name, 'Clip name', 'clip ± popover', { view: 'clip popover' });
    else await openClipSettings(ctx, p.track, p.name, midi);
    for (const k of mine) await fillPop(ctx, m[k], p[k]);
    await applyPop(ctx, 120000);
  }
  for (const k of keys) if (!place[k] && !map[k]) rec.partial.push(k + ' not in the clip popover');
};

// Content of a clip (decision 2026-12-20-timeline-structure-editors-content):
// double-click opens it in the Audio editor / MIDI editor, Clip settings there
async function openClipSettings (ctx, track, name, midi) {
  const at = await uncover(ctx, track, name);
  await ctx.m.click(() => clipHandle(ctx, track, name), { desc: midi ? 'MIDI clip (edit)' : 'audio clip (Audio editor)', dbl: true, at,
                                                          view: midi ? 'piano roll edit' : 'audio editor', wait: 300 });
  await waitUi(ctx);
  await ctx.m.click(midi ? '#prPropsBtn' : '#aeProps', { desc: 'Clip settings', view: 'clip settings' });
}

D.warpClip = async (ctx, p, rec) => {
  await openClipSettings(ctx, p.track, p.name, false);
  if (p.clear) await fillPop(ctx, 'Warp', 'clear');
  else {
    // Markers as a list, one "second = beat" per line; Enter is a new line there
    if (p.markers) await fillPop(ctx, 'Warp markers', p.markers.map(m => m.source + ' = ' + m.beat).join('\n'));
    else await fillPop(ctx, 'Warp', 'detect');
    if (p.mode) await fillPop(ctx, 'Warp mode', p.mode);
  }
  await applyPop(ctx, 180000);
};

D.splitClip = async (ctx, p) => {
  await setCursor(ctx, p.at);
  await clickClipButton(ctx, p.track, p.name, 'Split at the playhead', 'split ✂');
  await waitUi(ctx);
};

// Piano roll: draw notes (grid 1/16, pitches 0–127, as long as
// section/clip plus one bar behind the last note; since 2026-10-30).
// Velocity ≠ field value: set the field "Vel" first — new notes take it.
const PR_HI = 127;
const rollView = (ctx) => ev(ctx, () => ({ col: prColW, row: prRowH, step: prStep, grid: prGridName,
  w: document.querySelector('#prWrap').clientWidth - document.querySelector('#prKeys').offsetWidth }));

// Grid of the roll for these positions (in sixteenths): the grid as it is, else
// the first one they all lie on, else off — then zoomed in as far as the
// longest note still fits the view, so a pixel is a few hundredths of a sixteenth
async function rollGrid (ctx, vals, longest) {
  const grids = await ev(ctx, () => PR_GRIDS);
  const cur = (await rollView(ctx)).grid;
  const fits = (g) => g > 0 && vals.every(v => Math.abs(v / g - Math.round(v / g)) * g <= 0.02);
  const pick = [cur, '1/16', '1/32', '1/8T', '1/16T'].find(n => { const g = grids.find(x => x[0] === n); return g && fits(g[1]); }) || 'Off';
  if (pick !== cur) await ctx.m.select('#prGridSel', pick, { desc: 'roll grid' });
  const step = (grids.find(x => x[0] === pick) || [0, 0])[1];
  for (let i = 0; i < 10; i++) {
    const v = await rollView(ctx);
    const list = await ev(ctx, () => PR_COLWS), k = list.indexOf(v.col);
    const room = v.w - 120;
    if (longest * v.col > room && k > 0 && (step ? list[k - 1] * step >= 6 : v.col > 12)) await ctx.m.click('#prZoomOut', { desc: 'roll zoom −' });
    else if (k < list.length - 1 && (step ? v.col * step < 6 : longest * list[k + 1] <= room)) await ctx.m.click('#prZoomIn', { desc: 'roll zoom +' });
    else break;
  }
  return step;
}
async function setVelField (ctx, v) {
  if (+(await ev(ctx, () => document.querySelector('#prVel').value)) === v) return;
  await ctx.m.fill('#prVel', String(v), { desc: 'velocity field', noSize: true });
  await ctx.m.press('Enter');
}

// Note position in beats from the clip start: beat/beats, the aliases
// startBeat/lengthBeats, or start/length in seconds
const noteBeats = (n, bpm) => ({ n, beat: n.beat ?? n.startBeat ?? n.start * bpm / 60, beats: n.beats ?? n.lengthBeats ?? n.length * bpm / 60 });

async function drawNotes (ctx, notes, rec, bpm) {
  let drawn = 0, outside = 0;
  const conv = notes.map(n => noteBeats(n, bpm)).sort((a, b) => a.beat - b.beat);
  if (!conv.length) return { drawn, outside };
  const step = await rollGrid(ctx, conv.flatMap(c => [c.beat * 4, c.beats * 4]), Math.max(...conv.map(c => c.beats * 4)));
  const v = await rollView(ctx);
  // Right to left: the edge handle of an earlier note never lies under the start
  // of the next one. First, left to right, what is past the end — each extends the roll
  const end = await ev(ctx, () => parseFloat(document.querySelector('#prGrid').style.width) || 0);
  const past = conv.filter(c => (c.beat * 4 + 0.5) * v.col > end);
  for (const { n, beat, beats } of [...past, ...conv.filter(c => !past.includes(c)).reverse()]) {
    // The roll reaches one bar behind the last note — further away is not possible
    const width = await ev(ctx, () => parseFloat(document.querySelector('#prGrid').style.width) || 0);
    if ((beat * 4 + 0.5) * v.col > width) { outside++; continue; }
    await setVelField(ctx, n.velocity || 100);
    const cell = step * v.col;
    const at = { x: step ? (Math.round(beat * 4 / step) + 0.5) * cell : Math.round(beat * 4 * v.col), y: (PR_HI - n.pitch) * v.row + v.row / 2 };
    const dx = step ? (Math.max(1, Math.round(beats * 4 / step)) - 1) * cell + 1 : Math.max(2, Math.round(beats * 4 * v.col));
    // A note already lies under the start: draw in the nearest free row, then pull it over
    const rows = await ev(ctx, ([pitch, x0, x1]) => {
      const hit = (q) => prNotes.some(k => k.pitch === q && k.start / prStep * prColW < x1 + 5 && (k.start + k.length) / prStep * prColW > x0 - 5);
      if (!prNotes.some(k => k.pitch === pitch && k.start / prStep * prColW < x0 + 1 && (k.start + k.length) / prStep * prColW > x0 - 4)) return 0;
      for (let d = 1; d < 24; d++) for (const q of [d, -d]) if (pitch + q >= PR_LO && pitch + q <= PR_HI && !hit(pitch + q)) return q;
      return 0;
    }, [n.pitch, at.x, at.x + dx]);
    await ctx.m.drag('#prGrid', { desc: 'piano roll note', at: { x: at.x, y: at.y - rows * v.row }, dx, noSize: true, wait: 10 });
    if (rows) {
      const i = await noteIndex(ctx, n.pitch + rows, beat, 60 / bpm);
      if (i >= 0) await ctx.m.drag(noteSel(i), { desc: 'piano roll note (move)', at: await noteBody(ctx, i), dy: rows * v.row, noSize: true, wait: 30 });
    }
    drawn++;
  }
  // What the roll holds now against what was wanted (a pixel of tolerance)
  const have = await ev(ctx, () => prNotes.map(x => ({ pitch: x.pitch, beat: x.start / prStep / 4, beats: x.length / prStep / 4 })));
  const tol = Math.max(0.011, 1.5 / v.col / 4);
  const off = conv.filter(c => !have.some(h => h.pitch === c.n.pitch && Math.abs(h.beat - c.beat) <= tol && Math.abs(h.beats - c.beats) <= tol)).length - outside;
  if (outside) rec.partial.push(outside + ' of ' + notes.length + ' notes past the end of the piano roll');
  if (off > 0) rec.partial.push(off + ' of ' + notes.length + ' notes not at their place in the roll');
  return { drawn, outside };
}

D.addMidiClip = async (ctx, p, rec) => {
  const notes = p.notes || [];
  await ensureProject(ctx);
  await ensureTab(ctx, 'notes');
  const st = await stateOf(ctx);
  const sec = (st.sections || []).find(x => x.name === p.section) || st.sections[0];
  await selectTrack(ctx, p.track);
  const sel = await ev(ctx, () => selectedSection);
  if (sel && sel !== sec.name) await deselectSection(ctx);
  let start = 0;
  if (p.startBeat !== undefined) start = (await timeOfSongBeat(ctx, (sec.start * sec.bpm / 60) + p.startBeat)) - sec.start;
  else if (p.start !== undefined) start = p.start;
  // Behind the end of the song or off the grid of the ruler: field "Start"
  const byField = start > 0.001 && (sec.start + start > Math.max(...st.sections.map(x => x.start + x.length)) - 0.001 || !await onGrid(ctx, sec.start + start));
  if (byField) { /* filled below, in the open roll */ }
  else if (start > 0.001) await setCursor(ctx, sec.start + start);
  else {
    // Start of the section: click it (clears the cursor) — without a selection
    // the UI would take the section at the playhead (stil-1 #3818)
    if (sel === sec.name && (await ev(ctx, () => cursorPos)) !== null) await setCursor(ctx, sec.start);
    else await selectSection(ctx, sec.name);
  }
  if (!await ev(ctx, () => prOpen)) await ctx.m.click('#prToggle', { desc: 'Draw a MIDI clip', view: 'piano roll' });
  if (await ev(ctx, () => prNotes.length)) await ctx.m.click(() => byText(ctx, '#midiNewNotes .prhead button', 'Clear'), { desc: 'Clear' });
  // Length first: the roll is as long as the clip, so late notes have a place
  const bpm = sec.bpm || 120;
  const last = Math.max(0, ...notes.map(n => noteBeats(n, bpm)).map(c => (c.beat + c.beats) * 60 / bpm));
  const len = p.length !== undefined ? p.length : p.lengthBeats !== undefined ? p.lengthBeats * 60 / bpm : undefined;
  const setLen = async (v) => { await ctx.m.fill('#prLen', v === undefined ? '' : String(Math.round(v * 1e6) / 1e6), { desc: 'clip length', noSize: true }); await ctx.m.press('Enter'); };
  const width = await ev(ctx, () => parseFloat(document.querySelector('#prGrid').style.width) / prColW * prStep || 0);
  if (len !== undefined || last > width) await setLen(Math.max(len || 0, last > width ? last : 0));
  await drawNotes(ctx, notes, rec, bpm);
  if (last > width && len !== last) await setLen(len);
  if (p.name) await ctx.m.fill('#prName', p.name, { desc: 'clip name', free: true });
  if (byField) {
    await ctx.m.fill('#prStart', String(Math.round((sec.start + start) * 1e6) / 1e6), { desc: 'clip start', noSize: true });
    await ctx.m.press('Enter');
  }
  await ctx.m.click('#prAddBtn', { desc: 'Add notes as clip' });
  await waitUi(ctx);
};

// Editing: double click on the clip opens it in the roll — at a
// free spot, not on the button bar of the selected clip (stil-1
// #4062 hit Q, #4155 ⧉; the roll never opened)
async function openClipInRoll (ctx, track, name, desc = 'MIDI clip (edit)') {
  const at = await uncover(ctx, track, name);
  await ctx.m.click(() => clipHandle(ctx, track, name), { desc, dbl: true, at, view: 'piano roll edit', wait: 300 });
  await waitUi(ctx);
}

// Note in the roll (index in prNotes) by pitch and beat from the clip start
const noteIndex = (ctx, pitch, beat, spb) => ev(ctx, ([pitch, beat, spb]) =>
  prNotes.findIndex(n => n.pitch === pitch && Math.abs(n.start / spb - beat) <= 1 / 32 + 1e-6), [pitch, beat, spb]);
const noteSel = (i) => '#prGrid .prnote[data-i="' + i + '"]';
// A free point on a note: not under a neighbour or its edge handle, nor on the own one
async function noteBody (ctx, i) {
  const h = await ctx.m.resolve(noteSel(i));
  if (!h) throw new Error('note missing in the roll');
  return h.evaluate((el) => {
    const r = el.getBoundingClientRect(), y = r.top + r.height / 2;
    const over = [...document.querySelectorAll('#prGrid .prlen, #prGrid .prnote')]
      .filter(o => o !== el && !(o.classList.contains('prnote') && o.compareDocumentPosition(el) & Node.DOCUMENT_POSITION_FOLLOWING))
      .map(o => o.getBoundingClientRect()).filter(o => o.top <= y && o.bottom >= y && o.right > r.left && o.left < r.right);
    const free = [];
    for (let x = 0.5; x < r.width; x++) if (!over.some(o => r.left + x >= o.left - 0.5 && r.left + x <= o.right + 0.5)) free.push(x);
    return { x: free.length ? free[Math.floor(free.length / 3)] : r.width / 3, y: r.height / 2 };
  });
}

D.setMidiNotes = async (ctx, p, rec) => {
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing');
  const pk = await ctx.api('clipPeaks', { track: p.track, name: p.name });
  const bpm = ((await stateOf(ctx)).sections.find(s => cl.start >= s.start && cl.start < s.end) || {}).bpm || 120;
  const inRange = (pk.notes || []).filter(n => {
    const b = n.start * bpm / 60;
    return (p.fromBeat === undefined || b >= p.fromBeat - 1e-6) && (p.toBeat === undefined || b < p.toBeat - 1e-6);
  });
  if (p.copies) rec.partial.push('copies: only this clip');
  await openClipInRoll(ctx, p.track, p.name);
  // Notes that stay as they are stay; each other one in the range: a click removes it
  const want = (p.notes || []).map(n => ({ ...n, beat: (n.beat !== undefined ? n.beat : n.start * bpm / 60) + (p.fromBeat || 0) }));
  const isSame = (n, w) => w.pitch === n.pitch && Math.abs(w.beat - n.start * bpm / 60) < 0.006 && Math.abs(noteBeats(w, bpm).beats - n.length * bpm / 60) < 0.006
    && (w.velocity || 100) === (n.velocity || 100);
  for (const n of inRange.sort((a, b) => b.start - a.start)) {
    const k = want.findIndex(w => isSame(n, w));
    if (k >= 0) { want.splice(k, 1); continue; }
    const i = await noteIndex(ctx, n.pitch, n.start * bpm / 60, 60 / bpm);
    if (i < 0) continue;
    await ctx.m.click(noteSel(i), { desc: 'piano roll note (remove)', at: await noteBody(ctx, i), noSize: true, wait: 30 });
  }
  await drawNotes(ctx, want, rec, bpm);
  await sleep(500);
  await waitUi(ctx);
  await ctx.m.click('#prDoneBtn', { desc: 'Done' });
  await waitUi(ctx);
};

// editNotes: the same moves in the roll — delete (click), pitch/
// position (drag the note), length (drag its right edge), velocity (drag lane
// "Vel", then field + Enter exactly; with other notes in the same column:
// remove the note and draw it again), add (draw)
D.editNotes = async (ctx, p, rec) => {
  const cl = await clipOf(ctx, p.track, p.name);
  if (!cl) throw new Error('clip missing');
  const bpm = ((await stateOf(ctx)).sections.find(s => cl.start >= s.start && cl.start < s.end) || {}).bpm || 120;
  const spb = 60 / bpm;
  await openClipInRoll(ctx, p.track, p.name);
  // One grid for all moves and lengths (moves go by whole steps, an end snaps to a line)
  const vals = [], redraw = [];
  for (const e of p.edits || []) {
    if (e.moveTo !== undefined) vals.push((e.moveTo - e.beat) * 4);
    if (e.beats !== undefined) vals.push((e.beat + e.beats) * 4);
  }
  if (vals.length) await rollGrid(ctx, vals, Math.max(0, ...(p.edits || []).map(e => Math.max(e.beats || 0, Math.abs((e.moveTo ?? e.beat) - e.beat)) * 4)));
  const v = await rollView(ctx);
  for (const e of p.edits || []) {
    // Hits as in the backend: pitch, beat ±1/32 or range beat..toBeat
    const b1 = e.toBeat !== undefined ? e.toBeat : e.beat;
    const hits = await ev(ctx, ([pitch, b0, b1, spb]) => prNotes.filter(n => n.pitch === pitch && n.start / spb >= b0 - 1 / 32 && n.start / spb <= b1 + 1 / 32)
      .map(n => n.start / spb), [e.pitch, e.beat, b1, spb]);
    if (!hits.length) throw new Error('note ' + e.pitch + ' at beat ' + e.beat + ' not in the roll');
    for (const beat of hits) {
      let i = await noteIndex(ctx, e.pitch, beat, spb);
      if (e.delete) { await ctx.m.click(noteSel(i), { desc: 'piano roll note (remove)', at: await noteBody(ctx, i), noSize: true, wait: 30 }); continue; }
      if (e.velocity !== undefined) {
        const col = Math.floor(beat * 4 + 1e-6);
        if (await ev(ctx, (col) => prNotes.filter(n => Math.floor(n.start / prStep + 1e-6) === col).length, col) > 1) {
          const old = await ev(ctx, (k) => ({ beats: prNotes[k].length / prStep / 4 }), i);
          await ctx.m.click(noteSel(i), { desc: 'piano roll note (remove)', at: await noteBody(ctx, i), noSize: true, wait: 30 });
          redraw.push({ pitch: e.toPitch ?? e.pitch, beat: e.moveTo ?? beat, beats: e.beats ?? old.beats, velocity: e.velocity });
          continue;
        }
        const y = Math.max(1, Math.min(39, Math.round((1 - e.velocity / 127) * 40)));
        await ctx.m.drag('#velLane', { desc: 'velocity lane', at: { x: (col + 0.5) * v.col, y: 1 }, dy: y - 1, noSize: true, wait: 30 });
        await ctx.m.fill('#prVel', String(e.velocity), { desc: 'velocity field', noSize: true });
        await ctx.m.press('Enter');
      }
      if (e.beats !== undefined) {
        i = await noteIndex(ctx, e.pitch, beat, spb);
        const old = await ev(ctx, (k) => prNotes[k].length / prStep / 4, i);
        const dx = Math.round((e.beats - old) * 4 * v.col);
        if (dx) await ctx.m.drag(noteSel(i) + ' .prlen', { desc: 'piano roll note end (length)', dx, noSize: true, wait: 30 });
      }
      if (e.toPitch !== undefined || e.moveTo !== undefined) {
        i = await noteIndex(ctx, e.pitch, beat, spb);
        const dc = e.moveTo !== undefined ? (e.moveTo - beat) * 4 : 0;
        const dp = e.toPitch !== undefined ? e.toPitch - e.pitch : 0;
        await ctx.m.drag(noteSel(i), { desc: 'piano roll note (move)', at: await noteBody(ctx, i), dx: Math.round(dc * v.col), dy: -dp * v.row, noSize: true, wait: 30 });
      }
    }
  }
  const add = [...redraw, ...(Array.isArray(p.add) ? p.add : [])];
  if (add.length) {
    // Notes of the last velocity change are marked for the field — a click
    // next to the notes in the lane clears that, otherwise the field would hit them
    const free = await ev(ctx, () => { if (!velTouched.size) return -1;
      const used = new Set(prNotes.map(n => Math.floor(n.start / prStep + 1e-6)));
      let c = 0; while (used.has(c)) c++; return c; });
    if (free >= 0) await ctx.m.click('#velLane', { desc: 'velocity lane (unmark)', at: { x: (free + 0.5) * v.col, y: 20 }, noSize: true });
    await drawNotes(ctx, add, rec, bpm);
  }
  await sleep(500);
  await waitUi(ctx);
  await ctx.m.click('#prDoneBtn', { desc: 'Done' });
  await waitUi(ctx);
};

D.clipNotes = async (ctx, p) => {
  if (await ev(ctx, ([t, n]) => prEdit && prEdit.track === t && prEdit.name === n, [p.track, p.name])) return;
  await openClipInRoll(ctx, p.track, p.name, 'MIDI clip (show notes)');
  await ctx.m.click('#prDoneBtn', { desc: 'Done' });
};

// ── Plugins and routing ──
async function pickPlugin (ctx, selTarget, name, uid, desc) {
  // First focus loads the catalog (listPlugins) and redraws
  await ctx.m.click(selTarget, { desc, wait: 200 });
  await waitUi(ctx, 60000);
  const h = await ctx.m.resolve(selTarget);
  const value = await h.evaluate((s, [n, u]) => {
    const o = [...s.options].find(o => { try { const v = JSON.parse(o.value); return v && (v.name === n || (u && v.uid === u)); } catch (e) { return false; } });
    return o ? o.value : null;
  }, [name, uid]);
  if (!value) throw new NoUi('plugin not in the picker: ' + name);
  const n = await h.evaluate(s => s.options.length);
  await h.selectOption(value);
  ctx.m.rec.ui.clicks++;
  if (n > 25) ctx.m.rec.ui.notes.push('long list (' + n + ' entries): ' + desc);
  await waitUi(ctx);
}

// Chain row a module sits in (track or group chain with a + at its end)
const chainOfJs = (id) => { const s = document.querySelector('#routing .chain[data-chain] .slot[data-plugin="' + id + '"]');
  const c = s && s.closest('.chain'); return c && c.querySelector('.chainadd') ? c.dataset.chain : null; };
D.addPlugin = async (ctx, p, rec, op) => {
  await ensureRouting(ctx, 'simple');
  const uid = (op.result || {}).uid;
  if (p.at === 'master') {
    if (p.before) await pickPlugin(ctx, '#routing .chain[data-master="' + p.before + '"] select.inputsel', p.name, uid, '+ before (master)');
    else await pickPlugin(ctx, '#routing .rtop > select.inputsel:nth-of-type(2)', p.name, uid, '+ Before Main');
  } else if (p.track !== undefined) {
    const chain = '#routing .chain[data-chain="t' + p.track + '"]';
    if (!await ctx.m.resolve(chain)) throw new NoUi('track ' + p.track + ' has no chain row');
    await pickPlugin(ctx, chain + ' .chainadd', p.name, uid, '+ (chain end)');
    if (p.at === 'start') {
      const r = sentResult(rec, 'addPlugin');
      const first = await ev(ctx, (c) => { const s = document.querySelector(c + ' .slot'); return s && s.dataset.plugin; }, chain);
      if (r && first && first !== r.id) {
        await ctx.m.page.locator(chain + ' .slot[data-plugin="' + r.id + '"] .sname').dragTo(ctx.page.locator(chain + ' .slot[data-plugin="' + first + '"]'));
        ctx.m.rec.ui.drags++;
        await waitUi(ctx);
      }
    }
  } else if ((p.after || p.before) && await ev(ctx, chainOfJs, p.after || p.before)) {
    // Into the chain at its end, then drag it in front of its neighbour
    const chain = '#routing .chain[data-chain="' + await ev(ctx, chainOfJs, p.after || p.before) + '"]';
    await pickPlugin(ctx, chain + ' .chainadd', p.name, uid, '+ (chain end)');
    const r = sentResult(rec, 'addPlugin');
    const slots = await ev(ctx, (c) => [...document.querySelectorAll(c + ' .slot')].map(s => s.dataset.plugin), chain);
    const next = p.before || slots[slots.indexOf(p.after) + 1];
    if (r && r.ok && next && next !== r.id && slots.includes(next)) {
      await ctx.m.page.locator(chain + ' .slot[data-plugin="' + r.id + '"] .sname').dragTo(ctx.page.locator(chain + ' .slot[data-plugin="' + next + '"]'));
      ctx.m.rec.ui.drags++;
      await waitUi(ctx);
    }
  } else {
    await pickPlugin(ctx, '#addPluginSel', p.name, uid, '+ Add plugin');
  }
  const r = sentResult(rec, 'addPlugin');
  if (r && r.ok && p.label) await D.renamePlugin(ctx, { plugin: r.id, name: p.label }, rec);
};

D.removePlugin = async (ctx, p) => {
  await ensureRouting(ctx, 'simple');
  const sel = '#routing .slot[data-plugin="' + p.plugin + '"] .rdel';
  const bus = '#routing .chain[data-bus="' + p.plugin + '"] .rdel';
  const del = await ctx.m.resolve(sel) ? sel : bus;
  await ctx.m.click(del, { desc: 'remove plugin × (arm)', wait: 150 });
  await ctx.m.click(del, { desc: 'remove plugin × (confirm)' });
  await waitUi(ctx);
};

D.renamePlugin = async (ctx, p) => {
  await ensureRouting(ctx, 'simple');
  if (!await moduleNameHandle(ctx, p.plugin)) throw new Error('module not visible ' + p.plugin);
  await ctx.m.click(() => moduleNameHandle(ctx, p.plugin), { desc: 'plugin name', dbl: true, wait: 150 });
  await needEdit(ctx, 'plugin name');
  await ctx.m.press('Control+a');
  await ctx.m.type(p.name);
  await ctx.m.press('Enter');
  await waitUi(ctx);
};

D.setParameter = async (ctx, p, rec, op) => {
  await openCard(ctx, p.plugin);
  const targets = [];   // [name, normalized]
  const setOf = ((op.result || {}).set || []);
  const norm = (name, fallback) => { const s = setOf.find(x => x.name === name); return s && typeof s.value === 'number' ? s.value : fallback; };
  if (p.name !== undefined) targets.push([p.name, p.value !== undefined ? p.value : norm(p.name)]);
  for (const [k, v] of Object.entries(p.values || {})) targets.push([k, v]);
  for (const k of Object.keys(p.reals || {})) targets.push([k, norm(k)]);
  for (const [k, v] of Object.entries(p.settings || {})) {
    const row = await paramRow(ctx, p.plugin, k);
    if (!row) throw new NoUi('setting not shown: ' + k);   // settings are always shown in the card
    const inp = async () => (await paramRow(ctx, p.plugin, k)).$('select, input');
    const kind = await (await inp()).evaluate(e => e.tagName === 'SELECT' ? 'select' : e.type);
    if (kind === 'select') await ctx.m.select(inp, String(v), { desc: 'setting ' + k });
    else if (kind === 'checkbox') { if (await (await inp()).evaluate(e => e.checked) !== !!v) await ctx.m.click(inp, { desc: 'setting ' + k }); }
    else { await ctx.m.fill(inp, String(v), { desc: 'setting ' + k }); await ctx.m.press('Enter'); }
    await waitUi(ctx);
  }
  // Number field per parameter (variant B): the value in the shown unit
  // (real), words as text, without unit 0..1
  const want = (name, v) => {
    const s = setOf.find(x => x.name === name);
    if (s && s.real !== undefined && s.real !== null) return String(s.real);
    if (s && s.text && !/^[-+]?[0-9.]+/.test(s.text)) return s.text;
    return v === undefined ? undefined : String(Math.round(v * 10000) / 10000);
  };
  for (const [k, v] of Object.entries(p.texts || {})) targets.push([k, undefined, String(v)]);
  for (const [k, v, t] of targets) {
    const text = t !== undefined ? t : want(k, v);
    if (text === undefined) { rec.partial.push('no target value for ' + k); continue; }
    if (!await findParamRow(ctx, p.plugin, k)) throw new NoUi('parameter not found in the card: ' + k);
    await ctx.m.fill(async () => (await paramRow(ctx, p.plugin, k)).$('input.pval'), text, { desc: 'parameter value ' + k });
    await ctx.m.press('Enter');
    await sleep(150);
    await waitUi(ctx);
  }
};

D.setWet = async (ctx, p) => {
  await ensureRouting(ctx, 'simple');
  let sel = '#routing .slot[data-plugin="' + p.plugin + '"] input.rwet';
  if (!await ctx.m.resolve(sel)) sel = '#routing .chain[data-bus="' + p.plugin + '"] > input.rwet';
  if (!await ctx.m.resolve(sel)) throw new NoUi('no wet slider for ' + p.plugin);
  await dragRange(ctx, sel, p.wet, 'wet slider');
  await waitUi(ctx);
};

D.setChain = async (ctx, p, rec) => {
  await ensureRouting(ctx, 'simple');
  const chain = '#routing .chain[data-chain="t' + p.track + '"]';
  const cur = await ev(ctx, (c) => [...document.querySelectorAll(c + ' .slot')].map(s => s.dataset.plugin), chain);
  const want = p.plugins || [];
  if (want.some(id => !cur.includes(id)) || cur.some(id => !want.includes(id))) {
    // Bring modules into the chain: only via the matrix (Complex) — edge by edge
    rec.partial.push('chain with other modules: Complex matrix, one cell per edge');
    await ensureRouting(ctx, 'complex');
    const src = 't' + p.track;
    const nodes = [src, ...want, 'main'];
    const wantEdges = new Set(nodes.slice(0, -1).map((a, i) => a + '>' + nodes[i + 1]));
    const st = await stateOf(ctx);
    const edges = ((st.routing || {}).edges || []).filter(e => !e.send && !e.feedback && !e.sidechain);
    const chainSet = new Set([src, ...want, ...cur]);
    const drop = edges.filter(e => chainSet.has(e.from) && !wantEdges.has(e.from + '>' + e.to) && (e.from === src || want.includes(e.from) || cur.includes(e.from)));
    const have = new Set(edges.map(e => e.from + '>' + e.to));
    const cell = (f, t) => '#routing .rcell[data-from="' + f + '"][data-to="' + t + '"]';
    for (const e of drop) { await ctx.m.click(cell(e.from, e.to), { desc: 'matrix cell (disconnect)' }); await waitUi(ctx); }
    for (const k of wantEdges) if (!have.has(k)) {
      const [f, t] = k.split('>');
      if (!await ctx.m.resolve(cell(f, t))) throw new NoUi('matrix cell missing ' + k);
      await ctx.m.click(cell(f, t), { desc: 'matrix cell (connect)' });
      await waitUi(ctx);
    }
    return;
  }
  // Sort in: per position drag the wanted module before the current one
  for (let i = 0; i < want.length; i++) {
    const now = await ev(ctx, (c) => [...document.querySelectorAll(c + ' .slot')].map(s => s.dataset.plugin), chain);
    if (now[i] === want[i]) continue;
    await ctx.page.locator(chain + ' .slot[data-plugin="' + want[i] + '"] .sname').dragTo(ctx.page.locator(chain + ' .slot[data-plugin="' + now[i] + '"]'));
    ctx.m.rec.ui.drags++;
    await waitUi(ctx);
  }
};

async function presetFind (ctx, pid, query, opts = {}) {
  await openCard(ctx, pid);
  const el = (sel) => async () => (await cardHandle(ctx, pid)).$('.presetbar ' + sel);
  // "All plugins", ≈ and the class stay from the search before: set them
  const all = await el('.pall')();
  if (opts.all && !all) throw new NoUi('presets of all plugins: only in the card of an instrument on a track');
  if (all && !!opts.all !== await all.evaluate(b => b.classList.contains('on'))) {
    await ctx.m.click(el('.pall'), { desc: 'All plugins' });
    await waitUi(ctx);
  }
  if (!!opts.sound !== await (await el('button:first-child')()).evaluate(b => b.classList.contains('on'))) {
    await ctx.m.click(el('button:first-child'), { desc: 'search by sound ≈' });
    await waitUi(ctx);
  }
  if (!opts.cls && await (await el('.pclass')()).evaluate(s => s.value !== '')) {
    await ctx.m.select(el('.pclass'), '', { desc: 'any class' });
    await waitUi(ctx);
  }
  const inp = async () => (await cardHandle(ctx, pid)).$('.presetbar input[type=search]');
  await ctx.m.fill(inp, query, { desc: 'preset search' });
  await sleep(opts.sound ? 850 : 450);
  await waitUi(ctx, 60000);
  if (opts.cls) {
    if (!await (await el('.pclass')()).evaluate((s, c) => [...s.options].some(o => o.value === c), opts.cls)) return false;
    await ctx.m.select(el('.pclass'), opts.cls, { desc: 'preset class' });
    await waitUi(ctx, 60000);
  }
  return true;
}

async function moduleId (ctx, ref) {
  if (!ref) return null;
  if (/^p\d+$/.test(ref)) return ref;
  return ev(ctx, (r) => { const ps = ((lastState.routing || {}).plugins || []); const m = ps.find(x => x.label === r) || ps.find(x => x.name === r); return m ? m.id : null; }, ref);
}

// Search palette (Ctrl+K) in one scope; the hits stay on screen
async function paletteFind (ctx, scope, query) {
  await ctx.m.press('Control+k');
  await sleep(300);
  if (await ev(ctx, () => paletteScope) !== scope) await ctx.m.click('#paletteScopes [data-scope="' + scope + '"]', { desc: 'search in ' + scope });
  await ctx.m.fill('#paletteInput', query, { desc: 'search', free: true });
  await sleep(400);
  await waitUi(ctx, 60000);
  await ctx.m.press('Escape');
}

D.findPresets = async (ctx, p, rec) => {
  let id = await moduleId(ctx, p.plugin);
  const all = !id;
  if (all) {
    if (p.plugin) rec.partial.push('presets of a plugin that is no module of the song: only among all plugins');
    // All plugins: the card of any instrument that plays a track
    const st = await stateOf(ctx);
    const ins = new Set((((st || {}).routing || {}).plugins || []).filter(x => x.class === 'instrument').map(x => x.id));
    id = ((st || {}).trackList || []).filter(t => t.dest < 0).flatMap(t => t.routes || []).map(r => r.id).find(x => ins.has(x));
    if (!id) throw new NoUi('presets of all plugins: needs an instrument on a track');
  }
  // class "instrument"/"effect" is the kind of plugin: an instrument card lists instruments
  const cls = ['instrument', 'effect'].includes(p.class) ? '' : p.class;
  if (!await presetFind(ctx, id, p.query || p.text || '', { all, sound: !!p.text && !p.query, cls }))
    rec.partial.push('no hit of class ' + p.class);
  if (p.class === 'effect') rec.partial.push('presets of effects only in the card of the effect');
};

D.loadPreset = async (ctx, p, rec, op) => {
  const pr = (op.result || {}).preset || {};
  const name = pr.name || p.name || (p.path ? path.basename(p.path).replace(/\.[^.]+$/, '') : '');
  if (!name) throw new NoUi('preset by number/sound only');
  if (p.sound) rec.partial.push('sound ' + p.sound + ' found by name search');
  await presetFind(ctx, p.plugin, name);
  const sel = async () => (await cardHandle(ctx, p.plugin)).$('.presetbar select:not(.pclass)');
  const h = await sel();
  const value = await h.evaluate((s, [n, pth, snd]) => {
    const o = [...s.options].find(o => { try { const v = JSON.parse(o.value); return (pth && v.path === pth) || (snd && v.id === snd) || v.name === n; } catch (e) { return false; } });
    return o ? o.value : null;
  }, [name, pr.path || p.path, p.sound]);
  if (!value) throw new NoUi('preset not found by search: ' + name);
  await ctx.m.select(sel, value, { desc: 'preset list' });
  await ctx.m.click(async () => (await (await cardHandle(ctx, p.plugin)).evaluateHandle(c => [...c.querySelectorAll('.presetbar button')].find(b => b.textContent === 'Load'))).asElement(), { desc: 'Load preset' });
  await waitUi(ctx, 60000);
};

async function samplerSearch (ctx, pid, query, note) {
  const card = () => cardHandle(ctx, pid);
  if (note !== undefined) {
    await ctx.m.fill(async () => (await card()).$('.samplesearch input[type=number]'), String(note), { desc: 'sample key' });
  }
  await ctx.m.fill(async () => (await card()).$('.samplesearch input:not([type])'), query, { desc: 'sample search' });
  await ctx.m.press('Enter');
  await sleep(300);
  await waitUi(ctx, 60000);
}

// Filter row first (it stays from the search before), then the words
async function sampleFilter (ctx, root, p) {
  for (const [k, v] of [['shot', p.oneShot === undefined ? '' : p.oneShot ? 'one' : 'loop'], ['category', p.category || '']]) {
    const sel = async () => (await root()).$('.samplefilter [data-filter="' + k + '"]');
    if (await (await sel()).evaluate(s => s.value) === v) continue;
    await ctx.m.select(sel, v, { desc: 'sample filter ' + k });
    await waitUi(ctx, 60000);
  }
}

// In the sampler card, else the search palette
D.findSamples = async (ctx, p, rec) => {
  await ensureProject(ctx);
  const st = await stateOf(ctx);
  const sampler = ((st.routing || {}).plugins || []).find(x => x.name === 'Sampler' || x.uid === 'sampler');
  if (p.text) rec.partial.push('search by sound: needs the Sound mode and an analysed library');
  if (!sampler) {
    // Without a sampler: the global search on samples, with the same filter
    await ctx.m.press('Control+k');
    await sleep(300);
    if (await ev(ctx, () => paletteScope) !== 'sample') await ctx.m.click('#paletteScopes [data-scope="sample"]', { desc: 'search in samples' });
    await sampleFilter(ctx, () => ctx.page.$('#paletteScopes'), p);
    await ctx.m.fill('#paletteInput', p.query || p.text || '', { desc: 'search', free: true });
    await sleep(400);
    await waitUi(ctx, 60000);
    await ctx.m.press('Escape');
    return;
  }
  await openCard(ctx, sampler.id);
  await sampleFilter(ctx, () => cardHandle(ctx, sampler.id), p);
  await samplerSearch(ctx, sampler.id, p.query || p.text || '');
};

// Fields of the ⚙ row of a sample (attack and release in ms)
const SAMPLE_FIELDS = ['gainDb', 'pan', 'root', 'start', 'length', 'velLow', 'velHigh', 'roundRobin', 'choke', 'attack', 'release'];
async function sampleEdit (ctx, pid, index, set, rec) {
  const row = async (sub) => (await (await cardHandle(ctx, pid)).evaluateHandle((c, [i, sub]) => {
    const r = [...c.querySelector('.samplelist').querySelectorAll('.samplerow')][i];
    if (sub === 'gear') return [...r.querySelectorAll('button')].find(b => b.title.startsWith('Gain')) || null;
    const ed = r.nextElementSibling;
    if (!ed || !ed.classList.contains('sampleopts')) return null;
    return sub === 'open' ? ed : ed.querySelector('input[name="' + sub + '"]');
  }, [index, sub])).asElement();
  if (!await row('open')) { await ctx.m.click(() => row('gear'), { desc: 'sample ⚙' }); await waitUi(ctx); }
  for (const k of ['rename', ...SAMPLE_FIELDS]) {
    if (set[k] === undefined) continue;
    const v = k === 'attack' || k === 'release' ? set[k] * 1000 : set[k];
    await ctx.m.fill(() => row(k === 'rename' ? 'name' : k), String(v), { desc: 'sample ' + k, free: k === 'rename' });
    await ctx.m.press('Enter');
    await waitUi(ctx);
  }
  const miss = Object.keys(set).filter(k => k !== 'rename' && !SAMPLE_FIELDS.includes(k));
  if (miss.length) rec.partial.push('sample ' + miss.join('/') + ' not in UI');
}

D.setSamples = async (ctx, p, rec) => {
  p = { ...p, plugin: await moduleId(ctx, p.plugin) };
  await openCard(ctx, p.plugin);
  const listed = () => ev(ctx, (id) => (openSamples.get(id) || []).map(x => ({ index: x.index, name: x.name })), p.plugin);
  if (p.update) {
    for (const { index, name, ...set } of p.update) {
      const at = (await listed()).findIndex(x => index !== undefined ? x.index === index : x.name === name);
      if (at < 0) throw new NoUi('no such sample in the card: ' + (index ?? name));
      await sampleEdit(ctx, p.plugin, at, set, rec);
    }
    return;
  }
  for (const s of p.samples || []) {
    const base = path.basename(s.file).replace(/\.[^.]+$/, '');
    // One key: the field of the key; a range of keys has no field
    const { file, note, name, oneShot, low, high, ...more } = s;
    const key = note ?? (low !== undefined && low === high ? low : s.root);
    if (low !== undefined && low !== high) rec.partial.push('sample low/high (range of keys) not in UI');
    if (more.root === key) delete more.root;
    const before = (await listed()).map(x => x.index);
    await sampleFilter(ctx, () => cardHandle(ctx, p.plugin), {});   // one-shot/category stay from the search before
    await samplerSearch(ctx, p.plugin, base, key);
    const plus = async () => (await (await cardHandle(ctx, p.plugin)).evaluateHandle((c, f) => {
      const rows = [...c.querySelectorAll('.samplelist .samplerow')];
      const row = rows.find(r => { const n = r.querySelector('.sname'); return n && n.title.endsWith('\n' + f); });
      return row ? [...row.querySelectorAll('button')].find(b => b.textContent === '+') : null;
    }, s.file)).asElement();
    if (!await plus()) throw new NoUi('sample not found by name search: ' + base);
    await ctx.m.click(plus, { desc: 'sample + (to key)' });
    await waitUi(ctx);
    if (name) more.rename = name;
    if (!Object.keys(more).length) continue;
    const now = await listed(), at = now.findIndex(x => !before.includes(x.index));
    const same = now.findIndex(x => x.name === base);   // a sample alone on the key was swapped
    if (at < 0 && same < 0) throw new Error('the new sample is not in the list: ' + base);
    await sampleEdit(ctx, p.plugin, at >= 0 ? at : same, more, rec);
  }
};

// Open the automation lane of a track, pick the target
async function openLane (ctx, param) {
  await ensureProject(ctx);
  const st = await stateOf(ctx);
  let track = null;
  const m = /^t(\d+)\./.exec(param);
  if (m) track = +m[1];
  else {
    const pm = /^(p\d+)\./.exec(param);
    const owner = pm && (st.trackList || []).find(t => (t.routes || []).some(r => r.id === pm[1]));
    track = owner ? owner.index : ((st.trackList || []).find(t => t.dest < 0) || {}).index;
  }
  const tr = (st.trackList || []).find(t => t.index === track);
  if (!tr) throw new NoUi('no track for ' + param);
  const open = await ev(ctx, (n) => autoOpen.has(n), tr.name);
  if (!open) {
    await ctx.m.click(rowSel(track) + ' .autobtn', { desc: 'A (automation lane)', view: 'automation lane' });
    await waitUi(ctx);
  }
  const lane = async () => ctx.page.evaluateHandle(([n, prm]) => {
    const rows = [...document.querySelectorAll('#linearTracks .autorow')];
    return rows.find(r => r.dataset.auto === prm) || null;
  }, [tr.name, param]).then(x => x.asElement());
  if (!await lane()) {
    // Target in the selection of this track's lane
    const selH = () => ctx.page.$('#linearTracks .autorow[data-name="' + q(tr.name) + '"] select.autosel');
    await sleep(300);
    if (!await selH()) throw new NoUi('automation lane select missing');
    const has = await (await selH()).evaluate((s, prm) => [...s.options].some(o => o.value === prm), param);
    if (!has) throw new NoUi('parameter not automatable in the lane: ' + param);
    await ctx.m.select(selH, param, { desc: 'automation target' });
    await waitUi(ctx);
  }
  return lane;
}

D.setModifier = async (ctx, p, rec) => {
  const lane = await openLane(ctx, p.param);
  const lab = async () => (await lane()).$('.ltlabel');
  const has = await ev(ctx, (prm) => !!modifierOf(prm), p.param);
  if (!has) {
    await ctx.m.click(async () => (await lab()).$('.lfobtn'), { desc: '∿ LFO on' });
    await waitUi(ctx);
  }
  const sels = async (i) => (await (await lab()).$$('select.lfosel'))[i];
  if (p.type === 'step') {
    const cur = await ev(ctx, (prm) => modifierOf(prm).type, p.param);
    if (cur !== 'step') { await ctx.m.select(() => sels(0), JSON.stringify('step'), { desc: 'modifier type' }); await waitUi(ctx); }
    if (p.steps) { await ctx.m.fill(async () => (await lab()).$('input.lfosteps'), p.steps.join(' '), { desc: 'steps' }); await ctx.m.press('Enter'); await waitUi(ctx); }
  } else {
    const cur = await ev(ctx, (prm) => modifierOf(prm).type, p.param);
    if (cur === 'step') { await ctx.m.select(() => sels(0), JSON.stringify('lfo'), { desc: 'modifier type' }); await waitUi(ctx); }
    if (p.wave) { await ctx.m.select(() => sels(1), JSON.stringify(p.wave), { desc: 'LFO wave' }); await waitUi(ctx); }
  }
  if (p.rate !== undefined) {
    const idx = p.type === 'step' ? 1 : 2;
    const ok = await (await sels(idx)).evaluate((s, v) => [...s.options].some(o => o.value === v), JSON.stringify(p.rate));
    if (!ok) rec.partial.push('rate ' + p.rate + ' not in the list');
    else { await ctx.m.select(() => sels(idx), JSON.stringify(p.rate), { desc: 'rate' }); await waitUi(ctx); }
  }
  if (p.depth !== undefined) {
    await dragRange(ctx, async () => (await lab()).$('input.rwet:not([min="-60"]):not([min="-1"])') || (await lab()).$$('input.rwet').then(a => a[a.length - 1]), p.depth, 'modifier depth');
    await sleep(250);
    await waitUi(ctx);
  }
  if (p.phase !== undefined && Math.abs(await ev(ctx, (prm) => modifierOf(prm).phase || 0, p.param) - p.phase) > 1e-6) {
    const ph = async () => (await lab()).$('input.lfophase');
    if (!await ph()) rec.partial.push('phase only for an LFO');
    else { await ctx.m.fill(ph, String(p.phase), { desc: 'LFO phase' }); await ctx.m.press('Enter'); await waitUi(ctx); }
  }
};

D.setAutomation = async (ctx, p, rec) => {
  const lane = await openLane(ctx, p.param);
  if (await ev(ctx, (prm) => ((automationOf(prm) || {}).points || []).length > 0, p.param)) {
    await ctx.m.click(async () => (await lane()).$('.autoclr'), { desc: 'clear the curve' });
    await waitUi(ctx);
  }
  const [lo, hi] = await ev(ctx, (prm) => autoRange((autoTargets || []).find(t => t.param === prm) || automationOf(prm) || { min: 0, max: 1 }), p.param);
  const pts = p.points || [];
  // Neighbours closer than a point is wide: zoom in, else the click hits the last one
  const gap = Math.min(...pts.slice(1).map((x, i) => x.time - pts[i].time).filter(d => d > 0), 1);
  for (let i = 0; i < 10 && gap * await ev(ctx, () => pps) < 14; i++) await zoomStep(ctx, +1);
  const px = await ev(ctx, () => pps);
  const laneEl = async () => (await lane()).$('.autolane');
  const at = async (pt) => {
    const h = await (await laneEl()).evaluate(e => e.clientHeight || 56);
    return { x: Math.round(pt.time * px) + 0.5, y: Math.round(6 + (1 - Math.max(0, Math.min(1, (pt.value - lo) / (hi - lo)))) * (h - 12)) };
  };
  for (const pt of pts) {
    await ctx.m.click(laneEl, { desc: 'automation point (Shift: off the grid)', at: await at(pt), noSize: true, noZoom: true, modifiers: ['Shift'], wait: 150 });
    await waitUi(ctx);
  }
  for (const pt of pts.filter(x => x.curve === 'step')) {
    await ctx.m.click(laneEl, { desc: 'automation point (Shift: step)', at: await at(pt), noSize: true, noZoom: true, modifiers: ['Shift'], wait: 150 });
    await waitUi(ctx);
  }
  if (pts.some(x => x.curve === 'bezier')) rec.partial.push('bends by hand (drag the handle)');
  const n = await ev(ctx, (prm) => ((automationOf(prm) || {}).points || []).length, p.param);
  if (n !== pts.length) rec.partial.push(n + ' of ' + pts.length + ' points set');
  // A pixel of the lane is a step of the value, like at a short slider
  rec.ui.notes.push('slider resolution: automation lane, values within half a pixel');
};

// ── Analysis, reference ──
// Analyze in the panel header: target × range (variant B)
async function anaPick (ctx, target, range) {
  if (await ev(ctx, () => document.querySelector('#anaTarget').value) !== target)
    await ctx.m.select('#anaTarget', target, { desc: 'Analyze target' });
  if (await ev(ctx, () => document.querySelector('#anaRange').value) !== range)
    await ctx.m.select('#anaRange', range, { desc: 'Analyze range' });
}

// Selection in the ruler: Shift+drag from start to end (song time)
async function rulerSelect (ctx, start, end) {
  const cur = await ev(ctx, () => rulerSel);
  if (cur && near(cur.start, start) && near(cur.end, end)) return;
  await reachTime(ctx, start);
  const pps0 = await ev(ctx, () => pps);
  await ctx.page.keyboard.down('Shift');
  ctx.m.rec.ui.keys++;
  try {
    await ctx.m.drag('#linearRuler', { desc: 'ruler selection (Shift+drag)', at: { x: start * pps0 + 1, y: 10 }, dx: Math.round((end - start) * pps0), dy: 0, noSize: true });
  } finally { await ctx.page.keyboard.up('Shift'); }
  await waitUi(ctx);
}

D.analyze = async (ctx, p, rec) => {
  let target = 'song';
  if (p.track !== undefined) {
    const tr = await trackOf(ctx, p.track);
    if (!tr || tr.dest >= 0) throw new NoUi('lane: Analyze takes main tracks (header click)');
    await selectTrack(ctx, p.track);
    target = 'track';
  }
  if (p.file) {
    const s = refSourceOf(ctx, p.file);
    const cur = await ev(ctx, () => refSourceFile());
    const up = (ctx.refUp || {})[(await ev(ctx, () => tree.projectDir)) + '|' + s.ref];
    if (up && up === await ev(ctx, () => refFile()) && (await ev(ctx, () => refState().source || 'mix')) === s.source && cur) {
      await ensureRange(ctx, { start: p.start, end: p.end }, s.offset, { end: s.end });
      await anaPick(ctx, 'reference', (await ev(ctx, () => refRange().start)) !== undefined ? 'refrange' : 'whole');
    } else if (p.start !== undefined || p.end !== undefined) {
      // a window of another file: load it as the reference, set the range there
      await ensureRef(ctx, p.file, { start: p.start, end: p.end });
      await anaPick(ctx, 'reference', 'refrange');
    } else {
      await anaPick(ctx, 'file', 'whole');
      ctx.m.prompt(p.file);
    }
  } else if (p.start !== undefined || p.end !== undefined) {
    await rulerSelect(ctx, p.start || 0, p.end);
    await anaPick(ctx, target, 'ruler');
  } else if (p.section) {
    await selectSection(ctx, p.section);
    await anaPick(ctx, target, 'section');
  } else {
    await anaPick(ctx, target, 'whole');
  }
  if (p.tail !== undefined) rec.partial.push('tail not in UI');
  await ctx.m.click('#anaBtn', { desc: 'Analyze' });
  await waitUi(ctx, 120000);
};

async function refButton (ctx, sel, desc, prompts = [], opts = {}) {
  for (const t of prompts) ctx.m.prompt(t);
  await ctx.m.click(sel, { desc, ...opts });
  await waitUi(ctx, 300000);
}

D.detectTempo = async (ctx, p, rec) => {
  if (!p.file) {
    // Song or track: Tempo next to Analyze, same target and range
    let target = 'song';
    if (p.track !== undefined) {
      const tr = await trackOf(ctx, p.track);
      if (!tr || tr.dest >= 0) throw new NoUi('lane: Tempo takes main tracks (header click)');
      await selectTrack(ctx, p.track);
      target = 'track';
    }
    if (p.start !== undefined || p.end !== undefined) await rulerSelect(ctx, p.start || 0, p.end);
    else if (p.section) await selectSection(ctx, p.section);
    await anaPick(ctx, target, p.start !== undefined || p.end !== undefined ? 'ruler' : p.section ? 'section' : 'whole');
    await ctx.m.click('#anaTempoBtn', { desc: 'Tempo of the track or song' });
    await waitUi(ctx, 120000);
    return;
  }
  await ensureRef(ctx, p.file, { start: p.start, end: p.end });
  await refButton(ctx, '#refTempoBtn', 'Tempo');
};
D.detectKey = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('key of the song/a track: no UI');
  await ensureRef(ctx, p.file, p);
  refPart(rec, p, ['beatsPerBar']);
  await refButton(ctx, '#refKeyBtn', 'Key');
};
D.analyzeStructure = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('structure of the song: no UI');
  // Structure always takes the whole source (with the grid)
  await ensureRef(ctx, p.file, { bpm: p.bpm, firstDownbeat: p.firstDownbeat });
  refPart(rec, p, ['start', 'end', 'detail']);
  await refButton(ctx, '#refStructBtn', 'Structure');
};
D.findRepeats = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('repeats in the song: no UI');
  await ensureRef(ctx, p.file, p);
  // The stems of the reference go along once they are loaded
  if (p.stems && !await ev(ctx, () => !!refStems())) rec.partial.push('stems: not loaded for this reference');
  refPart(rec, p, ['limit', 'minSimilarity']);
  await openMenu(ctx, '#refPartMenu', 'Part');
  await refButton(ctx, '#refRepeatsBtn', 'Repeats');
};
D.describeLayers = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('layers of the song: no UI');
  await ensureRef(ctx, p.file, p);
  await openMenu(ctx, '#refPartMenu', 'Part');
  await refButton(ctx, '#refLayersBtn', 'Layers', p.exposed ? [p.exposed.start + '-' + p.exposed.end] : [], p.exposed ? { modifiers: ['Shift'] } : {});
};
D.compareClasses = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('compareClasses without a reference file');
  await ensureRef(ctx, p.file, { start: p.referenceStart || 0, end: p.referenceEnd ?? (p.referenceStart || 0) + 60 });
  if (p.section) await selectSection(ctx, p.section); else throw new NoUi('needs a selected section');
  await openMenu(ctx, '#refPartMenu', 'Part');
  const ign = (p.ignore || []).length;
  await refButton(ctx, '#refClassesBtn', 'Classes', ign ? [p.ignore.join(', ')] : [], ign ? { modifiers: ['Shift'] } : {});
};
D.compareSeparated = async (ctx, p, rec) => {
  const ref = p.reference || {};
  await ensureRef(ctx, ref.file, ref);
  await openMenu(ctx, '#refPartMenu', 'Part');
  const ex = ref.exposed;
  await refButton(ctx, '#refCrossBtn', 'Cross-check', (ex ? [ex.start + '-' + ex.end] : []).concat([p.file]), ex ? { modifiers: ['Shift'] } : {});
};
D.splitLayer = async (ctx, p, rec) => {
  await openMenu(ctx, '#refPartMenu', 'Part');
  const target = Array.isArray(p.target) ? p.target[0] : p.target;
  if (Array.isArray(p.target) && p.target.length > 1) rec.partial.push('one target file only');
  await refButton(ctx, '#refSplitBtn', 'Split');
  await ctx.m.fileDialog('#splitTargetBtn', target, { desc: 'Choose the file to split', upload: false });
  await ctx.m.fileDialog('#splitAddBtn', (p.examples || []).map(x => x.file), { desc: 'Choose the examples', upload: false });
  for (const [i, x] of (p.examples || []).entries()) await ctx.m.fill(`#splitRows .splitrow:nth-child(${i + 1}) input`, x.name, { desc: 'Name of the part' });
  await refButton(ctx, '#splitGo', 'Split');
};

D.compareReference = async (ctx, p, rec) => {
  const file = p.file || (p.reference || {}).file;
  await ensureRef(ctx, file, { start: p.referenceStart, end: p.referenceEnd });
  if (p.section) await selectSection(ctx, p.section); else await deselectSection(ctx);
  if (p.track !== undefined) await selectTrack(ctx, p.track);
  refPart(rec, p, ['start', 'end', 'downbeat']);
  const stem = (await ev(ctx, () => refState().source || 'mix')) !== 'mix';
  if (stem && p.track === undefined) rec.partial.push('whole song against a stem: the UI compares a track');
  if (!stem && p.track !== undefined) rec.partial.push('track against a whole file: the UI compares the song');
  // Playing style: on by default up to 60 s
  const span = (p.referenceEnd ?? 1e9) - (p.referenceStart || 0);
  replyOnly(rec, p, 'articulation', span <= 60);
  await refButton(ctx, '#refCompare', 'Compare');
};

// Your side: the selected track or a rendered file (File…: asks for its path, empty = the track again)
async function ownFileSide (ctx, file) {
  if (await ev(ctx, () => ownFile) === file) return;
  ctx.m.prompt(file);
  await ctx.m.click('#refOwnFileBtn', { desc: file ? 'File… (your side)' : 'File… (back to the track)' });
  await waitUi(ctx);
}
async function trackCompare (ctx, p, rec, op, btn, desc) {
  const ref = p.reference || {};
  if (!ref.file) throw new NoUi('reference is a track, not a file');
  await ensureRef(ctx, ref.file, ref);
  replyOnly(rec, p, 'timbre', true);
  replyLimit(rec, p, 8, (op.result || {}).deviations);
  refPart(rec, p, ['minPitch', 'maxPitch', 'detail', 'start', 'end']);
  if (p.file) await ownFileSide(ctx, p.file);
  else {
    await ownFileSide(ctx, '');
    if (p.section) await selectSection(ctx, p.section); else await deselectSection(ctx);
    await selectTrack(ctx, p.track);
  }
  await refButton(ctx, btn, desc);
}
D.compareVoice = (ctx, p, rec, op) => trackCompare(ctx, p, rec, op, '#refVoiceBtn', 'Voice');
D.compareDrums = (ctx, p, rec, op) => trackCompare(ctx, p, rec, op, '#refDrumsBtn', 'Drums');

async function soundJob (ctx, p, rec, op, btn, desc) {
  const ref = p.reference || {};
  if (!ref.file) throw new NoUi('reference is a track, not a file');
  await ctx.page.waitForFunction(() => !!lastState, null, { timeout: 30000 });   // after a reload of a big song
  await ensureRef(ctx, ref.file, { start: ref.start, end: ref.end });
  const st = await stateOf(ctx);
  const tr = (st.trackList || []).find(t => (t.routes || []).some(r => r.id === p.plugin));
  if (!tr) throw new NoUi('no track plays ' + p.plugin);
  if (p.notes && p.notes.section) await selectSection(ctx, p.notes.section); else await deselectSection(ctx);
  await selectTrack(ctx, tr.index);
  replyLimit(rec, p, 5, ((op.job || {}).result || {}).results);
  // ⚙ next to Match and Tune; empty = the default (the fields keep their value)
  const opt = [['#matchCandidates', p.candidates], ['#tuneSeconds', p.seconds], ['#tuneParams', p.params && p.params.join(', ')]];
  for (const [sel, v] of opt) {
    if (await ev(ctx, (s) => document.querySelector(s).value, sel) === String(v ?? '')) continue;
    await openMenu(ctx, '#refSoundMenu', 'Match and Tune options');
    await ctx.m.fill(sel, String(v ?? ''), { desc: sel.slice(1) });
    await ctx.m.press('Enter');
  }
  for (const k of ['compare']) if (p[k] !== undefined) rec.partial.push(k + ' not in UI');
  await refButton(ctx, btn, desc);
}
D.matchSound = (ctx, p, rec, op) => soundJob(ctx, p, rec, op, '#refMatchBtn', 'Match sound');
D.tuneSound = (ctx, p, rec, op) => soundJob(ctx, p, rec, op, '#refTuneBtn', 'Tune');

// Describe ▾: reference source in the range or the selected track
async function describe (ctx, p, rec, op) {
  const btn = { describeVoice: '#refDescVoice', describeTimbre: '#refDescTimbre', describeDrums: '#refDescDrums' }[op];
  const side = p.file ? 'reference' : 'track';
  if (p.file) await ensureRef(ctx, p.file, p);
  else {
    if (p.track === undefined) throw new NoUi(op + ' of the whole mix: no UI (Reference or a track)');
    const tr = await trackOf(ctx, p.track);
    if (!tr || tr.dest >= 0) throw new NoUi('lane: Describe takes main tracks');
    if (p.section) await selectSection(ctx, p.section); else await deselectSection(ctx);
    await selectTrack(ctx, p.track);
    if (p.start !== undefined) rec.partial.push('time window on a track: section only');
  }
  replyOnly(rec, p, 'timeline', true);
  refPart(rec, p, ['voice', 'detail', 'minPitch', 'maxPitch', 'beatsPerBar']);
  await openMenu(ctx, '#refDescMenu', 'Describe');
  if (await ev(ctx, () => descSide) !== side)
    await ctx.m.click('#descSide button[data-side="' + side + '"]', { desc: 'Describe ' + side });
  await refButton(ctx, btn, op);
}
for (const op of ['describeVoice', 'describeTimbre', 'describeDrums']) D[op] = (ctx, p, rec) => describe(ctx, p, rec, op);

// Make ▾ → Notes only (audioToMidi of a file)
// Make ▾: lowest and highest note, track that gets the clip (they keep their value)
async function midiFields (ctx, p) {
  for (const [sel, v] of [['#refMidiLo', p.minPitch], ['#refMidiHi', p.maxPitch]]) {
    if (await ev(ctx, (s) => document.querySelector(s).value, sel) === String(v ?? '')) continue;
    await ctx.m.fill(sel, String(v ?? ''), { desc: sel === '#refMidiLo' ? 'lowest note' : 'highest note' });
  }
}

D.audioToMidi = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('notes of the song/a track: ♪ on a clip (whole clips only)');
  const mode = p.shape === 'chords' ? 'chords' : (p.mode || 'polyphonic');
  if (!['melody', 'bass', 'polyphonic', 'chords', 'drums'].includes(mode)) throw new NoUi('mode ' + mode + ' not in UI');
  await ensureRef(ctx, p.file, p);
  refPart(rec, p, ['legato', 'bends', 'keepOctaves']);
  await openMenu(ctx, '#refMakeMenu', 'Make');
  await midiFields(ctx, p);
  if (await ev(ctx, () => document.querySelector('#refMidiMode').value) !== mode) await ctx.m.select('#refMidiMode', mode, { desc: 'notes mode' });
  await refButton(ctx, '#refNotesBtn', 'Notes only');
};

// Make ▾ → Compare stems… (dialog with pairs)
D.compareStems = async (ctx, p, rec, op) => {
  const pairs = p.pairs || [];
  if (!pairs.length) throw new NoUi('no pairs');
  const s0 = refSourceOf(ctx, pairs[0].file);
  if (!s0.stem) throw new NoUi('pairs not stems of a reference: ' + pairs[0].file);
  await ensureSource(ctx, pairs[0].file);   // the dialog needs the stems
  const r = p.reference || {};
  await ensureRange(ctx, { start: r.start ?? pairs[0].start, end: r.end ?? pairs[0].end, bpm: r.bpm, firstDownbeat: r.firstDownbeat ?? p.firstDownbeat }, s0.offset, { end: s0.end });
  if (p.section) await selectSection(ctx, p.section); else await deselectSection(ctx);
  replyOnly(rec, p, 'timbre', true);
  replyLimit(rec, p, 3, ((op.result || {}).pairs || []).map(x => x.deviations || []).sort((a, b) => b.length - a.length)[0]);
  await openMenu(ctx, '#refMakeMenu', 'Make');
  await ctx.m.click('#refCmpStemsBtn', { desc: 'Compare stems…', view: 'compare stems dialog', wait: 200 });
  const st = await stateOf(ctx);
  const want = new Map();
  for (const pr of pairs) {
    const t = typeof pr.track === 'number' ? pr.track : ((st.trackList || []).find(x => x.name === pr.track) || {}).index;
    const s = refSourceOf(ctx, pr.file);
    if (t === undefined || !s.stem) { rec.partial.push('pair not possible: ' + pr.track + ' ↔ ' + pr.file); continue; }
    want.set(t, s.source);
  }
  const rows = await ev(ctx, () => [...document.querySelectorAll('#stemDlg .pair')].map(r => r.firstChild.textContent));
  for (let i = 0; i < rows.length; i++) {
    const tr = (st.trackList || []).find(x => x.name === rows[i] && !(x.dest >= 0));
    const v = tr && want.has(tr.index) ? want.get(tr.index) : '';
    const sel = async () => (await ctx.page.$$('#stemDlg .pair select'))[i];
    if (await (await sel()).evaluate(e => e.value) !== v) await ctx.m.select(sel, v, { desc: 'stem pair ' + rows[i] });
  }
  await ctx.m.click('#stemDlg button.primary', { desc: 'Compare (stems)' });
  await waitUi(ctx, 300000);
};

D.separateStems = async (ctx, p, rec) => {
  if (!p.file) throw new NoUi('stems of a track: use the clip ⧈ button (not driven)');
  if (p.insertSection) {
    // Make ▾ → Stems to tracks (mix in the range as new tracks)
    await ensureRef(ctx, p.file, { start: p.start, end: p.end });
    await selectSection(ctx, p.insertSection);
    for (const k of ['dir', 'stems', 'insertStart']) if (p[k] !== undefined) rec.partial.push(k + ' not in UI');
    await openMenu(ctx, '#refMakeMenu', 'Make');
    await refButton(ctx, '#refStemsBtn', 'Stems to tracks');
    return;
  }
  // Analysis material: stems of the reference as source (whole song from the
  // stem cache, one click on a stem)
  for (const k of ['dir', 'start', 'end', 'stems']) if (p[k] !== undefined) rec.partial.push(k + ': the UI takes the four stems of the whole reference into its cache');
  await ensureRefFile(ctx, refSourceOf(ctx, p.file).ref);
  if (await ev(ctx, () => Object.keys(refStems()).length >= 4)) return;   // the UI already has them
  await ctx.m.click('#refSrc button[data-src="vocals"]', { desc: 'reference source vocals (stems)' });
  await stemsReady(ctx, 'vocals');
};

// ── Render ──
async function exportPop (ctx, p, rec, opts = {}) {
  await ctx.m.click('#renderBtn', { desc: 'Export', view: 'export popover', wait: 200 });
  await fillPop(ctx, 'Range', p.section ? 'sec:' + p.section : 'song');
  // Free since 2026-10-31: tail as a number, field "File" (relative to the project,
  // without extension; stems and batch: the folder)
  if (p.tail !== undefined) await fillPop(ctx, 'Tail s', String(p.tail));
  // Stems checkbox as requested (it stays from the last export)
  const cb = async () => (await popField(ctx, 'Stems')).$('input');
  if (await (await cb()).evaluate(e => e.checked) !== !!opts.stems) await ctx.m.click(cb, { desc: 'stems checkbox' });
  const proj = await ev(ctx, () => tree.projectDir.replace(/\/$/, ''));
  let f = p.file || p.dir || '';
  if (f.startsWith(proj + '/')) f = f.slice(proj.length + 1);
  if (p.file) f = f.replace(/\.(wav|flac|aiff|ogg|mid)$/i, '');
  if ((await (await popField(ctx, 'File')).inputValue()) !== f)
    await ctx.m.fill(() => popField(ctx, 'File'), f, { desc: 'popover File', free: true });
}
D.render = async (ctx, p, rec) => {
  if (p.track !== undefined && p.name) {
    await clickClipButton(ctx, p.track, p.name, 'Render this clip', 'render clip ⤓');
    await waitUi(ctx, 300000);
    return;
  }
  await exportPop(ctx, p, rec);
  await ctx.m.click(() => byText(ctx, '#swatchPop .tpbtns button', 'Export'), { desc: 'Export' });
  await waitUi(ctx, 300000);
};
D.renderStems = async (ctx, p, rec) => {
  await exportPop(ctx, p, rec, { stems: true });
  await ctx.m.click(() => byText(ctx, '#swatchPop .tpbtns button', 'Export'), { desc: 'Export' });
  await waitUi(ctx, 300000);
};
D.renderBatch = async (ctx, p, rec) => {
  await exportPop(ctx, { ...p, section: (p.sections || [])[0] }, rec, { stems: !!p.stems });
  // Nodes: "Pick nodes…" and tick them (the current one is preselected)
  if (p.nodes) {
    await fillPop(ctx, 'Batch nodes', 'pick');
    const want = new Set(p.nodes);
    for (const [id, on] of await ev(ctx, () => [...document.querySelectorAll('#swatchPop .batchpick label')]
      .map(l => [+l.textContent.match(/^#(\d+)/)[1], l.querySelector('input').checked]))) {
      if (want.has(id) === on) continue;
      await ctx.m.click(() => ctx.page.evaluateHandle((i) => [...document.querySelectorAll('#swatchPop .batchpick label')]
        .find(l => l.textContent.startsWith('#' + i + ' ')).querySelector('input'), id).then(h => h.asElement()),
        { desc: 'batch node #' + id, noSize: true });
    }
  }
  await fillPop(ctx, 'Batch ranges', 'range');
  await ctx.m.click(() => byText(ctx, '#swatchPop .tpbtns button', 'Batch'), { desc: 'Batch' });
  await waitUi(ctx, 600000);
};
D.exportMidi = async (ctx, p, rec) => {
  await ctx.m.click('#renderBtn', { desc: 'Export', view: 'export popover', wait: 200 });
  await fillPop(ctx, 'Format', 'mid');
  if (p.section) await fillPop(ctx, 'Range', 'sec:' + p.section);
  if (p.track !== undefined) rec.partial.push('one track: only via a clip in the piano roll (Export .mid)');
  await ctx.m.click(() => byText(ctx, '#swatchPop .tpbtns button', 'Export'), { desc: 'Export' });
  await waitUi(ctx);
};

D.undo = async (ctx, p) => {
  for (let i = 0; i < (p.steps || 1); i++) {
    await ctx.m.click('#undoBtn', { desc: 'Undo' });
    await waitUi(ctx);
  }
};

D.play = async (ctx, p) => {
  await ctx.m.click('#playBtn', { desc: 'Play/Stop' });
  await waitUi(ctx);
};

// ── Recipes ──
async function recipeSearch (ctx, query) {
  await ensureTab(ctx, 'recipes');
  await ctx.m.fill('#recipeQuery', query, { desc: 'recipe search' });
  await ctx.m.press('Enter');
  await sleep(400);
  await waitUi(ctx);
}
D.findRecipes = async (ctx, p, rec) => {
  // Without a song there is no Recipes tab, but the search palette
  if (await ev(ctx, () => !!tree)) await recipeSearch(ctx, p.query || '');
  else if (!p.query) throw new NoUi('list of all recipes without an open project: the palette needs a word');
  else await paletteFind(ctx, 'recipe', p.query);
  for (const k of ['tags', 'plugin']) if (p[k]) rec.partial.push(k + ' filter: click a chip in a row');
};
async function recipeRowTitle (ctx, id) {
  const h = await ctx.page.evaluateHandle((rid) => [...document.querySelectorAll('#recipeList .rrow b')].find(b => b.title.includes(rid)) || null, id);
  return h.asElement();
}
async function findRecipeRow (ctx, id, rec) {
  await ensureTab(ctx, 'recipes');
  if (await recipeRowTitle(ctx, id)) return;
  const info = await ctx.api('recipeInfo', { id });
  await recipeSearch(ctx, (info.recipe && info.recipe.title) || id);
  // Rejected ones are hidden by default
  if (!await recipeRowTitle(ctx, id)) {
    await ctx.m.select('#recipeFilter', 'all', { desc: 'recipe filter all' });
    await waitUi(ctx);
  }
  if (!await recipeRowTitle(ctx, id)) throw new NoUi('recipe not found in the list: ' + id);
}
D.recipeInfo = async (ctx, p, rec) => {
  await findRecipeRow(ctx, p.id, rec);
  if (await ev(ctx, (rid) => recipeOpen.has(rid), p.id)) return;
  await ctx.m.click(() => recipeRowTitle(ctx, p.id), { desc: 'recipe title (details)' });
  await waitUi(ctx);
};
D.applyRecipe = async (ctx, p, rec) => {
  await findRecipeRow(ctx, p.id, rec);
  if (p.track !== undefined) await selectTrack(ctx, p.track);
  if (p.params) for (const v of Object.values(p.params)) ctx.m.prompt(String(v));
  const btn = async () => (await (await recipeRowTitle(ctx, p.id)).evaluateHandle(b => [...b.parentElement.querySelectorAll('button')].find(x => x.textContent === 'Apply'))).asElement();
  await ctx.m.click(btn, { desc: 'recipe Apply' });
  await waitUi(ctx, 120000);
};
D.rateRecipe = async (ctx, p, rec) => {
  await findRecipeRow(ctx, p.id, rec);
  if (p.stars) {
    await ctx.m.click(async () => (await (await recipeRowTitle(ctx, p.id)).evaluateHandle((b, n) => b.parentElement.querySelectorAll('.rstars button')[n - 1], p.stars)).asElement(), { desc: 'recipe stars' });
    await waitUi(ctx);
  }
  if (p.used !== undefined || p.comment) {
    if (!await ev(ctx, (rid) => recipeOpen.has(rid), p.id)) { await ctx.m.click(() => recipeRowTitle(ctx, p.id), { desc: 'recipe title (details)' }); await waitUi(ctx); }
    const form = async () => (await (await recipeRowTitle(ctx, p.id)).evaluateHandle(b => b.closest('.rrow').parentElement.querySelector('.rfb'))).asElement();
    await ctx.m.click(async () => (await form()).$('input'), { desc: 'recipe feedback note' });
    await ctx.m.type(p.note || p.comment || '', { free: true });
    const label = p.comment ? 'Comment' : p.ok === false ? 'Did not work' : 'Worked';
    await ctx.m.click(async () => (await (await form()).evaluateHandle((f, l) => [...f.querySelectorAll('button')].find(b => b.textContent === l), label)).asElement(), { desc: 'recipe ' + label });
    await waitUi(ctx);
  }
  if (p.status) rec.partial.push('status via Approve/Reject');
};
D.saveRecipe = async (ctx, p, rec) => {
  if (p.track !== undefined) await selectTrack(ctx, p.track);   // before the popover: it offers the selected track
  await ensureTab(ctx, 'recipes');
  await ctx.m.click('#recipeSaveBtn', { desc: 'recipe Save…', view: 'recipe popover', wait: 200 });
  const field = (i) => async () => (await ctx.page.$$('#swatchPop input[type=text]'))[i];
  await ctx.m.fill(field(0), p.title, { desc: 'recipe title', free: true });
  if (p.goal) await ctx.m.fill(field(1), p.goal, { desc: 'recipe goal', free: true });
  if (p.kind) await ctx.m.select(async () => (await ctx.page.$$('#swatchPop select'))[0], p.kind, { desc: 'recipe kind' });
  if (p.tags) await ctx.m.fill(field(2), p.tags.join(', '), { desc: 'recipe tags', free: true });
  if (p.steps && p.steps.length) {
    await ctx.m.click('#swatchPop textarea[placeholder^="One step"]', { desc: 'recipe steps' });
    await ctx.m.type(p.steps.map(s => s.text || s.op || '').join('\n'), { free: true });
    if (p.steps.some(s => s.op)) rec.partial.push('op steps: only text steps in the UI');
  }
  if (p.notes) await ctx.m.fill('#swatchPop textarea[title^="Notes"]', p.notes, { desc: 'recipe notes', free: true });
  const from = async () => (await ctx.page.$$('#swatchPop select'))[1];
  if (p.track !== undefined) await ctx.m.select(from, 'track', { desc: 'recipe from the track' });
  if (p.modules) {
    await ctx.m.select(from, 'modules', { desc: 'recipe from chosen plugins' });
    for (const m of p.modules) await ctx.m.click('#swatchPop .rpmods input[value="' + await moduleId(ctx, m) + '"]', { desc: 'recipe plugin' });
  }
  for (const k of ['tracks', 'plugins', 'measure', 'mixTarget']) if (p[k] !== undefined) rec.partial.push(k + ' not in the recipe popover');
  await ctx.m.click(() => ctx.page.locator('#swatchPop button.primary').first().elementHandle(), { desc: 'Save recipe' });
  await waitUi(ctx);
};

// ── View (read ops) ──
D.listParameters = async (ctx, p) => {
  const id = await moduleId(ctx, p.plugin);
  if (!id) throw new NoUi('plugin info only for modules in the project');
  await openCard(ctx, id);
};
D.listSamples = D.listParameters;
D.pluginInfo = D.listParameters;
D.listAutomatable = async (ctx, p) => {
  const m = /^(t\d+|p\d+)/.exec(p.target || '');
  if (!m) { await ensureProject(ctx); return; }
  await openLane(ctx, m[1].startsWith('t') ? m[1] + '.volume' : m[1] + '.wet').catch(() => {});
};

// Not in the UI
for (const op of ['sampleLibraries', 'detectSongBoundaries'])
  D[op] = async () => { throw new NoUi(op + ': no UI path'); };

// A silent track has the picker in its header; another instrument: "Replace…" in the track window
D.pickInstrument = async (ctx, p, rec) => {
  const direct = rowSel(p.track) + ' .tplug.pickinstr';
  if (await ctx.m.resolve(direct)) await ctx.m.click(direct, { desc: 'pick an instrument', view: 'instrument popover', wait: 300 });
  else {
    if (!await shown(ctx, '#trackWin')) await ctx.m.click(rowSel(p.track) + ' .ltname', { desc: 'track header (track window)', view: 'track window', wait: 320 });
    if (!await shown(ctx, '#trackWinInstr')) await ctx.m.click(rowSel(p.track) + ' .ltname', { desc: 'track header (track window)', wait: 320 });
    await ctx.m.click('#trackWinInstr', { desc: 'Replace instrument…', view: 'instrument popover', wait: 300 });
  }
  await waitUi(ctx);
  await instrumentsReady(ctx);
  const bh = () => ctx.page.evaluateHandle((w) => { const bs = [...document.querySelectorAll('#swatchPop .instrlist button')];
    return bs.find(b => b.textContent === w || b.textContent.startsWith(w + ' (')) || null; }, p.instrument).then(x => x.asElement());
  if (!await bh()) throw new NoUi('instrument not in the list: ' + p.instrument);
  await ctx.m.click(bh, { desc: 'instrument' });
  await waitUi(ctx);
};

D.addMidiFromAudio = async (ctx, p, rec) => {
  if (p.file) {
    const mode = p.shape === 'chords' ? 'chords' : (p.mode || 'melody');
    if (!['melody', 'bass', 'polyphonic', 'chords', 'drums'].includes(mode)) throw new NoUi('To MIDI mode ' + mode + ' not in UI');
    await ensureRef(ctx, p.file, p);
    if (p.insertSection) await selectSection(ctx, p.insertSection);
    await openMenu(ctx, '#refMakeMenu', 'Make');
    if (await ev(ctx, () => document.querySelector('#refMidiMode').value) !== mode) await ctx.m.select('#refMidiMode', mode, { desc: 'To MIDI mode' });
    await midiFields(ctx, p);
    const into = p.insertTrack === undefined ? '' : ((await trackOf(ctx, p.insertTrack)) || {}).name;
    if (await ev(ctx, () => document.querySelector('#refMidiInto').value) !== into) {
      if (!await ev(ctx, (n) => [...document.querySelector('#refMidiInto').options].some(o => o.value === n), into)) throw new NoUi('insertTrack is no MIDI track: ' + p.insertTrack);
      await ctx.m.select('#refMidiInto', into, { desc: 'into track' });
    }
    await refButton(ctx, '#refMidiBtn', 'To MIDI');
    return;
  }
  const st = await stateOf(ctx);
  const tr = (st.trackList || []).find(t => t.index === p.track);
  const cl = tr && (tr.clips || []).find(c => Math.abs(c.start - (p.start || 0)) < 0.05);
  if (!cl) throw new NoUi('transcribe a range: only whole clips (♪ on a clip)');
  await clickClipButton(ctx, p.track, cl.name, p.shape === 'chords' ? 'Transcribe as played chords' : 'Transcribe to MIDI', 'transcribe ♪');
  await waitUi(ctx, 120000);
};

// ── Feedback (criterion 6) ────────────────────────────────────────────
async function inView (ctx, sel) {
  return ev(ctx, (s) => {
    const e = document.querySelector(s);
    if (!e || !e.textContent.trim()) return { shown: false };
    const r = e.getBoundingClientRect();
    return { shown: true, inView: r.bottom > 0 && r.top < innerHeight && r.height > 0, top: Math.round(r.top) };
  }, sel);
}
const toastFb = async (ctx, p, rec, re) => ({ where: 'status line', visible: re.test(rec.toast || ''), transient: true, text: (rec.toast || '').slice(0, 120) });
// Results are in the analysis panel (right column): new entry at the top, in view?
const panelFb = async (ctx, p, rec) => {
  const r = await ev(ctx, () => {
    const e = document.querySelector('#aList .res.new');
    if (!e) return { shown: false };
    const b = e.getBoundingClientRect(), l = document.querySelector('#aList').getBoundingClientRect();
    return { shown: true, id: e.querySelector('.rh .dim').textContent.split(' ')[0], inView: b.top < Math.min(innerHeight, l.bottom) - 20 && b.bottom > l.top && b.height > 0 };
  });
  const fresh = r.shown && r.id !== ctx.lastResultId;
  if (fresh) ctx.lastResultId = r.id;
  return { where: 'analysis panel', visible: fresh && !!r.inView, persistent: true, shownOffscreen: fresh && !r.inView, error: fresh ? undefined : 'no new result' };
};
const F = {};
for (const op of ['analyze', 'detectTempo', 'detectKey', 'analyzeStructure', 'findRepeats', 'compareVoice', 'compareDrums', 'matchSound', 'tuneSound',
                  'describeLayers', 'compareReference', 'describeVoice', 'describeTimbre', 'describeDrums', 'compareStems', 'audioToMidi',
                  'compareClasses', 'compareSeparated', 'splitLayer'])
  F[op] = panelFb;
F.render = (ctx, p, rec) => toastFb(ctx, p, rec, /rendered|exported/);
F.renderStems = F.render;
F.renderBatch = (ctx, p, rec) => toastFb(ctx, p, rec, /batch/);
F.separateStems = (ctx, p, rec) => toastFb(ctx, p, rec, /stem|separat/);

// ── Follow-up files: what the agent wrote lies under its path afterwards ──
// A real separation takes about 9 GB: only one heavy job on the machine (the
// lock of tests/run.sh) and only with that much memory free
async function heavyLock () {
  const lock = spawn('flock', [process.env.UNIDAW_HEAVY_LOCK || '/tmp/unidaw-heavy.lock', 'sh', '-c', 'echo locked; cat'],
                     { stdio: ['pipe', 'pipe', 'inherit'] });
  await new Promise((ok, no) => { lock.stdout.once('data', ok); lock.once('error', no); lock.once('exit', c => no(new Error('flock: exit ' + c))); });
  const freeGb = () => Number(/MemAvailable:\s+(\d+)/.exec(fs.readFileSync('/proc/meminfo', 'utf8'))[1]) / 1048576;
  while (freeGb() < 11) await sleep(5000);
  return () => lock.stdin.end();
}

async function fileFixup (ctx, op, p, rec) {
  if (op.op === 'separateStems') {
    // Nobody reads the folder: no need to separate
    if (p.dir && !ctx.plan.some(o => o.seq > op.seq && JSON.stringify(o.params).includes(op.params.dir + '/'))) return;
    const src = p.dir && ctx.material && path.join(ctx.material, 'runs', ctx.run, path.basename(p.dir));
    if (src && fs.existsSync(src)) {
      fs.mkdirSync(p.dir, { recursive: true });
      for (const f of fs.readdirSync(src)) if (!fs.existsSync(path.join(p.dir, f))) fs.symlinkSync(fs.realpathSync(path.join(src, f)), path.join(p.dir, f));
      rec.fixup = 'stems from the material folder';
      return;
    }
    // Files of this run (its own renders): separate them like the agent did
    const release = await heavyLock();
    let r;
    try {
      r = await ctx.api('separateStems', p);
      while (r.ok && r.job && (r.status || 'running') === 'running') r = await ctx.api('jobStatus', { job: r.job, wait: 5 });
    } finally { release(); }
    rec.fixup = 'API separateStems: ' + (r.ok ? r.status : r.error);
    return;
  }
  if (['render', 'renderStems', 'renderBatch', 'exportMidi'].includes(op.op) && (p.file || p.dir)) {
    const r = await ctx.api(op.op, p);
    rec.fixup = 'API ' + op.op + ' to the agent path: ' + (r.ok !== false ? 'ok' : r.error);
  }
  if (op.op === 'saveRecipe' || op.op === 'rateRecipe') {
    const ui = rec.sent.find(s => s.op === op.op && s.result && s.result.ok);
    if (!ui) { const r = await ctx.api(op.op, p); rec.fixup = 'API ' + op.op + ': ' + (r.ok !== false ? 'ok' : r.error); }
  }
}

// Ops that cannot be undone (tree): check, else align via the API
const NU = {};
NU.treeNote = async (ctx, op, p, rec) => {
  const id = p.node ?? (await ctx.api('treeState', {})).current;
  const t = await ctx.api('treeState', {});
  const n = (t.nodes || []).find(x => x.id === id) || {};
  // Expectation as in the backend: append appends with a line break
  const before = rec.noteBefore;
  if (n.note && (n.note === p.text || (p.append && n.note.endsWith('\n' + p.text)))) return null;
  rec.fixup = 'treeNote via API';
  return ctx.api('treeNote', p);
};
NU.treeOpen = async (ctx, op, p) => {
  const t = await ctx.api('treeState', {});
  if (t.ok && t.projectDir && t.projectDir.replace(/\/$/, '') === p.dir.replace(/\/$/, '')) return { ok: true, node: t.current };
  await ctx.api('treeClose', {});
  return ctx.api('treeOpen', p);
};
NU.treeLabel = async (ctx, op, p) => {
  const t = await ctx.api('treeState', {});
  const n = (t.nodes || []).find(x => x.id === p.node) || {};
  return n.label === p.label ? null : ctx.api('treeLabel', p);
};
NU.treeSeed = async (ctx, op, p, rec) => {
  let t = await ctx.api('treeState', {});
  if (t.ok && t.projectDir && t.projectDir.replace(/\/$/, '') !== p.dir.replace(/\/$/, '')) { await ctx.api('treeClose', {}); t = { ok: false }; }
  if (!t.ok) return ctx.api('treeSeed', p);
  if (p.file && p.dir.startsWith(ctx.out + '/')) {
    // The UI starts without the seed file: the same folder again, with it
    await ctx.api('treeClose', {});
    for (const f of fs.readdirSync(p.dir)) if (/^(tree\.json|node-\d+(\.base)?\.tracktionedit)$/.test(f)) fs.rmSync(path.join(p.dir, f));
    return ctx.api('treeSeed', { ...p, keepOpen: true });
  }
  const n = (t.nodes || []).find(x => x.id === t.current) || {};
  if (p.label && n.label !== p.label) await ctx.api('treeLabel', { node: t.current, label: p.label });
  return { ok: true, node: t.current };
};
NU.treeBranch = async (ctx, op, p, rec, okMut) => {
  const b = okMut.find(s => s.op === 'treeBranch');
  if (!b) return ctx.api('treeBranch', p);
  const t = await ctx.api('treeState', {});
  const n = (t.nodes || []).find(x => x.id === b.result.node) || {};
  if (p.label && n.label !== p.label) await ctx.api('treeLabel', { node: b.result.node, label: p.label });
  return b.result;
};
NU.treeCheckout = async (ctx, op, p) => {
  const t = await ctx.api('treeState', {});
  return t.current === p.node ? { ok: true, node: p.node } : ctx.api('treeCheckout', p);
};
NU.treeTerminate = async (ctx, op, p) => {
  const t = await ctx.api('treeState', {});
  const n = (t.nodes || []).find(x => x.id === p.node) || {};
  return (n.status === 'terminated') === (p.on !== false) ? { ok: true } : ctx.api('treeTerminate', p);
};
NU.treeFavorite = async (ctx, op, p) => {
  const t = await ctx.api('treeState', {});
  const n = (t.nodes || []).find(x => x.id === p.node) || {};
  return n.favorite ? { ok: true } : ctx.api('treeFavorite', p);
};

module.exports = Object.assign(D, { NoUi, feedback: F, fileFixup, nonUndoableFix: NU, trackNamesToIndex });

// Check values the state does not show: parameters after dragging
module.exports.verify = {
  setParameter: async (ctx, p, op) => {
    const lp = await ctx.api('listParameters', { plugin: p.plugin });
    const out = [];
    for (const want of ((op.result || {}).set || [])) {
      if (want.kind === 'choice') {
        const st = (lp.settings || []).find(x => x.name === want.name);
        if (st && String(st.value) !== String(want.value)) out.push(want.name + ': ' + st.value + ' ≠ ' + want.value);
        continue;
      }
      const got = (lp.parameters || []).find(x => x.name === want.name);
      if (got && typeof want.value === 'number' && Math.abs(got.value - want.value) > 0.004)
        out.push(want.name + ': ' + (got.text || got.value) + ' ≠ ' + (want.text || want.value) + ' (slider ' + got.value.toFixed(4) + ' vs ' + want.value.toFixed(4) + ')');
    }
    return out;
  },
};

// applyRecipe is not an undo step (creates branch/modules): if it worked in the UI,
// its result counts — otherwise once via the API
module.exports.nonUndoableFix.applyRecipe = async (ctx, op, p, rec, okMut) => {
  const u = okMut.find(s => s.op === 'applyRecipe');
  return u ? u.result : ctx.api('applyRecipe', p);
};

// Every guide and every place in the Flow UI (guides_all_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) and walks
//   guides: each bundled guide (dawd/guides) — its test project opens in a
//     fresh folder, the guide starts, and per step the highlight is followed
//     like a user would: while the target is hidden the lit opener (tab, A
//     button, menu, "Show <panel>", ⋯) is clicked, until the target itself
//     is lit; then the step is checked and skipped with guideNext. A step
//     whose later steps need what it does runs that op through the API
//     (prep, passed in as JSON).
//   places: each place of guidePlaces as an agent's one-step guide in the
//     test project agent-highlight (track, plugin, from, section filled in), resolved
//     the same way; with --closed also with its panel closed by the view
//     ("Show <panel>" in the box).
// A step passes when the lit element is the target, has a box, lies inside
// the window, is not covered at its centre (the guide box included), and
// the selector matches one shown element.
//   node tests/guides_all_check.js --port <port> --spec <file.json> [--phone] [--overload] [--shot <dir> [--shot-all]]
// --overload: the overload bar shows all the time (no audio device needed)
// spec: {guides: [{name, testProject, steps: [{target, prep?: [[op, params] | ['click'] | ['ui', js]], skip?: why}]}],
//        places: [{name, component, track?, plugin?, from?, section?, prep?: [['ui', js] | ['dblclick', selector]]}], placeProject, dir}
// Output: one JSON line {guides: {name: [step results]}, places: {...}, closed: {...}, errors}
const { chromium } = require('playwright');
const fs = require('fs');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const shotAll = args.includes('--shot-all');   // a screenshot of every step, not only the failing ones
const phone = args.includes('--phone');
const overload = args.includes('--overload');
const spec = JSON.parse(fs.readFileSync(arg('spec'), 'utf8'));

// What the page shows for the current step: the target, the lit element,
// the box texts and whether the target is fit to click
const look = () => {
  const g = typeof guide !== 'undefined' ? guide : null;
  const out = { step: g ? g.step : null, done: g ? !!g.done : null };
  if (!g || g.done) return out;
  const name = (el) => !el ? '' : el.id ? '#' + el.id
    : (el.tagName.toLowerCase() + (el.className && typeof el.className === 'string' ? '.' + el.className.trim().split(/\s+/).join('.') : '')
       + (el.dataset.tab ? '[tab=' + el.dataset.tab + ']' : '') + (el.dataset.name ? '[name=' + el.dataset.name + ']' : ''));
  let all = [];
  try { all = g.target ? [...document.querySelectorAll(g.target)] : []; } catch (e) { out.badSelector = true; }
  const vis = all.filter(el => el.getClientRects().length > 0);
  const want = all[0] || null;
  const hi = document.querySelector('.guideHi');
  out.target = g.target;
  out.matches = all.length;
  out.shownMatches = vis.length;
  out.shown = !!want && want.getClientRects().length > 0;
  out.lit = name(hi);
  out.litIsTarget = !!hi && hi === want;
  out.missing = getComputedStyle($('#guideMissing')).display !== 'none' ? $('#guideMissing').textContent : '';
  out.showBtn = getComputedStyle($('#guideShowBtn')).display !== 'none' ? $('#guideShowBtn').textContent : '';
  out.box = getComputedStyle($('#guideBox')).display !== 'none';
  out.coveredHint = getComputedStyle($('#guideCovered')).display !== 'none' ? $('#guideCovered').textContent : '';
  // the box itself keeps clear of the lit element
  const hb = document.querySelector('.guideHi');
  if (hb && out.box) {
    const a = hb.getBoundingClientRect(), b = $('#guideBox').getBoundingClientRect();
    out.boxOverlaps = a.width > 0 && a.height > 0 && !(a.right <= b.left || a.left >= b.right || a.bottom <= b.top || a.top >= b.bottom);
  }
  // on a narrow screen a top bar control sits in the ⋯ menu: its entry there
  // is the place to show
  out.foldEntry = !!hi && !!want && !!want.id && !!hi.closest('#moreMenu') && hi.dataset.for === want.id;
  if (hi) {
    const r = hi.getBoundingClientRect();
    out.rect = [Math.round(r.left), Math.round(r.top), Math.round(r.width), Math.round(r.height)];
    // the part the user sees: cut to the window and the panels that scroll
    // it (a track row wider than the phone, the tall piano roll grid)
    let l = Math.max(r.left, 0), t = Math.max(r.top, 0), rt = Math.min(r.right, innerWidth), b = Math.min(r.bottom, innerHeight);
    for (let c = hi, p = hi.parentElement; p && p !== document.body && getComputedStyle(c).position !== 'fixed'; c = p, p = p.parentElement) {
      const s = getComputedStyle(p);
      if (s.overflowX === 'visible' && s.overflowY === 'visible') continue;
      const q = p.getBoundingClientRect();
      l = Math.max(l, q.left); t = Math.max(t, q.top); rt = Math.min(rt, q.right); b = Math.min(b, q.bottom);
    }
    out.part = [Math.round(l), Math.round(t), Math.round(rt - l), Math.round(b - t)];
    out.inView = rt - l >= 4 && b - t >= 4;
    const cx = Math.min(Math.max((l + rt) / 2, 0), innerWidth - 1), cy = Math.min(Math.max((t + b) / 2, 0), innerHeight - 1);
    // covered: what is at the centre (an SVG part or a child counts as the target)
    const at = document.elementFromPoint(cx, cy);
    out.atCentre = name(at);
    out.covered = !at || !(hi === at || hi.contains(at) || at.contains(hi)) ? true : false;
    // the shade's hole is around the lit element
    const sh = $('#guideShade');
    out.shade = getComputedStyle(sh).display !== 'none';
  }
  return out;
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], guides: {}, places: {}, closed: {}, popout: {}, phone };
  let page = null, ctx = null, label = '', token = '';
  // Every position poll reports an overload to the page
  const overloaded = async (pg) => {
    if (!overload) return;
    await pg.evaluate(() => {
      const show = showOverload;
      window.showOverload = () => show({ active: true, mutedSeconds: 5 });
      window.showOverload();
    });
    await pg.waitForSelector('#overloadBar:not(.hide)', { timeout: 5000 });
  };
  // Each guide and place starts in a fresh browser (default view): the page
  // saves its layout when it unloads, so a reload would keep what an earlier
  // guide changed
  const fresh = async () => {
    if (ctx) await ctx.close().catch(() => {});
    ctx = await browser.newContext(phone ? { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true }
                                         : { viewport: { width: 1366, height: 768 } });
    page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(label + ': ' + String(e).split('\n')[0]));
    page.on('dialog', d => d.dismiss().catch(() => {}));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { state: 'attached', timeout: 30000 });
    token = await page.evaluate(() => document.querySelector('meta[name="dawd-token"]').content);
    await overloaded(page);
    await page.waitForTimeout(300);
  };
  // Commands go from here, not through page.evaluate: an evaluate that waits
  // for a long command (openTestProject under load) failed once with
  // "Resulting promise was garbage collected". A reply that carries the guide
  // goes to the page like api() in flow.html does it.
  const call = async (op, params, pg = page) => {
    const res = await fetch(`http://127.0.0.1:${port}/command`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'Authorization': 'Bearer ' + token },
      body: JSON.stringify({ op, ...(params || {}) }) });
    const j = await res.json();
    if (j.guide !== undefined) await pg.evaluate(g => showGuide(g), j.guide);
    return j;
  };
  // Redraw the page (refresh waits for treeState: once more if that
  // evaluate is lost like above — a redraw twice does no harm)
  const redraw = async (pg = page) => {
    try { await pg.evaluate(() => refresh()); }
    catch (e) { if (!/garbage collected/.test(String(e))) throw e; await pg.evaluate(() => refresh()); }
  };
  // Wait until the page has no command of its own in flight: a click that
  // opens a panel through a command (settings: audioSettings, then mackie)
  // shows it only after the reply — under load later than the next look
  const settle = async (pg, ms) => {
    await pg.waitForFunction(() => ![...busyOps.values()].some(b => !POLL_OPS.has(b.op)), null,
                             { timeout: Math.max(ms, 1), polling: 100 }).catch(() => {});
  };
  try {
    await fresh();
    // Close what a click left open (popovers, menus, dialogs) without the
    // guide: Escape, then the open <details>/<dialog>
    const tidy = () => page.evaluate(() => {
      document.querySelectorAll('dialog[open]').forEach(d => { try { d.close(); } catch (e) {} });
    });

    // Follow the highlight of the current step until its target is lit;
    // returns the record of the step
    const resolve = async (label, stepNo, opts = {}) => {
      const pg = opts.page || page;
      const rec = { step: stepNo + 1, clicks: [] };
      const end = Date.now() + (opts.timeout || 8000);
      let st = null;
      while (Date.now() < end) {
        await settle(pg, Math.min(5000, end - Date.now()));
        st = await pg.evaluate(look);
        // a state step that already holds is skipped at once (latch on,
        // transport stopped)
        if (st.done || st.step > stepNo) {
          const s = await call('guideState', {}, pg);
          const all = (s.guide || s.ended || {}).steps || [];
          if (all[stepNo] && all[stepNo].status === 'done') return { step: stepNo + 1, settled: true, bad: [] };
        }
        if (st.step !== stepNo || st.done) { await pg.waitForTimeout(150); continue; }
        if ((st.shown && st.litIsTarget) || st.foldEntry) break;
        // the box says a popover lies over the lit control: close it like a
        // user (Escape closes popovers)
        if (st.coveredHint && st.covered && rec.clicks.length < 6) {
          await pg.keyboard.press('Escape');
          rec.clicks.push('Esc (' + st.coveredHint.slice(0, 60) + ')');
          await pg.waitForTimeout(400);
          continue;
        }
        // an opener or the folded tab is lit: click it like a user
        if (st.lit && !st.litIsTarget && rec.clicks.length < 6) {
          const before = st.lit;
          try {
            // the box says how: an opener that needs a double-click (clip
            // into the piano roll or the audio editor)
            // (the whole timeline is lit for "double-click a MIDI clip": take a clip in it, not its middle)
            const clip = pg.locator('#linearPane.guideHi .ltrow[data-type="midi"] .clip').first();
            if (/double-click a MIDI clip/i.test(st.missing) && await clip.count()) await clip.dblclick({ timeout: 2000 });
            else if (/double-click/i.test(st.missing)) await pg.dblclick('.guideHi', { timeout: 2000 });
            else await pg.click('.guideHi', { timeout: 2000 });
            rec.clicks.push(before);
          } catch (e) {
            rec.clicks.push(before + ' (not clickable: ' + String(e).split('\n')[0].slice(0, 120) + ')');
          }
          await pg.waitForTimeout(400);
          continue;
        }
        if (st.showBtn && rec.clicks.length < 6) {
          try {
            await pg.click('#guideShowBtn', { timeout: 2000 });
            rec.clicks.push('Show:' + st.showBtn);
          } catch (e) {
            rec.clicks.push('Show:' + st.showBtn + ' (not clickable: ' + String(e).split('\n')[0].slice(0, 120) + ')');
          }
          await pg.waitForTimeout(400);
          continue;
        }
        await pg.waitForTimeout(300);
      }
      // let the scroll into view settle, then look once more
      await pg.waitForTimeout(250);
      st = await pg.evaluate(look);
      Object.assign(rec, st, { step: stepNo + 1 });
      const bad = [];
      if (st.badSelector) bad.push('selector is no valid CSS');
      if (st.foldEntry) {
        if (!/⋯ menu/.test(st.missing)) bad.push('entry in ⋯ lit, the box does not say so');
      } else if (!st.shown) bad.push('target never shown');
      else if (!st.litIsTarget) bad.push('lit is not the target');
      else {
        if (!st.inView) bad.push('highlight outside the window');
        // a popover the user left open over it: the box has to say so
        if (st.covered && !st.coveredHint) bad.push('highlight covered by ' + st.atCentre);
        if (!st.shade) bad.push('no shade');
      }
      // several matches light the first one ("the first ramp"); wrong only
      // when that one is hidden and another shows
      if (!st.shown && st.shownMatches > 0) bad.push('first match hidden, ' + st.shownMatches + ' other shown');
      if (!st.box) bad.push('no guide box');
      // a redraw of the timeline alone (targets of a lane loaded, zoom) puts
      // new elements there: lit at once, not only at the next position poll
      if (!bad.length && st.litIsTarget) {
        const lost = await pg.evaluate(() => {
          const el = document.querySelector('.guideHi');
          if (!el || !el.closest('#linearTracks') || !lastState || !lastState.ok) return false;
          renderLinear(lastState);
          return document.querySelector('.guideHi') !== document.querySelector(guide.target);
        });
        if (lost) bad.push('not lit after a redraw of the timeline');
      }
      rec.bad = bad;
      if (shot && (bad.length || shotAll)) {
        await pg.screenshot({ path: `${shot}/agent-daw-highlighting-${label}-${stepNo + 1}${phone ? '-phone' : ''}.png` }).catch(() => {});
      }
      return rec;
    };

    // ---- guides
    for (const g of spec.guides) {
      const recs = [];
      out.guides[g.name] = recs;
      label = g.name;
      try {
        await call('guideStop');
        await call('treeClose');
        await fresh();
        if (g.testProject) {
          const r = await call('openTestProject', { name: g.testProject, dir: spec.dir + '/' + g.name + '-' + Date.now() });
          if (!r.ok) { recs.push({ bad: ['test project: ' + r.error] }); continue; }
          await page.evaluate(ts => { for (const t of ts) autoOpen.add(t); }, r.openAutomation || []);
          if (!r.guide || r.guide.name !== g.name) await call('guideStart', { name: g.name });
        } else {
          await call('guideStart', { name: g.name });
        }
        await redraw();
        for (let i = 0; i < g.steps.length; i++) {
          process.stderr.write(`${g.name} ${i + 1}\n`);
          // a step whose target only an agent's answer or another window
          // brings: named in the spec with the reason, skipped
          const rec = g.steps[i].skip ? { step: i + 1, skipped: g.steps[i].skip, bad: [] } : await resolve(g.name, i);
          recs.push(rec);
          // what later steps need: an op through the API, a click on the
          // target (a look-only step the user does by hand) or UI code
          for (const [op, params] of g.steps[i].prep || []) {
            try {
              // (a click in code: on the phone the control may sit in ⋯)
              if (op === 'click') await page.evaluate(sel => document.querySelector(sel).click(), g.steps[i].target);
              else if (op === 'ui') await page.evaluate(params);
              else {
                const r = await call(op, params);
                if (!r.ok) rec.bad.push('prep ' + op + ': ' + r.error);
              }
            } catch (e) {
              rec.bad.push('prep ' + op + ': ' + String(e).split('\n')[0].slice(0, 160));
            }
            await page.waitForTimeout(300);
          }
          // skip on (a prep op may have done the step already)
          const s = await call('guideState');
          if (s.guide && s.guide.step === i) await call('guideNext');
          await tidy();
          await redraw();
        }
      } catch (e) {
        recs.push({ bad: ['exception: ' + String(e).split('\n')[0]] });
      }
    }

    // ---- places
    if (spec.places && spec.places.length) {
      await call('guideStop');
      await call('treeClose');
      const r = await call('openTestProject', { name: spec.placeProject, dir: spec.dir + '/places-' + Date.now() });
      if (!r.ok) out.errors.push('place project: ' + r.error);
      await redraw();
      await call('guideStop');
      for (const p of spec.places) {
        label = 'place ' + p.name;
        await fresh();
        const step = { place: p.name, text: 'Place ' + p.name };
        for (const k of ['track', 'plugin', 'from', 'section']) if (p[k]) step[k] = p[k];
        // what the place needs first: a reference, a clip open in the piano roll
        for (const [op, arg] of p.prep || []) {
          if (op === 'ui') await page.evaluate(arg);
          else if (op === 'dblclick') await page.dblclick(arg, { timeout: 3000 }).catch(e => out.errors.push(p.name + ' prep: ' + String(e).split('\n')[0]));
          await page.waitForTimeout(300);
        }
        const s = await call('guideStart', { title: 'Where: ' + p.name, steps: [step] });
        if (!s.ok) { out.places[p.name] = { bad: ['guideStart: ' + s.error] }; continue; }
        await redraw();
        out.places[p.name] = await resolve('place-' + p.name, 0);
        await tidy();
        // the same place with its panel closed by the view: the box names
        // the panel and "Show <panel>" brings it back
        if (p.component && !phone) {
          await call('guideStart', { title: 'Where: ' + p.name, steps: [step] });
          await page.evaluate(c => { closeComponent(c); refresh(); }, p.component);
          await page.waitForTimeout(500);
          const before = await page.evaluate(look);
          const rec = await resolve('closed-' + p.name, 0);
          rec.closedMissing = before.missing;
          rec.closedShow = before.showBtn;
          if (!before.showBtn && !before.lit) rec.bad.push('closed panel: no Show button and nothing lit (' + before.missing + ')');
          out.closed[p.name] = rec;
          await tidy();
        }
        await call('guideStop');
      }

      // A panel in a pop-out window: the main window's box names the window,
      // the pop-out lights the control (first place of each component)
      if (!phone) {
        const seen = new Set();
        for (const p of spec.places) {
          // (a place that needs a clip open or a reference first is left out:
          // that state is per window)
          if (!p.component || p.prep || seen.has(p.component === 'mixer' ? 'routing' : p.component)) continue;
          seen.add(p.component === 'mixer' ? 'routing' : p.component);
          label = 'popout ' + p.name;
          await fresh();
          const step = { place: p.name, text: 'Place ' + p.name };
          for (const k of ['track', 'plugin', 'from', 'section']) if (p[k]) step[k] = p[k];
          let pop = null;
          const rec = { bad: [] };
          try {
            const popP = page.waitForEvent('popup', { timeout: 5000 });
            await page.evaluate(c => popOutComponent(c), p.component);
            pop = await popP;
            await pop.waitForSelector('#audioBtn', { state: 'attached', timeout: 30000 });
            // (the script sits at the end of the page: #audioBtn is there
            // before refresh() is)
            await pop.waitForLoadState('domcontentloaded');
            await overloaded(pop);
            await call('guideStart', { title: 'Where: ' + p.name, steps: [step] });
            await redraw();
            await redraw(pop);
            Object.assign(rec, await resolve('popout-' + p.name, 0, { page: pop }));
            const main = await page.evaluate(look);
            rec.mainMissing = main.missing;
            if (!/another window/.test(main.missing || '')) rec.bad.push('main window does not name the pop-out: ' + JSON.stringify(main.missing));
          } catch (e) {
            rec.bad.push('exception: ' + String(e).split('\n')[0]);
          }
          out.popout[p.name] = rec;
          await call('guideStop');
          if (pop) await pop.close().catch(() => {});
        }
      }
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

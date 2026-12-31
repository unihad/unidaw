// Small click targets (click_targets_flow in run_tests.py). Opens the UI of a
// running unidaw instance in headless Chromium (playwright, NODE_PATH) at
// 1366x768 with the test project "click-targets" open:
// - node names are 24 px high; the indented name "Darker bass idea" is not
//   cut, its "⋯" sits on the line below;
// - the mark +1 on "Riff 2" takes clicks on 24 x 24 px and selects "Riff";
// - the buttons of the narrow clip "Hit C" stand in the free room left of it
//   and cover no clip;
// - a double-click on ⤓ (render) of the selected "Riff 2" opens the MIDI editor
//   and sends no render or duplicateClip; a single click on ⧉ sends one
//   duplicateClip, Enter on the focused ⧉ one more;
// - track, section and plugin names, tempo tag, + Sub, + Mark, plugin ×,
//   parameter values, "Whole" of the reference and the colour swatches are
//   24 px (up to their edges), the section and Marks rows no taller
//   than their lanes;
// - in a low window a clip reached with the arrow keys and a track name
//   scrolled into view stand below the sticky ruler and section row.
//   node tests/click_targets_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.setDefaultTimeout(10000);
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    await page.goto(url);
    await page.waitForSelector('.clip[data-name="Riff 2"]', { timeout: 30000 });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(800);

    // Song tree: every name 24 px high, the indented one whole with "⋯" below it
    out.tree = await page.evaluate(() => {
      const labels = [...document.querySelectorAll('#tree .node .nlabel')];
      const n3 = document.querySelector('.node[data-node="3"]');
      const l = n3.querySelector('.nlabel').getBoundingClientRect(), m = n3.querySelector('.nmore').getBoundingClientRect();
      const ind = n3.querySelector('.nlabel').getBoundingClientRect().left - document.querySelector('.node[data-node="1"] .nlabel').getBoundingClientRect().left;
      return { heights: labels.map(x => Math.round(x.getBoundingClientRect().height)),
               cut: n3.querySelector('.nlabel').scrollWidth > n3.querySelector('.nlabel').clientWidth,
               moreBelow: m.top >= l.bottom - 1, indented: ind > 8 };
    });
    await shot('click-targets-1366.png');

    // +1 on Riff 2: 24 x 24 px that take the click, then it selects Riff
    out.under = await page.evaluate(() => {
      const b = document.querySelector('.clip[data-name="Riff 2"] .cunder'); const r = b.getBoundingClientRect();
      const cx = r.left + r.width / 2, cy = r.top + r.height / 2;
      const pts = [[-11, -11], [11, -11], [-11, 11], [11, 11]].map(([dx, dy]) => document.elementFromPoint(cx + dx, cy + dy));
      return { w: Math.round(r.width), h: Math.round(r.height), corners: pts.every(t => t && t.closest('.cunder') === b) };
    });
    await page.click('.clip[data-name="Riff 2"] .cunder');
    await page.waitForTimeout(400);
    out.under.selects = await page.evaluate(() => selectedClip && selectedClip.name);

    // Narrow clip Hit C: its buttons in the free room on the left, over no clip
    await page.evaluate(() => { selectedClip = null; renderLinear(lastState); });
    await page.click('.clip[data-name="Hit C"]');
    await page.waitForTimeout(500);
    out.beside = await page.evaluate(() => {
      const c = document.querySelector('.clip[data-name="Hit C"]'); const bar = c.nextElementSibling;
      if (!c.classList.contains('sel') || !bar || !bar.classList.contains('beside')) return { shown: false };
      const br = bar.getBoundingClientRect(), cr = c.getBoundingClientRect();
      const over = [...document.querySelectorAll('.clip')].filter(o => { const q = o.getBoundingClientRect();
        return q.left < br.right - 1 && q.right > br.left + 1 && q.top < br.bottom - 1 && q.bottom > br.top + 1; }).map(o => o.dataset.name);
      return { shown: getComputedStyle(bar).display === 'flex', left: br.right <= cr.left, over };
    });
    await shot('click-targets-narrow-1366.png');

    // Riff 2 selected: a double-click on ⤓ opens the MIDI editor, no button acts
    await page.evaluate(() => { const c = document.querySelector('.clip[data-name="Riff 2"]');
      selectedClip = { track: +c.dataset.track, name: 'Riff 2' }; renderLinear(lastState); });
    await page.waitForTimeout(300);
    const q = page.locator('.clip.sel[data-name="Riff 2"] .clbtns button[title^="Render this clip"]');
    let k = sent.length;
    await q.dblclick();
    await page.waitForTimeout(800);
    out.dbl = { ops: sent.slice(k), editor: await page.evaluate(() => !!prEdit && prEdit.name) };
    // A single click on ⧉ still copies (once), Enter on the focused ⧉ too
    await page.evaluate(() => { const c = document.querySelector('.clip[data-name="Riff 2"]');
      selectedClip = { track: +c.dataset.track, name: 'Riff 2' }; renderLinear(lastState); });
    await page.waitForTimeout(300);
    k = sent.length;
    await page.locator('.clip.sel[data-name="Riff 2"] .clbtns button[title^="Duplicate"]').click();
    await page.waitForTimeout(800);
    out.click = sent.slice(k);
    await page.evaluate(() => { const c = document.querySelector('.clip[data-name="Riff 2"]');
      selectedClip = { track: +c.dataset.track, name: 'Riff 2' }; renderLinear(lastState); });
    await page.waitForTimeout(300);
    k = sent.length;
    await page.locator('.clip.sel[data-name="Riff 2"] .clbtns button[title^="Duplicate"]').focus();
    await page.keyboard.press('Enter');
    await page.waitForTimeout(100);
    out.enter = sent.slice(k);

    // Names, tags and values: 24 px, clickable up to their edges
    await page.evaluate(() => { selectedClip = null; renderLinear(lastState); });
    await page.evaluate(() => showComponent('routing'));   // the MIDI editor is in front
    await page.click('#routing .slot[data-name="4OSC"] .sname');
    await page.click('#dvAll');   // the built-in view is in front
    await page.waitForSelector('#routing .param input.pval', { timeout: 10000 });
    await page.waitForTimeout(500);
    const measure = sels => page.evaluate(sels => Object.fromEntries(Object.entries(sels).map(([name, sel]) => {
      const el = [...document.querySelectorAll(sel)].find(e => e.getClientRects().length && (name !== 'whole' || e.textContent === 'Whole'));
      if (!el) return [name, null];
      el.scrollIntoView({ block: 'nearest', inline: 'nearest' });
      const r = el.getBoundingClientRect();
      // the middle of each edge (buttons and swatches are round)
      const hit = [[r.width / 2, 1], [r.width / 2, r.height - 1], [1, r.height / 2], [r.width - 1, r.height / 2]].map(([x, y]) => document.elementFromPoint(r.left + x, r.top + y));
      return [name, { w: Math.round(r.width * 10) / 10, h: Math.round(r.height * 10) / 10, hit: hit.every(t => t && (t === el || el.contains(t))) }];
    })), sels);
    out.targets = await measure({ track: '.ltrow[data-name="Keys"] .ltname', section: '.section .secname', tempo: '.section .sectempo',
      sub: '#subsecBtn', mark: '#songMarkBtn', plugin: '#routing .slot[data-name="4OSC"] .sname', remove: '#routing .slot .rdel',
      value: '#routing .param input.pval', whole: '#refParts button' });
    out.rows = await page.evaluate(() => ['#secRow', '#songMarkRow'].map(s => { const r = document.querySelector(s);
      return [Math.round(r.getBoundingClientRect().height), Math.round(r.querySelector('.ltlane').getBoundingClientRect().height)]; }));
    await shot('click-targets-names-1366.png');
    await page.click('.section .secname');   // the buttons show on the selected section
    await page.waitForSelector('.section.sel');
    await page.click('.section .secbtn[title="Change colour"]');
    await page.waitForSelector('#swatchPop .swatch.custom');
    Object.assign(out.targets, await measure({ swatch: '#swatchPop .swatch', customColour: '#swatchPop .swatch.custom' }));
    await shot('click-targets-colour-1366.png');
    await page.keyboard.press('Escape');

    // Low window: nothing brought into view ends under the sticky rows
    await page.setViewportSize({ width: 1366, height: 560 });
    await page.waitForTimeout(500);
    const below = sel => page.evaluate(sel => { const r = document.querySelector(sel).getBoundingClientRect();
      const x = Math.max(r.left, document.querySelector('#linearRulerRow .ltlabel').getBoundingClientRect().left) + 4;
      const t = document.elementFromPoint(x, r.top + 2);
      return { gap: Math.round(r.top - document.querySelector('#secRow').getBoundingClientRect().bottom), hit: !!t && !!t.closest(sel) }; }, sel);
    await page.evaluate(() => { const sc = document.querySelector('#linearScroll'); sc.scrollTop = sc.scrollHeight; kbdPick(kbdKey(document.querySelector('.clip[data-name="Bass line"]'))); });
    await page.waitForTimeout(400);
    out.scrolled = await page.evaluate(() => document.querySelector('#linearScroll').scrollTop);
    await page.keyboard.press('ArrowUp');
    await page.waitForTimeout(400);
    await page.keyboard.press('ArrowUp');
    await page.waitForTimeout(400);
    out.keyClip = await page.evaluate(() => selectedClip && selectedClip.name);
    out.keyReveal = await below('.clip.sel');
    await shot('click-targets-low-window.png');
    await page.evaluate(() => { const sc = document.querySelector('#linearScroll'); sc.scrollTop = sc.scrollHeight;
      document.querySelector('.ltrow[data-name="Keys"] .ltname').scrollIntoView({ block: 'nearest', inline: 'nearest' }); });
    out.intoView = await below('.ltrow[data-name="Keys"] .ltname');

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('click-targets-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

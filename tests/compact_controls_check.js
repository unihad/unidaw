// Compact controls in popovers and the song tree (compact_controls_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) at 1366x768 with the test project
// "arrange-layout" open and measures the height of every visible button,
// select and text field in the song tree and in each popover (tempo, colour,
// clip, settings, export, recipe). Web Awesome sets ~40 px for them; the
// compact rule of the panels (1.75rem) holds there too.
//   node tests/compact_controls_check.js --port <port> [--shots <dir>]
// Output: one JSON line { tree: {count, max, tall}, pops: {kind: {...}}, errors }
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], pops: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(600);
    await page.evaluate(() => {
      // Visible buttons, selects and text fields below root with their height
      // (check boxes, radios and sliders keep their own size)
      window.__heights = root => {
        const els = [...root.querySelectorAll('button, select, input:not([type=checkbox]):not([type=radio]):not([type=range]):not([type=color]):not([type=hidden])')]
          .filter(el => { const s = getComputedStyle(el); const r = el.getBoundingClientRect();
            return s.display !== 'none' && s.visibility !== 'hidden' && r.width > 0 && r.height > 0; });
        const hs = els.map(el => ({ el: el.tagName.toLowerCase() + (el.id ? '#' + el.id : '') + (typeof el.className === 'string' && el.className.trim() ? '.' + el.className.trim().split(/\s+/).join('.') : ''),
          text: (el.textContent || el.value || '').trim().slice(0, 16), h: Math.round(el.getBoundingClientRect().height * 10) / 10 }));
        return { count: hs.length, max: hs.reduce((m, x) => Math.max(m, x.h), 0), tall: hs.filter(x => x.h > 30) };
      };
    });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(300);

    out.tree = await page.evaluate(() => __heights(document.querySelector('#treePane')));
    // A node in rename: the text field in the tree
    await page.dblclick('#tree .node.current .nlabel').catch(() => {});
    await page.waitForTimeout(200);
    out.treeRename = await page.evaluate(() => { const i = document.querySelector('#treePane input.nrename');
      return i ? Math.round(i.getBoundingClientRect().height * 10) / 10 : null; });
    await page.keyboard.press('Escape');
    await shot('compact-tree-desktop.png');

    const kinds = {
      tempo: () => document.querySelector('.section[data-name="Section 1"] .sectempo').click(),
      colour: () => document.querySelector('.section[data-name="Section 1"] .secbtn').click(),
      clip: () => document.querySelector('.clip[data-name="Chords"] .cprops').click(),
      audio: () => document.querySelector('#audioBtn').click(),
      export: () => document.querySelector('#renderBtn').click(),
      recipe: () => document.querySelector('#recipeSaveBtn').click(),
    };
    for (const [k, fn] of Object.entries(kinds)) {
      await page.evaluate(() => closeSwatches());
      try { await page.evaluate(fn); } catch (e) { out.pops[k] = 'open: ' + String(e).split('\n')[0]; continue; }
      try { await page.waitForSelector(`#swatchPop[data-pop="${k}"]`, { timeout: 20000 }); } catch (e) { out.pops[k] = 'not open'; continue; }
      if (k === 'audio') await page.waitForSelector('#swatchPop select', { timeout: 20000 }).catch(() => {});
      await page.waitForTimeout(300);
      out.pops[k] = await page.evaluate(() => __heights(document.querySelector('#swatchPop')));
      await shot(`compact-pop-${k}-desktop.png`);
    }
    await page.evaluate(() => closeSwatches());

    // Phone size: screenshots of the tree pane and the export popover
    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('compact-phone.png');
      await page.evaluate(() => document.querySelector('#renderBtn').click());
      await page.waitForTimeout(600);
      await shot('compact-pop-export-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

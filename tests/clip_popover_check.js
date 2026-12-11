// Clip popover without the plugin scan (clip_popover_scan_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), opens the popover of an audio clip ("Clip gain"), sets
// "Copy at s" and presses Enter (Apply). The first listPlugins after a start
// scans every plugin for seconds, and the ops of Apply queue behind it — so
// opening the popover and Apply must send no listPlugins. Only the focus on
// "+ effect" loads the catalogue.
//   node tests/clip_popover_check.js --port <port> --track <index> --clip <name> --copy <seconds>
// Output: one JSON line {opsOpen, opsApply, dup, placeholder, opsFocus, effects, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const copy = arg('copy');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body);
    });
    const answers = {};
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rs.request().postData() || '{}'); } catch (e) {}
      try { answers[body.op] = await rs.json(); } catch (e) {}
    });
    const waitAnswer = async (op, ms = 30000) => {
      for (const t0 = Date.now(); Date.now() - t0 < ms && !answers[op]; ) await page.waitForTimeout(100);
      return answers[op];
    };
    const ops = (k) => sent.slice(k).map(s => s.op);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Open the popover of the clip: select it, then the button "Clip gain"
    let k = sent.length;
    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';   // a single lane sits in its track's row
    await page.locator(row + ' .clip.sel .clbtns button[title^="Clip gain"], '
                       + row + ' .clip.sel + .clbtns.beside button[title^="Clip gain"]').first().click();
    await page.waitForSelector('#clipChainAdd', { timeout: 5000 });
    await page.waitForTimeout(500);
    out.opsOpen = ops(k);
    out.placeholder = await page.evaluate(() => document.querySelector('#clipChainAdd').options[0].textContent);

    // Apply: copy at <copy> s
    k = sent.length;
    const field = page.locator('#swatchPop > span', { hasText: /^Copy at s$/ }).locator('xpath=following-sibling::*[1]');
    await field.fill(copy, { timeout: 3000 });
    await page.keyboard.press('Enter');
    out.dup = await waitAnswer('duplicateClip');
    await page.waitForTimeout(300);
    out.opsApply = ops(k);

    // Popover again, focus on "+ effect": now the catalogue loads
    k = sent.length;
    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    await page.locator(row + ' .clip.sel .clbtns button[title^="Clip gain"], '
                       + row + ' .clip.sel + .clbtns.beside button[title^="Clip gain"]').first().click();
    await page.waitForSelector('#clipChainAdd', { timeout: 5000 });
    await page.focus('#clipChainAdd');
    await waitAnswer('listPlugins', 60000);
    await page.waitForTimeout(300);
    out.opsFocus = ops(k);
    out.effects = await page.evaluate(() => [...document.querySelector('#clipChainAdd').options].map(o => o.textContent));
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

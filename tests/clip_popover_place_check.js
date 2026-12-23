// Clip popover: Start and Length together (clip_popover_undo_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), opens the popover of a clip ("Clip name"), fills
// "Start s" and "Length s" and presses Enter (Apply). Both must go out as one
// moveClip {start, length} — one undo step instead of moveClip + trimClip.
//   node tests/clip_popover_place_check.js --port <port> --track <index> --clip <name> --start <s|bar> --length <s|bar>
// Output: one JSON line {ops, sent, answer, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const start = arg('start');
const length = arg('length');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState', 'listPlugins'];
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

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    const btn = 'button[title^="Clip name"]';
    await page.locator(row + ' .clip.sel .clbtns ' + btn + ', ' + row + ' .clip.sel + .clbtns.beside ' + btn).first().click();
    await page.waitForSelector('#clipNameIn', { timeout: 5000 });
    await page.waitForTimeout(300);

    const k = sent.length;
    const field = (label) => page.locator('#swatchPop > span', { hasText: new RegExp('^' + label + '$') }).locator('xpath=following-sibling::*[1]');
    await field('Start s').fill(start, { timeout: 3000 });
    await field('Length s').fill(length, { timeout: 3000 });
    await page.keyboard.press('Enter');
    for (const t0 = Date.now(); Date.now() - t0 < 30000 && !answers.moveClip && !answers.trimClip; ) await page.waitForTimeout(100);
    await page.waitForTimeout(500);
    out.sent = sent.slice(k);
    out.ops = out.sent.map(s => s.op);
    out.answer = answers.moveClip || answers.trimClip || null;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

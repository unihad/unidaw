// Rename a clip in the clip popover (clip_rename_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), selects the clip, opens its popover ("Clip gain"), types a new
// name into Name (#clipNameIn) and presses Enter (Apply).
//   node tests/clip_rename_check.js --port <port> --track <index> --clip <name> --rename <new name>
// Output: one JSON line {field, ops, params, setClip, clips, status, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const rename = arg('rename');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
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

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    await page.locator(row + ' .clip.sel .clbtns button[title^="Clip gain"], '
                       + row + ' .clip.sel + .clbtns.beside button[title^="Clip gain"]').first().click();
    await page.waitForSelector('#clipNameIn', { timeout: 5000 });
    out.field = await page.evaluate(() => document.querySelector('#clipNameIn').value);

    const k = sent.length;
    await page.fill('#clipNameIn', rename);
    await page.keyboard.press('Enter');
    for (const t0 = Date.now(); Date.now() - t0 < 15000 && !answers.setClip; ) await page.waitForTimeout(100);
    out.setClip = answers.setClip || null;
    out.ops = sent.slice(k).map(s => s.op);
    out.params = sent.slice(k).find(s => s.op === 'setClip') || null;
    await page.waitForFunction((n) => !!document.querySelector('.clip[data-name="' + n + '"]'), rename, { timeout: 10000 })
      .catch(() => {});
    out.clips = await page.evaluate(() => [...document.querySelectorAll('#linearTracks .clip[data-name]')].map(c => c.dataset.name));
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

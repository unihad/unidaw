// Level of a MIDI clip in the clip popover (midi_clip_level_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), double-clicks the clip, opens its Clip settings in the MIDI editor, reads Gain dB
// (#clipGainIn), types a level and presses Enter (Apply). --shot saves a
// screenshot with the popover open; --width/--height set the window.
//   node tests/midi_clip_level_check.js --port <port> --clip <name> --gain <dB> [--shot <png>] [--width 1366 --height 768]
// Output: one JSON line {field, ops, params, setClip, status, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const clip = arg('clip');
const gain = arg('gain');
const shot = arg('shot');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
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

    // as the guide: double-click the clip (MIDI editor), then Clip settings
    const c = '.clip[data-name="' + clip + '"]';
    await page.locator(c).first().dblclick();
    await page.waitForSelector('#prPropsBtn', { state: 'visible', timeout: 10000 });
    await page.click('#prPropsBtn');
    await page.waitForSelector('#clipGainIn', { timeout: 5000 });
    out.field = await page.evaluate(() => {
      const g = document.querySelector('#clipGainIn');
      const r = g.getBoundingClientRect();
      return { value: g.value, min: g.min, max: g.max, label: (g.previousElementSibling || {}).textContent || '',
               inside: r.width > 0 && r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight };
    });
    if (shot) {
      await page.fill('#clipGainIn', gain);
      await page.screenshot({ path: shot });
    }

    const k = sent.length;
    await page.fill('#clipGainIn', gain);
    await page.keyboard.press('Enter');
    for (const t0 = Date.now(); Date.now() - t0 < 15000 && !answers.setClip; ) await page.waitForTimeout(100);
    out.setClip = answers.setClip || null;
    out.ops = sent.slice(k).map(s => s.op);
    out.params = sent.slice(k).find(s => s.op === 'setClip') || null;
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
    // Quantize sits in the MIDI editor, not in the clip bar of the timeline
    await page.evaluate((n) => { const c = document.querySelector('.clip[data-name="' + n + '"]');
      selectedClip = { track: +c.dataset.track, name: n }; renderLinear(lastState); }, clip);
    await page.waitForTimeout(300);
    out.timelineQ = await page.evaluate(() => [...document.querySelectorAll('.clbtns button')].filter(b => /^Quantize/.test(b.title)).length);
    const kq = sent.length;
    await page.click('#prPropsBtn');
    await page.waitForSelector('#prQuantBtn', { timeout: 5000 });
    await page.click('#prQuantBtn');
    for (const t0 = Date.now(); Date.now() - t0 < 15000 && !answers.quantizeClip; ) await page.waitForTimeout(100);
    await page.waitForTimeout(300);
    out.quant = sent.slice(kq).map(s => s.op).filter(o => o !== 'clipPeaks');
    out.quantOk = (answers.quantizeClip || {}).ok === true;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

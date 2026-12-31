// Repair in the audio editor (audio_repair_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "audio-repair" open, double-clicks the
// clip, presses Repair, then: Remove clicks, a click on the first tick (as
// recorded again), a box around the whistle and Repair mark, a click on the
// region and Take back, Take back without a selection. Records the ops the
// page sends per gesture.
//   node tests/audio_repair_check.js --port <port> --clip <name>
//        [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line {ticks, spectro, wave, steps: {name: [ops]}, params, after: {name: {...}}, inside, scroll, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), clip = arg('clip');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot');
const OPS = ['repairClip', 'warpClip', 'setClip', 'trimClip', 'moveClip', 'undo'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {}, params: {}, after: {} };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [], answers = [];
    const bodyOf = rq => { try { return JSON.parse(rq.postData() || '{}'); } catch (e) { return {}; } };
    page.on('request', rq => { if (rq.url().endsWith('/command') && OPS.includes(bodyOf(rq).op)) sent.push(bodyOf(rq)); });
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command') || !OPS.includes(bodyOf(rs.request()).op)) return;
      try { answers.push(await rs.json()); } catch (e) { answers.push({}); }
    });
    // Drawn from a fresh findClicks and spectrogram of this state
    const drawn = () => page.waitForFunction(() => {
      const f = aeFind();
      return f && ae.repair && ae.repair.key === aeRepairKey(f.tr, f.cl) && document.querySelector('#aeView .aeclip canvas.spectro');
    }, null, { timeout: 60000 });
    const look = () => page.evaluate(() => ({
      ticks: document.querySelectorAll('#aeView .aeclick').length,
      done: document.querySelectorAll('#aeView .aeclick.done').length,
      regions: document.querySelectorAll('#aeView .aeregion').length,
      info: document.querySelector('#aeRepairInfo').textContent,
      off: ['Clicks', 'Mark', 'Back'].filter(b => document.querySelector('#aeRepair' + b).disabled),
    }));
    const step = async (name, fn) => {
      const k = sent.length;
      await fn();
      for (const t0 = Date.now(); Date.now() - t0 < 60000 && (sent.length === k || answers.length < sent.length); ) await page.waitForTimeout(50);
      const v = Math.max(-1, ...answers.slice(k).map(a => (typeof a.version === 'number' ? a.version : -1)));
      await page.waitForFunction(v => lastState && lastState.version >= v, v, { timeout: 60000 })
        .catch(() => out.errors.push(name + ': state of version ' + v + ' not shown'));
      await page.waitForTimeout(300);
      await drawn().catch(() => out.errors.push(name + ': not redrawn'));
      out.steps[name] = sent.slice(k).map(s => s.op);
      out.params[name] = sent.slice(k).map(s => { const p = Object.assign({}, s); delete p.op; return p; })[0] || null;
      out.after[name] = await look();
      const bad = answers.slice(k).find(a => a.ok === false);
      if (bad) out.errors.push(name + ': ' + bad.error);
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const b0 = await page.locator('#linearTracks .clip[data-name="' + clip + '"]').first().boundingBox();
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });

    await page.click('#aeRepair');
    await drawn();
    await page.locator('#aeBox').scrollIntoViewIfNeeded();
    out.start = await look();
    out.wave = await page.evaluate(() => document.querySelectorAll('#aeView .aeclip svg.wave').length);

    await step('clicks', () => page.click('#aeRepairClicks'));
    await step('tick', () => page.locator('#aeView .aeclick').first().click());

    // Box around the whistle (clip seconds and Hz -> pixels)
    const spot = (t, f) => page.evaluate(([t, f]) => {
      const el = document.querySelector('#aeView .aeclip'), r = el.getBoundingClientRect();
      return [r.left + t * clipPps(el), r.top + aeYOf(f) * r.height];
    }, [t, f]);
    const drag = async (a, b) => {
      await page.mouse.move(...a);
      await page.mouse.down();
      await page.mouse.move((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, { steps: 3 });
      await page.mouse.move(...b, { steps: 3 });
      await page.mouse.up();
      await page.waitForTimeout(200);
    };
    const k0 = sent.length;
    await drag(await spot(4.4, 3700), await spot(4.95, 2300));
    out.mark = Object.assign(await page.evaluate(() => ae.mark), await look(), { sent: sent.length - k0 });
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-mark.png') });
    await step('mark', () => page.click('#aeRepairMark'));
    if (shot) await page.screenshot({ path: shot });
    const g = await page.locator('#aeView .aeregion').first().boundingBox();
    await page.mouse.click(g.x + g.width / 2, g.y + g.height / 2);
    await page.waitForTimeout(200);
    out.selected = Object.assign(await look(), { sel: await page.evaluate(() => document.querySelectorAll('#aeView .aeregion.sel').length) });
    await step('back', () => page.click('#aeRepairBack'));
    // A box from the bottom to the top edge takes all frequencies
    const r = await page.locator('#aeView .aeclip').boundingBox();
    await drag([(await spot(5.2, 100))[0], r.y + r.height - 2], [(await spot(5.4, 100))[0], r.y + 2]);
    out.whole = await page.evaluate(() => ae.mark);
    await step('clear', () => page.click('#aeRepairBack'));
    Object.assign(out, await page.evaluate(() => {
      const c = document.querySelector('#aeView .aeclip').getBoundingClientRect();
      const btns = ['#aeRepairSens', '#aeRepairClicks', '#aeRepairMark', '#aeRepairBack'].map(b => document.querySelector(b).getBoundingClientRect());
      return { inside: c.left >= -1 && c.right <= window.innerWidth + 1 && btns.every(b => b.left >= 0 && b.right <= window.innerWidth + 1 && b.width > 20),
               scroll: document.documentElement.scrollWidth <= window.innerWidth + 1 };
    }));
    // Off again: the waveform is back
    await page.click('#aeRepair');
    await page.waitForFunction(() => !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

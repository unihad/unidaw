// Clip popover: a click outside applies, Esc discards (clip_popover_outside_flow
// in run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) and opens the popover of an audio clip
// (Clip settings in the Audio editor) three times:
//   1. tick Loop, click outside (empty ruler area) → loopClip goes out
//   2. change the gain, press Esc → nothing goes out
//   3. change nothing, click outside → nothing goes out, the popover is gone
// With --shots <dir>: screenshots of the open popover at 1366 x 768 and 390 x 844.
//   node tests/clip_popover_outside_check.js --port <port> --track <index> --clip <name> [--shots <dir>]
// Output: one JSON line {opsLoop, loop, opsEsc, escOpen, opsNone, noneOpen, shots, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], shots: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState', 'clipPeaks'];   // clipPeaks: the redraw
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
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    const open = async () => {
      // Clip settings of the Audio editor: double-click the clip, then "Clip settings"
      if (!await page.evaluate(() => !!document.querySelector('#aeView .aeclip'))) {
        const c = await page.locator(row + ' .clip[data-name="' + clip + '"]').first().boundingBox();
        await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
        await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
      }
      await page.click('#aeProps');
      await page.waitForSelector('#swatchPop[data-pop="clipcontent"]', { timeout: 5000 });
      await page.waitForTimeout(300);
    };
    const field = (label) => page.locator('#swatchPop > span', { hasText: new RegExp('^' + label + '$') }).locator('xpath=following-sibling::*[1]');
    // outside: a spot in the top bar's empty middle would hit controls on a
    // small window — the status line is plain text everywhere
    const clickOutside = async () => {
      const box = await page.evaluate(() => {
        const p = document.querySelector('#swatchPop').getBoundingClientRect();
        // left or right of the popover, low in the window: the timeline area
        const x = p.left > 120 ? p.left - 60 : Math.min(window.innerWidth - 10, p.right + 60);
        return { x, y: Math.min(window.innerHeight - 40, p.bottom - 10) };
      });
      await page.mouse.click(box.x, box.y);
    };
    const isOpen = () => page.evaluate(() => !!document.querySelector('#swatchPop[data-pop="clipcontent"]'));

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // 1. Loop ticked, click outside = applied
    await open();
    await field('Loop').check({ timeout: 3000 });
    if (shots) {
      const f = shots + '/clip-popover-loop-desktop.png';
      await page.screenshot({ path: f });
      out.shots.push(f);
    }
    let k = sent.length;
    await clickOutside();
    out.loop = await waitAnswer('loopClip', 10000);
    await page.waitForTimeout(500);
    out.opsLoop = ops(k);

    // 2. Gain changed, Esc = discarded
    await open();
    k = sent.length;
    await field('Gain dB').fill('-6', { timeout: 3000 });
    await page.keyboard.press('Escape');
    await page.waitForTimeout(800);
    out.opsEsc = ops(k);
    out.escOpen = await isOpen();

    // 3. Nothing changed, click outside = only closed
    await open();
    k = sent.length;
    await clickOutside();
    await page.waitForTimeout(800);
    out.opsNone = ops(k);
    out.noneOpen = await isOpen();

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(800);
      await open();
      const f = shots + '/clip-popover-loop-phone.png';
      await page.screenshot({ path: f });
      out.shots.push(f);
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

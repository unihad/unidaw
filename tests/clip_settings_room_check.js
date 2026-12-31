// Clip settings use the free room (clip_settings_room_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "audio-chop" open: double-click on the audio
// clip, "Clip settings" in the Audio editor. Measures the popover against the
// room above and below its button, whether Apply is on top at its place without
// scrolling, "↓ More" and its click, and Apply with a changed gain.
//   node tests/clip_settings_room_check.js --port <port> --size <WxH> --gain <dB> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const [W, H] = arg('size', '1440x900').split('x').map(Number);
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: W, height: H } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip[data-name="Pluck loop"]', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.locator('.clip[data-name="Pluck loop"]').first().dblclick({ position: { x: 30, y: 35 } });
    await page.waitForSelector('#aeProps', { state: 'visible', timeout: 10000 });
    await page.waitForTimeout(500);
    await page.click('#aeProps');
    await page.waitForSelector('#swatchPop[data-pop="clipcontent"]', { timeout: 5000 });
    await page.waitForTimeout(400);
    const look = () => page.evaluate(() => {
      const p = document.querySelector('#swatchPop'), r = p.getBoundingClientRect();
      const b = document.querySelector('#aeProps').getBoundingClientRect();
      const on = (e) => {   // whole in the popover and nothing over its middle
        if (!e || !e.offsetWidth) return false;
        const q = e.getBoundingClientRect();
        return q.top >= r.top && q.bottom <= r.bottom && e.contains(document.elementFromPoint((q.left + q.right) / 2, (q.top + q.bottom) / 2));
      };
      return { height: r.height, content: p.scrollHeight,
               room: Math.max(b.top, innerHeight - b.bottom) - 14,
               inside: r.top >= 0 && r.left >= 0 && r.bottom <= innerHeight && r.right <= innerWidth,
               coversButton: r.top < b.bottom && r.bottom > b.top && r.left < b.right && r.right > b.left,
               apply: on(p.querySelector('button.primary')), more: on(p.querySelector('.cpdown')),
               left: Math.round(p.scrollHeight - p.clientHeight - p.scrollTop), scrollTop: p.scrollTop };
    });
    out.open = await look();
    if (shots) await page.screenshot({ path: path.join(shots, `clip-settings-${W}x${H}.png`) });
    for (let i = 0; i < 12 && (await look()).more; i++) { await page.click('#swatchPop .cpdown'); await page.waitForTimeout(500); }
    out.end = await look();
    if (shots) await page.screenshot({ path: path.join(shots, `clip-settings-${W}x${H}-end.png`) });
    await page.evaluate(() => { document.querySelector('#swatchPop').scrollTop = 0; });
    await page.locator('#swatchPop input[type=number]').first().fill(arg('gain'));
    await page.locator('#swatchPop button.primary').click({ timeout: 3000 });
    await page.waitForFunction(() => !document.querySelector('#swatchPop'), null, { timeout: 10000 });
    await page.waitForTimeout(500);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

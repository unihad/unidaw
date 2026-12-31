// Bar "Overload" of the Flow UI (overload_flow in run_tests.py). Opens the
// UI of a running unidaw in headless Chromium (playwright, NODE_PATH), starts
// playback and reads the bar; then its buttons.
//   node tests/overload_check.js --port <port> [--none 1] [--shots <folder>]
// --none: no overload expected, only reports that the bar stays hidden
// Output: one JSON line {visible, sizes, focus, closed, stillClosed, again, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sizes: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow', { timeout: 30000 });
    const play = (on) => page.evaluate(v => api('play', { on: v, from: 0 }), on);
    const visible = () => page.isVisible('#overloadBar');
    await play(true);
    if (arg('none')) {
      await page.waitForTimeout(1500);
      out.visible = await visible();
    } else {
      await page.waitForSelector('#overloadBar:not(.hide)', { timeout: 10000 });
      out.visible = true;
      for (const [w, h] of [[1366, 768], [390, 844]]) {
        await page.setViewportSize({ width: w, height: h });
        await page.waitForTimeout(400);
        out.sizes.push(await page.evaluate(() => {
          const r = document.querySelector('#overloadBar').getBoundingClientRect();
          const free = [...document.querySelectorAll('#overloadBar button')].every(b => {
            const q = b.getBoundingClientRect();
            return b.contains(document.elementFromPoint(q.x + q.width / 2, q.y + q.height / 2));
          });
          // a row of its own: over no part of the page, also not under the guide box
          showGuide({ title: 'Test', step: 0, total: 1, text: 'Test', target: '#statusbar', manual: true });
          const covers = ['#topbar', '#app', '#statusbar', '#guideBox'].filter(s => {
            const q = document.querySelector(s).getBoundingClientRect();
            return q.width > 0 && q.left < r.right - 1 && q.right > r.left + 1 && q.top < r.bottom - 1 && q.bottom > r.top + 1;
          });
          showGuide(null);
          return { w: innerWidth, covers, inside: r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight, free,
                   text: document.querySelector('#overloadText').textContent };
        }));
        if (shots) await page.screenshot({ path: `${shots}/agent-daw-overload-${w > 500 ? 'desktop' : 'phone'}.png` });
      }
      await page.setViewportSize({ width: 1366, height: 768 });
      await page.click('#overloadSet');
      await page.waitForSelector('#audioBuf', { timeout: 10000 });
      await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'audioBuf', null, { timeout: 5000 });
      out.focus = 'audioBuf';
      await page.keyboard.press('Escape');
      await page.click('#overloadClose');
      out.closed = !(await visible());
      await page.waitForTimeout(1000);   // several polls with a growing count
      out.stillClosed = !(await visible());
      await play(true);
      await page.waitForSelector('#overloadBar:not(.hide)', { timeout: 10000 });
      out.again = true;
    }
    await play(false);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

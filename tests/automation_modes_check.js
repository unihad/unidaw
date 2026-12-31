// Modes of automation recording in the Flow UI (automation_modes_flow in
// run_tests.py): headless Chromium (playwright, NODE_PATH) with the test
// project "automation-modes" open. At 1366 x 768 and phone size (there from
// the ⋯ menu when the bar folds them) the arrow next to the record-automation
// button opens latch, touch and write; each click arms its mode, the button
// turns it off and alone arms latch. Then a touch pass with the lane fader:
// the status line names the track, not the id — after a stop by hand and when
// the song plays to its end, there also in a second window; a reload does not
// say it again.
//   node tests/automation_modes_check.js --port <port> --track <name> [--shots <dir>]
// Output: one JSON line {desktop, phone, status, endStatus, endOther, endReload, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async (name) => { if (shots) await page.screenshot({ path: shots + '/' + name + '.png' }); };
    // a control of the bar, or its entry in ⋯
    const press = async (id) => {
      if (await page.locator('#' + id).isVisible()) return page.click('#' + id);
      await page.click('#moreBtn');
      await page.click('#moreMenu [data-for="' + id + '"]');
    };
    const mode = () => page.evaluate(() => lastState.automationRecord || 'off');
    const armed = async (want) => {
      await page.waitForFunction(m => (lastState.automationRecord || 'off') === m, want, { timeout: 5000 });
      return page.evaluate(() => ({
        mode: lastState.automationRecord,
        marked: [...document.querySelectorAll('#autoRecMenu [aria-checked="true"]')].map(b => b.id.replace('autoRec', '').toLowerCase()),
        on: document.querySelector('#autoRecBtn').classList.contains('on'),
        text: document.querySelector('#autoRecBtn .m').textContent,
      }));
    };
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="' + track + '"]', { timeout: 30000 });
    await page.waitForTimeout(800);

    for (const [name, w, h] of [['desktop', 1366, 768], ['phone', 390, 844]]) {
      await page.setViewportSize({ width: w, height: h });
      await page.waitForTimeout(500);
      const v = out[name] = {};
      for (const [m, id] of [['latch', 'autoRecLatch'], ['touch', 'autoRecTouch'], ['write', 'autoRecWrite']]) {
        await press('autoRecModeBtn');
        await page.waitForSelector('#' + id, { state: 'visible', timeout: 5000 });
        await page.waitForTimeout(150);
        v.inside = v.inside !== false && await page.evaluate(() => {
          const r = document.querySelector('#autoRecMenu').getBoundingClientRect();
          return r.left >= 0 && r.top >= 0 && r.right <= window.innerWidth && r.bottom <= window.innerHeight;
        });
        if (m === 'write') await shot(name + '-menu');
        await page.click('#' + id);
        v[m] = await armed(m);
        v.closed = v.closed !== false && !await page.locator('#autoRecMenu').isVisible();
      }
      await shot(name + '-write-on');
      await press('autoRecBtn');
      v.off = await armed('off');
      await press('autoRecBtn');
      await page.waitForTimeout(500);
      v.again = await mode();
      await press('autoRecBtn');
      await armed('off');
    }

    // A touch pass: the status line names the target
    await page.setViewportSize({ width: 1366, height: 768 });
    await page.waitForTimeout(500);
    const sel = '.autorow[data-name="' + track + '"] input[type=range]';
    if (!await page.$(sel)) await page.click('.ltrow[data-name="' + track + '"] .autobtn');
    await page.waitForSelector(sel, { timeout: 10000 });
    await press('autoRecModeBtn');
    await page.click('#autoRecTouch');
    await armed('touch');
    const drag = async () => {
      const box = await page.locator(sel).first().boundingBox();
      const k = await page.evaluate(s => { const el = document.querySelector(s); return (el.value - el.min) / (el.max - el.min); }, sel);
      const x0 = box.x + 5 + k * (box.width - 10), y = box.y + box.height / 2;
      const left = Math.min(50, x0 - box.x - 2);
      await page.mouse.move(x0, y);
      await page.mouse.down();
      for (let i = 1; i <= 15; i++) { await page.mouse.move(x0 - left * i / 15, y); await page.waitForTimeout(40); }
      await page.mouse.up();
    };
    await page.click('#playBtn');
    await page.waitForTimeout(500);
    await drag();
    await page.waitForTimeout(3000);
    await page.click('#playBtn');
    const line = () => (document.body.innerText.split('\n').find(l => l.includes('recorded automation')) || '').trim();
    await page.waitForFunction(line, null, { timeout: 5000 }).catch(() => {});
    out.status = await page.evaluate(line);
    await page.waitForTimeout(500);
    await shot('desktop-recorded');

    // The same with the song playing to its end, a second window open
    const other = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    other.on('pageerror', e => out.errors.push(String(e)));
    await other.goto(`http://127.0.0.1:${port}/ui`);
    await other.waitForSelector('.ltrow[data-name="' + track + '"]', { timeout: 30000 });
    await page.evaluate(() => say(''));
    await page.click('#playBtn');
    await page.waitForFunction(() => playOn, null, { timeout: 5000 });
    await page.waitForTimeout(500);
    await drag();
    await page.waitForFunction(() => !playOn, null, { timeout: 20000 });
    for (const [key, p] of [['endStatus', page], ['endOther', other]]) {
      await p.waitForFunction(line, null, { timeout: 3000 }).catch(() => {});
      out[key] = await p.evaluate(line);
    }
    await shot('desktop-recorded-at-end');
    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(300);
      await shot('phone-recorded-at-end');
    }
    await other.reload();
    await other.waitForSelector('.ltrow[data-name="' + track + '"]', { timeout: 30000 });
    await other.waitForTimeout(1500);
    out.endReload = await other.evaluate(line);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

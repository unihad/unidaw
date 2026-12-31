// Controls that do nothing now, in the Flow UI (idle_controls_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project "idle-controls".
//   node tests/idle_controls_check.js --port <port> [--width w --height h] [--shot <dir>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: width < 600 ? 2 : 1 });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof lastState === 'object' && lastState && lastState.routing);
    await page.waitForTimeout(500);
    const el = (p) => `.dvel[data-param="${p}"]`;
    const idle = () => page.evaluate(() => [...document.querySelectorAll('.dvel.idle')].map(e => e.dataset.param || 'envelope'));
    const status = () => page.evaluate(() => document.querySelector('#status .msg')?.textContent || '');
    const tip = (p) => page.evaluate(s => { const e = document.querySelector(s); return { box: e.title, name: e.querySelector('.dvname').title, aria: e.querySelector('[aria-label]').getAttribute('aria-description') }; }, el(p));
    const open = async (name) => {
      if (!await page.isVisible(`.slot[data-name="${name}"] .sname`)) await page.click('.docktab[data-tab="routing"]');
      await page.click(`.slot[data-name="${name}"] .sname`);
      await page.waitForSelector('.dvgrid');
    };
    const turn = async (p) => {
      const k = page.locator(el(p) + ' .dvknob');
      await k.evaluate(e => e.scrollIntoView({ block: 'center' }));
      const b = await k.boundingBox();
      await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2);
      await page.mouse.down();
      await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2 - 20, { steps: 5 });
      await page.mouse.up();
      await page.waitForTimeout(500);
    };
    const snap = async (name) => { if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-idle-controls-${name}-${width < 600 ? 'phone' : 'desktop'}.png`) }); };

    await open('Synth');
    out.synth = await idle();
    out.freqTip = await tip('Filter Freq');
    await turn('Filter Freq');
    out.freqSaid = await status();
    await snap('filter-off');
    await page.selectOption(el('Filter Type') + ' select', 'lowpass');
    await page.waitForFunction(s => !document.querySelector(s).classList.contains('idle'), el('Filter Freq'));
    await page.waitForTimeout(400);
    out.synthOn = await idle();
    out.saidOn = await status();
    out.freqTipOn = await tip('Filter Freq');
    await snap('filter-on');
    await page.click('.onecard .cardx');

    await open('Refrain');
    out.refrain = await idle();
    await turn('Time 1');
    out.timeSaid = await status();
    await snap('refrain');
    await page.selectOption(el('Sync 1') + ' select', 'Free');
    await page.waitForFunction(s => !document.querySelector(s).classList.contains('idle'), el('Time 1'));
    out.refrainFree = await idle();
    // Undo from outside brings the state back
    await page.evaluate(() => api('undo', {}, false));
    await page.waitForFunction(s => document.querySelector(s)?.classList.contains('idle'), el('Time 1'));
    out.undone = true;
    await page.click('.onecard .cardx');

    // Depends on the signal: said, but not faint
    await open('Compressor');
    out.comp = await idle();
    out.ratioTip = await tip('Ratio');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

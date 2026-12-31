// Quantize in the Clip settings of the MIDI editor (quantize_fields_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with the test project "quantize-fields" open and
// quantizes the clip Riff with the fields Grid, Strength % and Swing %.
//   node tests/quantize_fields_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line; steps: { shown (the three fields), sent (setClip and
// quantizeClip), open (popover after it), status, notes (beats in the daemon) },
// dialogs, layout, errors
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const opt = (k, d) => args.includes('--' + k) ? args[args.indexOf('--' + k) + 1] : d;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], dialogs: 0, steps: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: +opt('width', 1366), height: +opt('height', 768) } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('dialog', d => { out.dialogs++; d.dismiss(); });
    let sent = [];
    page.on('request', r => {
      if (!r.url().endsWith('/command')) return;
      const b = JSON.parse(r.postData() || '{}');
      if (b.op === 'quantizeClip') sent.push([b.op, b.grid, b.strength, b.swing || 0]);
      if (b.op === 'setClip') sent.push([b.op, b.gainDb]);
    });
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);

    await page.goto(`http://127.0.0.1:${opt('port')}/ui`);
    const clip = page.locator('.clip[data-name="Riff"]');
    await clip.waitFor({ timeout: 30000 });
    await cmd({ op: 'guideStop' });
    await page.waitForTimeout(500);
    await clip.dblclick({ position: { x: 20, y: 6 } });
    await page.waitForSelector('#prGrid .prnote[data-pitch="64"]', { timeout: 10000 });
    await page.waitForTimeout(500);

    // Open the Clip settings, read the three fields, act, see what went out
    const step = async (name, act) => {
      await page.evaluate(() => refresh());
      await page.waitForTimeout(400);
      if (!await page.locator('#prQuantBtn').count()) await page.click('#prPropsBtn');
      await page.waitForSelector('#prQuantBtn', { timeout: 5000 });
      const shown = await page.evaluate(() => ['Grid', 'Strength', 'Swing'].map(k => document.getElementById('prQuant' + k).value));
      sent = [];
      await act();
      await page.waitForTimeout(1000);
      const d = await cmd({ op: 'clipNotes', track: 'Keys', name: 'Riff' });
      out.steps[name] = { shown, sent, open: await page.locator('#prQuantBtn').count() > 0,
                          status: await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || ''),
                          notes: d.notes.map(n => Math.round((n.beat ?? n.startBeat) * 1000) / 1000).sort((a, b) => a - b) };
    };
    await step('apply', async () => {
      out.layout = await page.evaluate(() => ['prQuantGrid', 'prQuantStrength', 'prQuantSwing', 'prQuantBtn'].map(id => {
        const el = document.getElementById(id), r = el.getBoundingClientRect();
        return r.width > 0 && r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight
               && el.contains(document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2));
      }));
      await page.selectOption('#prQuantGrid', '1/8');
      await page.locator('#swatchPop button', { hasText: /^Apply$/ }).click();
    });
    await step('half', async () => {
      await page.selectOption('#prQuantGrid', '1/8');
      await page.fill('#prQuantStrength', '50');
      await page.fill('#prQuantSwing', '33');
      if (opt('shot')) await page.screenshot({ path: opt('shot') });
      await page.click('#prQuantBtn', { modifiers: ['Shift'] });
    });
    await step('tooMuch', async () => {
      await page.fill('#prQuantStrength', '150');
      await page.click('#prQuantBtn');
    });
    await step('enter', async () => {
      await page.fill('#prQuantStrength', '100');
      await page.press('#prQuantStrength', 'Enter');
    });
    await step('gainToo', async () => {
      await page.fill('#clipGainIn', '-6');
      await page.click('#prQuantBtn');
    });
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

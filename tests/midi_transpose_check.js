// Transpose in the Clip settings of the MIDI editor (midi_transpose_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with the test project "note-length" open and applies
// one value after the other; the field shows what the clip is transposed by.
//   node tests/midi_transpose_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line; steps: { shown, sent (transpose of each setClip),
// daemon, roll (pitches) }, and errors
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const opt = (k, d) => args.includes('--' + k) ? args[args.indexOf('--' + k) + 1] : d;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: +opt('width', 1366), height: +opt('height', 768) } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    let sent = [];
    page.on('request', r => {
      if (!r.url().endsWith('/command')) return;
      const b = JSON.parse(r.postData() || '{}');
      if (b.op === 'setClip') sent.push(b.transpose);
    });
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);

    await page.goto(`http://127.0.0.1:${opt('port')}/ui`);
    const clip = page.locator('.clip[data-name="Stabs"]');
    await clip.waitFor({ timeout: 30000 });
    await cmd({ op: 'guideStop' });
    await page.waitForTimeout(500);
    await clip.dblclick({ position: { x: 20, y: 6 } });
    await page.waitForSelector('#prGrid .prnote[data-pitch="64"]', { timeout: 10000 });
    await page.waitForTimeout(500);

    const field = page.locator('#swatchPop input[title^="Semitones"]');
    // Open the Clip settings, read the field, apply a value; `before` runs with the popover open
    const step = async (name, value, before) => {
      await page.evaluate(() => refresh());
      await page.waitForTimeout(500);
      await page.evaluate(() => document.getElementById('prPropsBtn').click());
      const shown = await field.inputValue();
      if (name === 'four' && opt('shot')) await page.screenshot({ path: opt('shot') });
      sent = [];
      if (before) await before();
      await field.fill(String(value));
      await field.press('Enter');
      await page.waitForTimeout(1200);
      const d = await cmd({ op: 'clipNotes', track: 'Keys', name: 'Stabs' });
      const sorted = l => l.map(n => n.pitch).sort((a, b) => a - b);
      out.steps[name] = { shown, sent, daemon: sorted(d.notes), roll: sorted(await page.evaluate(() => prNotes.map(n => ({ pitch: n.pitch })))) };
    };
    await step('two', 2);
    await step('same', 2);
    await step('four', 4);
    await step('back', 0);
    await step('again', 2);
    // A note changed in the roll and not saved yet: its save makes the notes
    // as they are the new 0; one more semitone is still one semitone
    await step('unsaved', 3, () => page.evaluate(() => { prNotes.find(n => n.pitch === 74).pitch = 76; prChanged(); }));
    await step('afterEdit', 1);
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

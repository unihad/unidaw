// MIDI editor: the open clip across undo and redo (roll_undo_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with the test project "quantize-fields" open and the
// clip Riff in the roll.
//   node tests/roll_undo_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line; quantize, drag, length, quick: per state (before,
// changed, undone, redone, again) { node, open (clip in the roll), roll and
// song: length and notes }; gone: [open clip, notes] of an added clip before
// and after the undo; errors
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const opt = (k, d) => args.includes('--' + k) ? args[args.indexOf('--' + k) + 1] : d;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: +opt('width', 1366), height: +opt('height', 768) } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    let inflight = 0, lastDone = Date.now();
    // The polls of the UI are none of our business
    const CHAIN = ['setMidiNotes', 'quantizeClip', 'trimClip', 'undo', 'redo', 'treeState', 'state', 'clipPeaks'];
    const counts = r => { try { return r.url().endsWith('/command') && CHAIN.includes(JSON.parse(r.postData() || '{}').op); } catch (e) { return false; } };
    page.on('request', r => { if (counts(r)) inflight++; });
    for (const ev of ['requestfinished', 'requestfailed']) page.on(ev, r => { if (counts(r)) { inflight--; lastDone = Date.now(); } });
    const settle = async () => {
      await page.waitForTimeout(150);
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        const saving = await page.evaluate(() => !!prSaveTimer);
        if (!saving && inflight <= 0 && Date.now() - lastDone >= 400) return;
        await page.waitForTimeout(50);
      }
      throw new Error('the page does not settle');
    };
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);

    await page.goto(`http://127.0.0.1:${opt('port')}/ui`);
    await page.waitForSelector('.clip[data-name="Riff"]', { timeout: 30000 });
    await cmd({ op: 'guideStop' });
    await page.waitForTimeout(500);
    const open = async (name, pitch) => {
      await page.locator(`.clip[data-name="${name}"]`).dblclick({ position: { x: 20, y: 6 } });
      await page.waitForSelector(`#prGrid .prnote[data-pitch="${pitch}"]`, { timeout: 10000 });
      await settle();
    };
    await open('Riff', 64);

    // What the roll draws against what the song has (seconds from the clip start)
    const read = async () => {
      await settle();
      const pk = await cmd({ op: 'clipPeaks', track: 'Keys', name: 'Riff' });
      const st = await cmd({ op: 'state', only: ['trackList'] });
      const cl = st.trackList.flatMap(t => t.clips || []).find(c => c.name === 'Riff');
      const flat = (length, notes) => [length, ...notes.slice().sort((a, b) => a.pitch - b.pitch).flatMap(n => [n.pitch, n.start])];
      const roll = await page.evaluate(() => ({ node: tree.current, open: prEdit && prEdit.name, length: prEdit ? prEdit.length : 0,
        notes: [...document.querySelectorAll('#prGrid .prnote')].map(el => ({ pitch: +el.dataset.pitch, start: parseFloat(el.style.left) / prColW * prStep })) }));
      return { node: roll.node, open: roll.open, roll: flat(roll.length, roll.notes), song: flat(cl.length, pk.notes) };
    };
    // The keys: on the phone the buttons are in the ⋯ menu
    const undo = async redo => {
      await page.evaluate(() => document.activeElement && document.activeElement.blur());
      await page.keyboard.press(redo ? 'Control+Shift+z' : 'Control+z');
    };
    const steps = async (name, change) => {
      const c = out[name] = { before: await read() };
      await change();
      c.changed = await read();
      await undo(false);
      c.undone = await read();
      if (name === 'quantize' && opt('shot')) await page.screenshot({ path: opt('shot') });
      await undo(true);
      c.redone = await read();
      await undo(false);
      c.again = await read();
    };
    const drag = async () => {
      const b = await page.locator('#prGrid .prnote[data-pitch="64"]').boundingBox();
      await page.mouse.move(b.x + 3, b.y + b.height / 2);
      await page.mouse.down();
      await page.mouse.move(b.x + 27, b.y + b.height / 2, { steps: 4 });
      await page.mouse.up();
    };

    await steps('quantize', async () => {
      await page.click('#prPropsBtn');
      await page.click('#prQuantBtn');
      await settle();
      if (await page.locator('#prQuantBtn').count()) await page.keyboard.press('Escape');   // the Clip settings
    });
    await steps('drag', drag);
    await steps('length', async () => { await page.fill('#prLen', '1.5'); await page.keyboard.press('Enter'); });

    // Ctrl+Z before the drag is saved (350 ms)
    const c = out.quick = { before: await read() };
    await drag();
    await undo(false);
    c.undone = await read();
    await undo(true);
    c.redone = await read();
    await undo(false);
    c.again = await read();

    // Undo takes the open clip itself away
    await cmd({ op: 'addMidiClip', track: 'Keys', section: 'Section 1', name: 'New', startBeat: 5, notes: [{ pitch: 60, beat: 0, beats: 1 }] });
    await page.evaluate(() => refresh());
    await settle();
    await open('New', 60);
    const roll = () => page.evaluate(() => [prEdit && prEdit.name, document.querySelectorAll('#prGrid .prnote').length]);
    out.gone = { opened: await roll() };
    await undo(false);
    await settle();
    out.gone.undone = await roll();
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

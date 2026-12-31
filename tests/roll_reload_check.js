// Piano roll: a drag that begins while the roll reloads the notes of its clip
// after an op (roll_reload_flow in run_tests.py). Opens the UI of a running
// unidaw instance in headless Chromium (playwright, NODE_PATH) at 1366x768
// with the test project "note-length" open. The reply of the op or of the
// clipPeaks after it is held back; the drag starts before the reply:
// - ccStroke: a second stroke in the controller lane, held until after the
//   reply; ccQuick: a second stroke that is over before the reply;
// - quantize: a note moved while Quantize runs, held until after the reply;
//   quantizeQuick: a note moved and released while Quantize runs;
// - length: a note moved while a new clip length is set (it cuts another note);
// - transpose: a note moved while the clip is transposed.
// Nothing held back in noteAfterStroke: a controller curve is drawn and saved,
// then a note is moved.
//   node tests/roll_reload_check.js --port <port>
// Output: one JSON line; per case the ops sent and the notes/controllers the
// roll shows and the daemon has (clipNotes) at the end, and errors
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));

    const EDITS = ['setMidiNotes', 'setControllers', 'quantizeClip', 'trimClip', 'setClip'];
    const CHAIN = [...EDITS, 'clipPeaks', 'treeState'];
    let sent = [], inflight = 0, lastDone = Date.now();
    let hold = null;      // { op, reached, release }: the next reply of this op waits for release()
    await page.route('**/command', async route => {
      let op = '';
      try { op = JSON.parse(route.request().postData() || '{}').op; } catch (e) {}
      // The polls of the UI are none of our business
      if (!CHAIN.includes(op)) { await route.continue().catch(() => {}); return; }
      if (EDITS.includes(op)) sent.push(op);
      inflight++;
      try {
        const res = await route.fetch();
        if (hold && hold.op === op) {
          const h = hold;
          hold = null;
          h.reached();
          await h.until;
        }
        await route.fulfill({ response: res });
      } catch (e) {   // the browser closed
      } finally { inflight--; lastDone = Date.now(); }
    });
    const holdNext = op => {
      const h = { op };
      h.seen = new Promise(r => { h.reached = r; });
      h.until = new Promise(r => { h.release = r; });
      hold = h;
      return h;
    };
    const settle = async () => {
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        const saving = await page.evaluate(() => /saving/.test(document.getElementById('prEditInfo').textContent));
        if (!saving && !inflight && Date.now() - lastDone >= 400) return;
        await page.waitForTimeout(50);
      }
      throw new Error('the roll does not settle');
    };
    // Box of an element once it stands: the same twice, 60 ms apart
    const box = async sel => {
      const until = Date.now() + 10000;
      let prev = null;
      while (Date.now() < until) {
        const b = await page.locator(sel).boundingBox({ timeout: 2000 }).catch(() => null);
        if (b && prev && ['x', 'y', 'width', 'height'].every(k => b[k] === prev[k])) return b;
        prev = b;
        await page.waitForTimeout(60);
      }
      throw new Error('no stable box for ' + sel);
    };
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);

    const CLIP = '.clip[data-name="Stabs"]';
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(CLIP, { timeout: 30000 });
    await cmd({ op: 'guideStop' });
    await page.waitForTimeout(500);

    // The clip as the test wants it, opened anew in the roll
    const NOTES = [[60, 0.05], [64, 1.05], [67, 2.05], [72, 3.05]].map(([pitch, beat]) => ({ pitch, beat, beats: 0.25, velocity: 100 }));
    const open = async () => {
      await page.evaluate(() => { if (prEdit) closeClipEdit(); });
      await cmd({ op: 'trimClip', track: 'Keys', name: 'Stabs', length: 2 });
      const r = await cmd({ op: 'setMidiNotes', track: 'Keys', name: 'Stabs', notes: NOTES });
      if (!r.ok) throw new Error('setMidiNotes: ' + r.error);
      await cmd({ op: 'setControllers', track: 'Keys', name: 'Stabs', controller: 1, points: [] });
      await page.evaluate(() => refresh());
      await page.waitForTimeout(500);
      const c = await box(CLIP);
      await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
      await page.waitForSelector('#prGrid .prnote[data-pitch="64"]', { timeout: 10000 });
      await page.waitForTimeout(400);
      await settle();
      sent = [];
    };
    const result = async () => {
      await settle();
      const d = await cmd({ op: 'clipNotes', track: 'Keys', name: 'Stabs' });
      const daemon = { notes: d.notes.map(n => [n.pitch, n.beat, n.beats]).sort((a, b) => a[0] - b[0]),
                       ccs: (d.controllers || []).map(c => [c.beat, c.value]) };
      const roll = await page.evaluate(() => ({
        notes: prNotes.map(n => [n.pitch, n.start * 2, n.length * 2]).sort((a, b) => a[0] - b[0]),
        ccs: prCcs.map(c => [c.beat, c.value]),
        bars: document.querySelectorAll('#ccLane .ccbar').length, length: prEdit.length }));
      return { sent: sent.slice(), daemon, roll };
    };

    // Stroke in the controller lane over the sixteenths from..to at one height
    const lane = async () => { await page.locator('#ccLane').scrollIntoViewIfNeeded(); return box('#ccLane'); };
    const strokeStart = async (from, to) => {
      const b = await lane();
      await page.mouse.move(b.x + from * 12 + 6, b.y + 11);
      await page.mouse.down();
      for (let c = from + 1; c <= to; c++) await page.mouse.move(b.x + c * 12 + 6, b.y + 11);
    };
    // Press a note and move it by dx px, still held
    const noteStart = async (pitch, dx) => {
      const b = await box(`#prGrid .prnote[data-pitch="${pitch}"]`);
      const x = b.x + 3, y = b.y + b.height / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x + dx, y, { steps: 4 });
      return { x, y };
    };

    await open();
    await strokeStart(0, 2);
    let h = holdNext('clipPeaks');
    await page.mouse.up();
    await h.seen;
    await strokeStart(5, 7);
    h.release();
    await page.waitForTimeout(700);
    const b = await lane();
    await page.mouse.move(b.x + 8 * 12 + 6, b.y + 11);
    await page.mouse.up();
    out.ccStroke = await result();

    await open();
    await strokeStart(0, 2);
    h = holdNext('clipPeaks');
    await page.mouse.up();
    await h.seen;
    await strokeStart(5, 8);
    await page.mouse.up();
    await page.waitForTimeout(100);
    h.release();
    out.ccQuick = await result();

    const quantize = () => page.evaluate(() => { prQuantize(quantizePrefs()); });
    const cases = {
      quantize: ['clipPeaks', quantize],
      length: ['clipPeaks', () => page.evaluate(() => { setClipLen(1.5); })],
      transpose: ['clipPeaks', async () => {
        await page.locator('#prPropsBtn').click();
        await page.locator('#swatchPop input[title*="emitone"]').first().fill('2');
        await page.keyboard.press('Enter');
      }],
    };
    for (const [name, [op, start]] of Object.entries(cases)) {
      await open();
      h = holdNext(op);
      await start();
      await h.seen;
      const p = await noteStart(64, 12);
      h.release();
      await page.waitForTimeout(700);
      await page.mouse.move(p.x + 24, p.y, { steps: 4 });
      await page.mouse.up();
      out[name] = await result();
    }

    await open();
    h = holdNext('quantizeClip');
    await quantize();
    await h.seen;
    await noteStart(64, 24);
    await page.mouse.up();
    await page.waitForTimeout(700);   // longer than the 350 ms until the save
    h.release();
    out.quantizeQuick = await result();

    await open();
    await strokeStart(0, 2);
    await page.mouse.up();
    await settle();
    await noteStart(64, 24);
    await page.mouse.up();
    await page.waitForTimeout(700);
    out.noteAfterStroke = await result();
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

// MIDI editor: the open clip changes from outside (an agent, another window)
// (roll_outside_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) with the test project
// "note-length" open and auto-branch off. The changes go to /command past the
// UI; the clip starts each time as C4, E4, G4, C5 on the beats:
// - notes: other notes, a velocity and an MPE bend, then G4 is dragged;
// - controller: a curve; length: a longer clip with a note in the new part;
// - held: E4 is under the mouse while an E4 before it, a new note and a
//   deleted one arrive; quick: the change comes between the release and the save;
// - own: a note dragged onto the triplet grid, with nothing from outside.
//   node tests/roll_outside_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line; per case the notes [pitch, beat, beats, velocity], the
// controllers and the length of the roll and of the daemon, the ops the page sent; errors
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
    const CHAIN = ['setMidiNotes', 'clipPeaks', 'treeState', 'state'];
    let sent = [], inflight = 0, lastDone = Date.now();
    const opOf = r => { try { return r.url().endsWith('/command') && !r.headers()['x-outside'] ? JSON.parse(r.postData() || '{}').op : ''; } catch (e) { return ''; } };
    page.on('request', r => { const op = opOf(r); if (CHAIN.includes(op)) { inflight++; sent.push(op); } });
    for (const ev of ['requestfinished', 'requestfailed']) page.on(ev, r => { if (CHAIN.includes(opOf(r))) { inflight--; lastDone = Date.now(); } });
    // Long enough for the position poll to see a change from outside
    const settle = async () => {
      await page.waitForTimeout(500);
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        if (!(await page.evaluate(() => !!prSaveTimer)) && inflight <= 0 && Date.now() - lastDone >= 400) return;
        await page.waitForTimeout(50);
      }
      throw new Error('the page does not settle');
    };
    const cmd = async body => {
      const r = await page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Outside': '1', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);
      if (!r.ok) throw new Error(body.op + ': ' + r.error);
      return r;
    };
    const clip = { track: 'Keys', name: 'Stabs' };
    const n = (pitch, beat, more) => ({ pitch, beat, beats: 0.25, velocity: 100, ...more });
    const START = [n(60, 0), n(64, 1), n(67, 2), n(72, 3)];
    const outside = notes => cmd({ op: 'setMidiNotes', ...clip, notes });

    await page.goto(`http://127.0.0.1:${opt('port')}/ui`);
    await page.waitForSelector('.clip[data-name="Stabs"]', { timeout: 30000 });
    await cmd({ op: 'guideStop' });
    const open = async () => {
      await page.evaluate(() => { if (prEdit) closeClipEdit(); });
      await cmd({ op: 'trimClip', ...clip, length: 2 });
      await cmd({ op: 'setControllers', ...clip, controller: 1, points: [] });
      await outside(START);
      await settle();
      await page.locator('.clip[data-name="Stabs"]').dblclick({ position: { x: 20, y: 6 } });
      await page.waitForSelector('#prGrid .prnote[data-pitch="64"]', { timeout: 10000 });
      await settle();
      sent = [];
    };
    const read = async () => {
      await settle();
      const pk = await cmd({ op: 'clipPeaks', ...clip });
      const cl = (await cmd({ op: 'state', only: ['trackList'] })).trackList.flatMap(t => t.clips || []).find(c => c.name === 'Stabs');
      const roll = await page.evaluate(() => ({ open: prEdit && prEdit.name, length: prEdit ? prEdit.length : 0,
        drawn: document.querySelectorAll('#prGrid .prnote').length, bars: document.querySelectorAll('#ccLane .ccbar').length,
        notes: prNotes.map(x => [x.pitch, x.start * 2, x.length * 2, x.velocity, x.bend ? x.bend.length : 0]), ccs: prCcs.map(c => [c.beat, c.value]) }));
      const flat = list => list.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
      return { sent: sent.slice(), roll: { ...roll, notes: flat(roll.notes) },
               daemon: { length: cl.length, notes: flat(pk.notes.map(x => [x.pitch, x.start * 2, x.length * 2, x.velocity, x.bend ? x.bend.length : 0])), ccs: pk.controllers.map(c => [c.beat, c.value]) } };
    };
    // Press a note and move it by dx px, still held
    const hold = async (pitch, dx) => {
      const el = page.locator(`#prGrid .prnote[data-pitch="${pitch}"]`).last();
      await el.scrollIntoViewIfNeeded();
      const b = await el.boundingBox();
      await page.mouse.move(b.x + 3, b.y + b.height / 2);
      await page.mouse.down();
      await page.mouse.move(b.x + 3 + dx, b.y + b.height / 2, { steps: 4 });
    };

    await open();
    await outside([n(62, 0), n(64, 1, { velocity: 40 }), n(67, 2, { bend: [{ beat: 0, value: 0 }, { beat: 0.25, value: 2 }] }), n(72, 3), n(74, 3.5)]);
    out.notes = await read();
    if (opt('shot')) await page.screenshot({ path: opt('shot') });
    sent = [];
    await hold(67, 24);
    await page.mouse.up();
    out.notesDragged = await read();

    // Only what the timeline does not draw: a velocity, a curve
    await outside([n(60, 0, { velocity: 30 })]);
    await read();
    sent = [];
    await outside([n(60, 0, { velocity: 90 })]);
    out.velocity = await read();
    await cmd({ op: 'setControllers', ...clip, controller: 1, points: [{ beat: 0, value: 20 }, { beat: 1, value: 90 }] });
    out.controller = await read();

    await open();
    await cmd({ op: 'trimClip', ...clip, length: 3 });
    await outside([...START, n(76, 5)]);
    out.length = await read();

    const CHANGED = [n(60, 0), n(64, 0.5), n(64, 1), n(72, 3), n(74, 3.5)];   // G4 gone, an E4 before the held one, D5 new
    await open();
    await hold(64, 24);
    await outside(CHANGED);
    await page.waitForTimeout(500);
    await page.mouse.up();
    out.held = await read();

    await open();
    await hold(64, 24);
    await page.mouse.up();
    await outside(CHANGED);
    out.quick = await read();

    await open();
    await page.evaluate(() => setPrGrid('1/8T'));
    await hold(64, 18);
    await page.mouse.up();
    await settle();
    out.own = { ...(await read()), exact: await page.evaluate(() => prNotes.find(x => x.pitch === 64).start) };
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

// Note length in the piano roll (note_length_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) at 1366x768 with the test project "note-length" open:
// - a double-click on the clip "Stabs" opens it in the piano roll; every note
//   has a length handle at its right edge (cursor ew-resize);
// - a drag of the handle of C4 four columns to the right sends one
//   setMidiNotes, the note is five columns wide, its start stays;
// - a drag far to the left stops at one column (1/16), start stays;
// - a click on the handle without moving sends nothing and keeps the note;
// - a drag on the body of E4 still moves it (start changes, length stays);
// - a drag that begins while a save is still running (its reply 900 ms late)
//   keeps the note element until the release and takes effect: E4 moves, C5
//   gets longer.
//   node tests/note_length_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    // Requests of the save chain in flight (setMidiNotes → refresh: treeState,
    // state → redraw of the roll). Under load the redraw comes late and
    // replaces the note elements; a box taken then is null (2026-12-19).
    const CHAIN = new Set(['setMidiNotes', 'treeState', 'state', 'clipNotes']);
    const inflight = new Set();
    let lastDone = Date.now();
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'setMidiNotes') sent.push(body.op);
      if (CHAIN.has(body.op)) inflight.add(rq);
    });
    const finished = rq => { if (inflight.delete(rq)) lastDone = Date.now(); };
    page.on('requestfinished', finished);
    page.on('requestfailed', finished);
    // Quiet: no save pending ("saving …"), no request of the chain for 300 ms
    const settle = async () => {
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        const saving = await page.evaluate(() => { const e = document.getElementById('prEditInfo'); return !!e && /saving/.test(e.textContent); });
        if (!saving && !inflight.size && Date.now() - lastDone >= 300) return;
        await page.waitForTimeout(50);
      }
    };
    // Box of an element once it stands: not null, the same twice 100 ms apart
    const box = async sel => {
      const until = Date.now() + 10000;
      let prev = null;
      while (Date.now() < until) {
        const b = await page.locator(sel).boundingBox({ timeout: 2000 }).catch(() => null);
        if (b && prev && b.x === prev.x && b.y === prev.y && b.width === prev.width && b.height === prev.height) return b;
        prev = b;
        await page.waitForTimeout(100);
      }
      throw new Error('no stable box for ' + sel);
    };
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    const CLIP = '.clip[data-name="Stabs"]';
    await page.goto(url);
    await page.waitForSelector(CLIP, { timeout: 30000 });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(500);

    await settle();
    const c = await box(CLIP);
    await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
    const NOTE = p => `#prGrid .prnote[data-pitch="${p}"]`;
    await page.waitForSelector(NOTE(60) + ' .prlen', { timeout: 30000 });
    await settle();
    await page.locator(NOTE(60)).scrollIntoViewIfNeeded();
    await page.waitForTimeout(400);

    const note = p => page.evaluate((sel) => {
      const el = document.querySelector(sel);
      if (!el) return null;
      const r = el.getBoundingClientRect(), h = el.querySelector('.prlen').getBoundingClientRect();
      const t = document.elementFromPoint(h.left + h.width / 2, h.top + h.height / 2);
      return { left: Math.round(r.left), width: Math.round(r.width), handleW: Math.round(h.width),
               handleHit: !!t && t.classList.contains('prlen') && t.parentElement === el,
               cursor: getComputedStyle(el.querySelector('.prlen')).cursor };
    }, NOTE(p));
    out.before = await note(60);
    await shot('note-length-1366-before.png');

    // Drag from the middle of the handle; dx in px, in 8 moves
    const drag = async (sel, dx) => {
      const h = await box(sel);
      const x = h.x + h.width / 2, y = h.y + h.height / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) await page.mouse.move(x + dx * i / 8, y);
      await page.mouse.up();
      await page.waitForTimeout(500);   // save after 350 ms
      await settle();
    };
    let k = sent.length;
    await drag(NOTE(60) + ' .prlen', 4 * 12);
    out.longer = { sent: sent.slice(k), note: await note(60) };
    await shot('note-length-1366-longer.png');

    k = sent.length;
    await drag(NOTE(60) + ' .prlen', -20 * 12);
    out.shortest = { sent: sent.slice(k), note: await note(60) };

    // Click on the handle without moving: nothing sent, note still there
    k = sent.length;
    const h = await box(NOTE(60) + ' .prlen');
    await page.mouse.click(h.x + h.width / 2, h.y + h.height / 2);
    await page.waitForTimeout(900);
    await settle();
    out.click = { sent: sent.slice(k), note: await note(60) };

    // Drag the body of E4 two columns to the right: it moves
    k = sent.length;
    const e0 = await note(64);
    const b = await box(NOTE(64));
    const bx = b.x + 3, by = b.y + b.height / 2;
    await page.mouse.move(bx, by);
    await page.mouse.down();
    for (let i = 1; i <= 8; i++) await page.mouse.move(bx + 24 * i / 8, by);
    await page.mouse.up();
    await page.waitForTimeout(500);
    await settle();
    out.move = { sent: sent.slice(k), before: e0, after: await note(64) };

    // Set C4 one beat long again for the screenshots and the check of the daemon
    await drag(NOTE(60) + ' .prlen', 3 * 12);
    out.final = await note(60);
    await shot('note-length-1366.png');

    // A drag that begins while a save is still running (slow daemon: the
    // reply of the first setMidiNotes comes 900 ms late): the first drag
    // makes G4 longer, the second one starts at E4 (body) or C5 (handle)
    // before the reply and stays under the mouse until well after it
    let hold = false;
    await page.route('**/command', async route => {
      if (hold && /"op":"setMidiNotes"/.test(route.request().postData() || '')) {
        hold = false;
        const res = await route.fetch();
        await new Promise(r => setTimeout(r, 900));
        await route.fulfill({ response: res });
        return;
      }
      await route.continue();
    });
    const during = async (sel, dx, first) => {
      const f = await box(NOTE(67) + ' .prlen'), g = await box(sel);
      const y = g.y + g.height / 2, x = sel.endsWith('.prlen') ? g.x + g.width / 2 : g.x + 3;
      const fx = f.x + f.width / 2, fy = f.y + f.height / 2;
      const k0 = sent.length;
      hold = true;
      await page.mouse.move(fx, fy);
      await page.mouse.down();
      await page.mouse.move(fx + first, fy, { steps: 4 });
      await page.mouse.up();
      while (sent.length === k0) await page.waitForTimeout(20);   // the save is on its way
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x + dx / 2, y, { steps: 4 });
      // The held note as an element: a redraw from outside would replace it
      await page.evaluate(s => { window.heldNote = document.querySelector(s); }, sel);
      const waiting = inflight.size > 0;
      await page.waitForTimeout(1800);
      const kept = await page.evaluate(() => window.heldNote.isConnected);
      await page.mouse.move(x + dx, y, { steps: 4 });
      await page.mouse.up();
      const end = await note(+sel.match(/data-pitch="(\d+)"/)[1]);
      await page.waitForTimeout(500);
      await settle();
      return { waiting, kept, sent: sent.slice(k0), end, after: await note(+sel.match(/data-pitch="(\d+)"/)[1]) };
    };
    out.busyMove = { before: await note(64), ...await during(NOTE(64), 24, 24) };
    out.busyLength = { before: await note(72), ...await during(NOTE(72) + ' .prlen', 24, -24) };

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('note-length-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

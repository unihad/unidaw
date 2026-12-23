// Piano roll zoom and grid (piano_roll_zoom_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH) at
// 1366x768 with the test project "piano-roll-zoom" open and the clip
// "Triplets" in the piano roll:
// - defaults: Grid 1/16, 12 px per sixteenth and per row;
// - Grid 1/8T: a click in the second bar starts the note on the triplet line
//   left of the click (setMidiNotes);
// - + twice: 24 px per sixteenth, notes and velocity bars follow, the left
//   edge keeps its time; Ctrl+wheel zooms once more around the pointer;
// - ↕+: rows and keys 16 px, notes on their rows; Ctrl+Shift+wheel back to 12;
// - Grid 1/16: the triplet E4 dragged one column keeps its offset (not onto a line);
// - Grid off: a note dragged 7 px moves 7 px; Ctrl on a grid is free too;
// - after a reload grid and zoom are kept.
//   node tests/piano_roll_zoom_check.js --port <port> [--shots <dir>]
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
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('prz')) { localStorage.clear(); sessionStorage.setItem('prz', '1'); } localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const saves = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'setMidiNotes') saves.push(body.notes || []);
    });
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    const open = async () => {
      await page.waitForSelector('.clip[data-name="Triplets"]', { timeout: 30000 });
      await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
      await page.waitForTimeout(500);
      await page.dblclick('.clip[data-name="Triplets"]');
      await page.waitForSelector('#prZoom', { state: 'visible', timeout: 10000 });
      await page.waitForTimeout(400);
    };
    const view = () => page.evaluate(() => ({ colW: prColW, rowH: prRowH, grid: $('#prGridSel').value,
      row: Math.round(document.querySelector('#prGrid .prrow').getBoundingClientRect().height),
      key: Math.round(document.querySelector('#prKeys .prkey').getBoundingClientRect().height) }));
    // Bring a grid point (seconds from the clip start, pitch) into view and return its client position
    const at = (t, pitch) => page.evaluate(([t, pitch]) => {
      const w = $('#prWrap');
      w.scrollTop = Math.max(0, (127 - pitch) * prRowH - 80);
      w.scrollLeft = Math.max(0, t / prStep * prColW - 300);
      const r = $('#prGrid').getBoundingClientRect();
      return { x: r.left + t / prStep * prColW, y: r.top + (127 - pitch) * prRowH + prRowH / 2 };
    }, [t, pitch]);
    const lastSave = async () => { await page.waitForTimeout(900); return saves.length ? saves[saves.length - 1] : []; };
    const noteAt = (notes, pitch, near) => notes.filter(n => n.pitch === pitch).sort((a, b) => Math.abs(a.start - near) - Math.abs(b.start - near))[0];
    // Drag a note (pitch, start) by dx px; ctrl = hold Ctrl
    const dragNote = async (pitch, start, dx, ctrl) => {
      const p = await at(start, pitch);
      const x = p.x + 3, y = p.y;
      await page.mouse.move(x, y);
      if (ctrl) await page.keyboard.down('Control');
      await page.mouse.down();
      for (let i = 1; i <= 4; i++) await page.mouse.move(x + dx * i / 4, y);
      await page.mouse.up();
      if (ctrl) await page.keyboard.up('Control');
      return lastSave();
    };

    await page.goto(url);
    await open();
    out.defaults = await view();
    out.headH = await page.evaluate(() => Math.round(document.querySelector('.prhead').getBoundingClientRect().height));
    await shot('piano-roll-zoom-default-1366.png');

    // Grid 1/8T: click 0.2 s into the second bar (2.0 s) — the triplet line left of it is 2.0 + 1/6 s
    await page.selectOption('#prGridSel', '1/8T');
    await page.waitForTimeout(200);
    out.bg = await page.evaluate(() => $('#prGrid').style.backgroundSize);
    let p = await at(2.2, 55);
    await page.mouse.click(p.x, p.y);
    let n = noteAt(await lastSave(), 55, 2.17);
    out.drawn = n ? { start: n.start, length: n.length } : null;

    // + twice: 24 px per sixteenth; the time at the left edge of the view stays
    await page.evaluate(() => { $('#prWrap').scrollLeft = 120; });
    const leftT = () => page.evaluate(() => {
      const w = $('#prWrap').getBoundingClientRect(), g = $('#prGrid').getBoundingClientRect(), k = $('#prKeys').getBoundingClientRect();
      return (w.left + k.width - g.left) / prColW * prStep;
    });
    const t0 = await leftT();
    await page.click('#prZoomIn');
    await page.click('#prZoomIn');
    await page.waitForTimeout(200);
    out.zoomIn = await page.evaluate(() => {
      const e = document.querySelector('#prGrid .prnote[data-pitch="64"]'), i = +e.dataset.i;
      const v = document.querySelectorAll('#velLane .velbar')[i];
      return { colW: prColW, left: parseFloat(e.style.left), want: prNotes[i].start / prStep * 24,
               vel: parseFloat(v.style.left), width: parseFloat($('#prGrid').style.width) };
    });
    out.zoomIn.leftDiff = Math.abs((await leftT()) - t0);

    // Ctrl+wheel up over the roll: one more step, the time under the pointer stays
    p = await at(1.0, 60);
    await page.mouse.move(p.x, p.y);
    const tAt = () => page.evaluate(x => (x - $('#prGrid').getBoundingClientRect().left) / prColW * prStep, p.x);
    const tw0 = await tAt();
    await page.keyboard.down('Control');
    await page.mouse.wheel(0, -100);
    await page.keyboard.up('Control');
    await page.waitForTimeout(200);
    out.wheel = { colW: await page.evaluate(() => prColW), diff: Math.abs((await tAt()) - tw0) };
    await shot('piano-roll-zoom-in-1366.png');

    // ↕+: rows 16 px; Ctrl+Shift+wheel down: back to 12
    await page.click('#prRowIn');
    await page.waitForTimeout(200);
    out.rows = await view();
    out.rows.top = await page.evaluate(() => parseFloat(document.querySelector('#prGrid .prnote[data-pitch="64"]').style.top));
    p = await at(1.0, 60);
    await page.mouse.move(p.x, p.y);
    await page.keyboard.down('Control');
    await page.keyboard.down('Shift');
    await page.mouse.wheel(0, 100);
    await page.keyboard.up('Shift');
    await page.keyboard.up('Control');
    await page.waitForTimeout(200);
    out.rowsBack = await view();

    // Grid 1/16: the triplet E4 (1/6 s) one column right = 1/6 + 1/8 s, not onto a line
    await page.selectOption('#prGridSel', '1/16');
    await page.waitForTimeout(200);
    const colW = await page.evaluate(() => prColW);
    n = noteAt(await dragNote(64, 1 / 6, colW), 64, 0.29);
    out.moved = n ? n.start : null;

    // Grid off: C5 at 0.5 s dragged 7 px
    await page.selectOption('#prGridSel', 'Off');
    await page.waitForTimeout(200);
    n = noteAt(await dragNote(72, 0.5, 7), 72, 0.52);
    out.free = n ? { start: n.start, want: 0.5 + 7 / colW * 0.125 } : null;
    // Ctrl on the 1/8 grid: the G4 at 2/6 s dragged 5 px moves 5 px
    await page.selectOption('#prGridSel', '1/8');
    await page.waitForTimeout(200);
    n = noteAt(await dragNote(67, 1 / 3, 5, true), 67, 0.35);
    out.ctrl = n ? { start: n.start, want: 1 / 3 + 5 / colW * 0.125 } : null;

    // Reload: grid and zoom stay
    await page.reload();
    await open();
    out.reload = await view();

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await page.evaluate(() => { const n = document.querySelector('#midiStrip'); if (n) n.scrollIntoView(); });
      await shot('piano-roll-zoom-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

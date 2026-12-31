// Snap to section borders (section_snap_flow in run_tests.py). Opens the UI of
// a running unidaw instance in headless Chromium (playwright, NODE_PATH) at
// 1366x768 with the test project "section-snap" open (Verse ends at 7.1 s,
// between two grid lines) and drags with the mouse:
// - the body of Riff so that its end comes near the border: the end sits on it;
// - Riff onto a grid line away from the border, its start near the border,
//   its right edge near the border (trim), with Shift (free);
// - the second automation point near the border, near a grid line, only up
//   (keeps its time), with Shift; a click into the lane adds a point on the
//   border;
// - a WAV file dropped on the free area near a grid line, near the border and
//   with Shift (free): the addClip it sends and the label of the drop marker.
// - the right edge of Verse, the left edge of Chorus, a marker (double-click in
//   the ruler, then dragged) and the ruler selection for + Sub: grid, border,
//   free, the grid of the dragged section next to another tempo and with a ramp.
// Every drag starts from the same state (undo after it).
//   node tests/section_snap_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the ops sent, the labels and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const b = JSON.parse(rq.postData() || '{}');
        if (['moveClip', 'trimClip', 'duplicateClip', 'setAutomation', 'addClip',
             'updateSection', 'addMarker', 'updateMarker', 'addSubsection'].includes(b.op)) sent.push(b);
      } catch (e) {}
    });
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    const CLIP = '.clip[data-name="Riff"]';
    const ROW = '.autorow[data-name="Keys"]';
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(CLIP, { timeout: 30000 });
    await page.evaluate(async () => { await api('guideStop', {}, false); await api('treeSettings', { autoBranch: false }, false); });
    await page.waitForTimeout(800);
    if (!await page.$(ROW)) await page.click('.ltrow[data-name="Keys"] .autobtn');
    await page.waitForSelector(ROW + ' .apt', { timeout: 10000 });
    const pps = out.pps = await page.evaluate(() => pps);

    // One drag from (x, y) by dx, dy; the op it sent, the label before the release
    const drag = async (x, y, dx, dy, o = {}) => {
      const k = sent.length;
      if (o.mod) await page.keyboard.down(o.mod);
      await page.mouse.move(x, y);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) await page.mouse.move(x + dx * i / 8, y + dy * i / 8);
      const label = await page.evaluate(() => (document.querySelector('.clip .cdraglab') || {}).textContent || '');
      if (o.shot) await shot(o.shot);
      await page.mouse.up();
      if (o.mod) await page.keyboard.up(o.mod);
      await page.waitForTimeout(700);
      const ops = sent.slice(k);
      if (ops.length) await page.evaluate(async () => { await api('undo'); await refresh(); });
      await page.waitForTimeout(400);
      return { n: ops.length, op: (ops[0] || {}).op, start: (ops[0] || {}).start, length: (ops[0] || {}).length,
               points: (ops[0] || {}).points, label };
    };
    // Riff lies at 0..2.65 s: drag its body by secs
    const body = async (secs, o) => {
      const b = await page.locator(CLIP).boundingBox();
      return drag(b.x + 60, b.y + b.height / 2, secs * pps, 0, o);
    };
    out.end = await body(4.42, { shot: 'clip-end-on-border.png' });
    out.grid = await body(2.03);
    out.start = await body(7.07);
    out.copy = await body(4.42, { mod: 'Control' });
    out.free = await body(4.42, { mod: 'Shift' });
    const b = await page.locator(CLIP).boundingBox();
    out.trim = await drag(b.x + b.width - 3, b.y + b.height / 2, 4.42 * pps, 0);

    // Second automation point (6.03 s)
    const point = async (secs, dy, o) => {
      const c = await page.locator(ROW + ' .apt').nth(1).boundingBox();
      return drag(c.x + c.width / 2, c.y + c.height / 2, secs * pps, dy, o);
    };
    out.ptBorder = await point(1.05, 0, { shot: 'point-on-border.png' });
    out.ptGrid = await point(-1.02, 0);
    out.ptUp = await point(0, -10);
    out.ptFree = await point(1.03, 0, { mod: 'Shift' });
    const l = await page.locator(ROW + ' .autolane').boundingBox();
    out.ptNew = await drag(l.x + 7.08 * pps, l.y + l.height - 8, 0, 0);

    // Drop a file (half a second of silence) at a song time
    const drop = async (secs, o = {}) => {
      const k = sent.length;
      const label = await page.evaluate(async ({ secs, shift }) => {
        const rate = 8000, n = rate / 2, v = new DataView(new ArrayBuffer(44 + n * 2));
        const str = (at, t) => [...t].forEach((c, i) => v.setUint8(at + i, c.charCodeAt(0)));
        str(0, 'RIFF'); v.setUint32(4, 36 + n * 2, true); str(8, 'WAVEfmt '); v.setUint32(16, 16, true);
        v.setUint16(20, 1, true); v.setUint16(22, 1, true); v.setUint32(24, rate, true);
        v.setUint32(28, rate * 2, true); v.setUint16(32, 2, true); v.setUint16(34, 16, true);
        str(36, 'data'); v.setUint32(40, n * 2, true);
        const dt = new DataTransfer();
        dt.items.add(new File([v.buffer], 'dropped.wav', { type: 'audio/wav' }));
        const x = laneOffsetPx() + secs * pps;
        const r = document.querySelector('#linearScroll').getBoundingClientRect();
        const el = document.elementFromPoint(x, r.bottom - 20);
        const fire = type => el.dispatchEvent(new DragEvent(type, { dataTransfer: dt, bubbles: true, cancelable: true,
                                                                   clientX: x, clientY: r.bottom - 20, shiftKey: shift }));
        fire('dragover');
        const m = document.querySelector('#dropMarker');
        const at = (m.getBoundingClientRect().left - laneOffsetPx()) / pps;
        const text = document.querySelector('#dropLabel').textContent;
        window._drop = () => fire('drop');
        return { text, at };
      }, { secs, shift: !!o.shift });
      if (o.shot) await shot(o.shot);
      const reply = page.waitForResponse(rs => rs.url().endsWith('/command')
                                               && (rs.request().postData() || '').includes('"addClip"'), { timeout: 15000 }).catch(() => null);
      await page.evaluate(() => window._drop());
      await reply;
      await page.waitForTimeout(400);   // the refresh of the drop
      const ops = sent.slice(k);
      if (ops.length) await page.evaluate(async () => { await api('undo'); await refresh(); });
      await page.waitForTimeout(400);
      return { n: ops.length, op: (ops[0] || {}).op, section: (ops[0] || {}).section, start: (ops[0] || {}).start,
               label: label.text, marker: label.at };
    };
    out.dropGrid = await drop(2.03, { shot: 'file-drop-on-grid.png' });
    out.dropBorder = await drop(7.07);
    out.dropFree = await drop(2.03, { shift: true });
    // A tempo whose beats are not whole hundredths: 110 BPM, beat 2 at 0.545455 s
    out.tempo = await page.evaluate(async () => { const r = await api('updateSection', { name: 'Chorus', bpm: 110 }); await refresh(); return r; });
    await page.waitForFunction(() => lastState.sections.some(x => x.name === 'Chorus' && x.bpm === 110), null, { timeout: 10000 })
      .catch(async () => { out.sections = await page.evaluate(() => lastState.sections); });
    out.dropTempo = await drop(7.1 + 60 / 110 + 0.02);

    // Section edges, markers, ruler selection: like drag, with the label in the ruler
    const settle = () => page.evaluate(async () => { await api('undo'); await refresh(); }).then(() => page.waitForTimeout(500));
    const pull = async (x, y, dx, o = {}) => {
      const k = sent.length, mods = o.mods || [];
      for (const m of mods) await page.keyboard.down(m);
      await page.mouse.move(x, y);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) await page.mouse.move(x + dx * i / 8, y);
      const label = await page.evaluate(() => (document.querySelector('#rulerLab') || {}).textContent || '');
      const inside = await page.evaluate(() => {
        const l = document.querySelector('#rulerLab');
        return !l || l.getBoundingClientRect().right <= document.querySelector('#linearScroll').getBoundingClientRect().right + 1;
      });
      if (o.shot) await shot(o.shot);
      await page.mouse.up();
      for (const m of [...mods].reverse()) await page.keyboard.up(m);
      await page.waitForTimeout(700);
      const ops = sent.slice(k);
      const r = { n: ops.length, ...(ops[0] || {}), label, inside, left: !!await page.$('#rulerLab'),
                  secs: await page.evaluate(async () => (await api('state', { only: ['sections'] }, false)).sections
                                                        .map(x => ({ name: x.name, start: x.start, end: x.end, bars: x.bars }))) };
      if (ops.length && !o.keep) await settle();
      return r;
    };
    const edge = async (name, left, secs, o) => {
      const s = await page.locator(`#linearSections .section[data-name="${name}"]`).boundingBox();
      return pull(left ? s.x + 3 : s.x + s.width - 3, s.y + s.height / 2, secs * pps, o);
    };
    // Chorus is at 110 BPM here: the end of Verse counts on in Verse (120 BPM)
    out.edgeEnd = await edge('Verse', false, 0.93, { shot: 'section-edge-on-grid.png' });
    out.edgeFree = await edge('Verse', false, 0.93, { mods: ['Shift'] });
    out.edgeStay = await edge('Verse', false, 3 / pps);
    out.edgeStart = await edge('Chorus', true, -1.08);
    const c4 = 4 * 4 * 60 / 110;
    const ch = await page.evaluate(() => { const x = lastState.sections.find(s => s.name === 'Chorus'); return x.end - x.start; });
    const scroll = x => page.evaluate(x => { document.querySelector('#linearScroll').scrollLeft = x; }, x);
    await scroll(8 * pps);   // the end of Chorus lies right of the window
    await page.waitForTimeout(300);
    out.edgeTempo = await edge('Chorus', false, c4 - ch + 0.03);
    await scroll(0);
    await page.waitForTimeout(300);
    await page.evaluate(async () => { await api('updateSection', { name: 'Verse', ramp: true }); await refresh(); });
    await page.waitForTimeout(600);
    out.edgeRamp = await edge('Verse', false, 1.2);
    await settle();

    const rb = await page.locator('#linearRuler').boundingBox();
    const rx = t => rb.x + t * pps, ry = rb.y + rb.height / 2;
    const dbl = async (t, mod) => {
      const k = sent.length;
      if (mod) await page.keyboard.down(mod);
      await page.mouse.dblclick(rx(t), ry);
      if (mod) await page.keyboard.up(mod);
      await page.waitForTimeout(700);
      return { n: sent.length - k, ...(sent[k] || {}) };
    };
    out.mkFree = await dbl(2.06, 'Control');
    await settle();
    out.mkGrid = await dbl(2.03);
    const mk = async (secs, o) => {
      const f = await page.locator('.mkr .mkflag').first().boundingBox();
      return pull(f.x + 6, f.y + f.height / 2, secs * pps, o);
    };
    out.mkBorder = await mk(5.07, { shot: 'marker-on-border.png' });
    out.mkMove = await mk(1.03);
    out.mkDragFree = await mk(1.06, { mods: ['Shift'] });
    await settle();

    const sub = async (a, b, mods, name) => {
      const p = await pull(rx(a), ry, (b - a) * pps, { mods, shot: name });
      const k = sent.length;
      await page.click('#subsecBtn');
      await page.waitForTimeout(700);
      const r = { n: sent.length - k, ...(sent[k] || {}), label: p.label };
      if (r.n) await settle();
      return r;
    };
    out.sub = await sub(2.03, 5.98, ['Shift'], 'ruler-selection-on-grid.png');
    out.subFree = await sub(2.06, 5.94, ['Control', 'Shift']);

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('section-snap-phone.png');
      await drop(2.03, { shot: 'file-drop-phone.png' });
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

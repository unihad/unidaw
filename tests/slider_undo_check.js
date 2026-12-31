// One drag of a slider = one undo step (slider_undo_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) and drags the sliders given in --cases. Before each
// drag a renameTrack books a step of its own; after it the first undo must bring
// back the value from before the drag, the second one the old track name.
//   node tests/slider_undo_check.js --port <port> --cases <json>
// cases: [{name, view?, open?, sel, op, pause?, step?, read?}] — view: component
// to show, open: JS that opens the place, pause: ms to hold still in the middle,
// step: ms per move (else 100),
// read: JS for the value (else the slider's own)
// Output: one JSON line {cases: {name: {sent, keys, before, held, during, undone, undoOp, nameBack}}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => args[args.indexOf('--' + name) + 1];

(async () => {
  const browser = await chromium.launch();
  const out = { cases: {}, errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    let cmds = [];
    page.on('request', r => { if (r.url().endsWith('/command')) cmds.push(JSON.parse(r.postData() || '{}')); });
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok, null, { timeout: 30000 });

    const js = code => page.evaluate(code => (0, eval)('(async () => {' + code + '})()'), code);
    for (const c of JSON.parse(arg('cases'))) {
      const res = out.cases[c.name] = {};
      try {
        await page.evaluate(async (view) => {
          await api('renameTrack', { track: 'Chords', name: 'Chords 2' });
          if (view) showComponent(view);
        }, c.view);
        await js((c.open || '') + '; await refresh();');
        const el = page.locator(c.sel).first();
        await el.waitFor({ state: 'visible', timeout: 10000 });
        await page.waitForTimeout(400);   // the redraws of open and refresh are through
        await el.scrollIntoViewIfNeeded();
        await page.waitForTimeout(250);
        const value = () => c.read ? js('return ' + c.read) : page.locator(c.sel).first().evaluate(e => +e.value);
        res.before = await value();
        const b = await el.boundingBox();
        const node = await el.elementHandle();
        const tall = b.height > b.width;
        const at = f => tall ? [b.x + b.width / 2, b.y + b.height * f] : [b.x + b.width * f, b.y + b.height / 2];
        cmds = [];
        await page.mouse.move(...at(0.35));
        await page.mouse.down();
        for (let i = 1; i <= 8; i++) {
          await page.mouse.move(...at(0.35 + 0.04 * i));
          await page.waitForTimeout(c.pause && i === 4 ? c.pause : c.step || 100);
        }
        // Slider value at the release; null: a redraw replaced it under the mouse
        res.held = await node.evaluate(e => e.isConnected ? +e.value : null);
        await page.mouse.up();
        await page.waitForTimeout(500);
        const sent = cmds.filter(x => x.op === c.op);
        res.sent = sent.length;
        res.keys = new Set(sent.map(x => x.gesture || '')).size;
        await page.evaluate(() => refresh());
        res.during = await value();
        Object.assign(res, await page.evaluate(async () => {
          await api('undo');
          const s = await api('state');
          await refresh();
          return { undoOp: s.undo.undoOp };
        }));
        await page.waitForTimeout(150);
        res.undone = await value();
        res.nameBack = await page.evaluate(async () => {
          await api('undo');
          const s = await api('state');
          await refresh();
          return s.trackList.some(t => t.name === 'Chords');
        });
      } catch (e) {
        res.error = String(e).split('\n')[0];
      }
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

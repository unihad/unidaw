// A press that begins while the UI loads a new state keeps its element until
// the release (drag_redraw_flow in run_tests.py). Opens the UI of a running
// unidaw instance in headless Chromium (playwright, NODE_PATH) with the test
// project "device-view" open and the card of Synth (built-in view) in Routing.
// A change from outside (the name of the track) makes the UI load; the reply
// of one op is held back, the press begins before it:
//   treeState, state, getDeviceView: a knob of the view dragged, 30 moves, the
//     reply comes after the 5th
//   click: the mute button of the track pressed, the reply comes before the
//     release — the click still counts
//   menu: a right click whose release never arrives does not hold up a change
//   node tests/drag_redraw_check.js --port <port>
// Output: one JSON line {treeState, state, getDeviceView, click, menu, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    let hold = null;   // { op, reached, until }: the next reply of this op waits
    await page.route('**/command', async route => {
      const op = JSON.parse(route.request().postData() || '{}').op;
      if (!hold || hold.op !== op) { await route.continue().catch(() => {}); return; }
      const h = hold;
      hold = null;
      const res = await route.fetch();
      h.reached();
      await h.until;
      await route.fulfill({ response: res }).catch(() => {});
    });
    const holdNext = op => {
      const h = { op };
      h.seen = new Promise(r => { h.reached = r; });
      h.until = new Promise(r => { h.release = r; });
      hold = h;
      return h;
    };
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);
    const settled = async () => {
      const version = (await cmd({ op: 'position' })).version;
      await page.waitForFunction(v => lastState.version === v && dvVersion === v && !liveRefreshing
        && ![...busyOps.values()].some(b => !POLL_OPS.has(b.op)), version);
    };
    const KNOB = '.dv-knob .dvknob';
    const shown = () => page.evaluate(() => lastState.trackList[0].name);
    let name = 'Keys';
    const rename = async to => { await cmd({ op: 'renameTrack', track: name, name: to }); name = to; };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await cmd({ op: 'guideStop' });
    await page.waitForTimeout(500);
    if (!await page.isVisible('.slot[data-name="Synth"] .sname')) await page.click('.docktab[data-tab="routing"]');
    await page.click('.slot[data-name="Synth"] .sname');
    await page.waitForSelector(KNOB);

    for (const op of ['treeState', 'state', 'getDeviceView']) {
      await settled();
      await page.locator(KNOB).first().scrollIntoViewIfNeeded();
      const res = {};
      const h = holdNext(op);
      const old = name;
      await rename('Late ' + op);
      await h.seen;
      const b = await page.locator(KNOB).first().boundingBox();
      const x = b.x + b.width / 2, y = b.y + b.height / 2;
      await page.mouse.move(x, y);
      const param = await page.evaluate(s => {
        window.__knob = document.querySelector(s);
        window.__texts = [];
        return window.__knob.closest('.dvel').dataset.param;
      }, KNOB);
      const value = async () => (await cmd({ op: 'getDeviceView', plugin: 'Synth' })).parameters.find(p => p.name === param).value;
      const from = await value();
      const dir = from > 0.5 ? 1 : -1;   // away from the end of the knob
      await page.mouse.down();
      for (let i = 1; i <= 30; i++) {
        await page.mouse.move(x, y + dir * 2 * i);
        await page.evaluate(() => window.__texts.push(window.__knob.getAttribute('aria-valuenow')));
        if (i === 5) h.release();
        await page.waitForTimeout(30);
      }
      res.kept = await page.evaluate(() => window.__knob.isConnected);
      res.steps = await page.evaluate(() => new Set(window.__texts).size);
      res.waits = op === 'getDeviceView' || await shown() === old;
      await page.mouse.up();
      await settled();
      res.name = await shown() === name;
      res.redrawn = await page.evaluate(() => !window.__knob.isConnected);
      res.moved = Math.abs(await value() - from);
      const now = await page.evaluate(s => +document.querySelector(s).getAttribute('aria-valuenow') / 100, KNOB);
      res.same = Math.abs(now - await value()) < 0.011;
      out[op] = res;
    }

    // A press that is only a click
    await settled();
    const M = '.ltmixbtn.mute';
    const h = holdNext('state');
    await rename('Late click');
    await h.seen;
    const m = await page.locator(M).first().boundingBox();
    await page.mouse.move(m.x + m.width / 2, m.y + m.height / 2);
    await page.mouse.down();
    h.release();
    await page.waitForTimeout(300);
    await page.mouse.up();
    await page.waitForFunction(() => lastState.trackList[0].mute === true, null, { timeout: 5000 }).catch(() => {});
    await settled();
    out.click = { mute: (await cmd({ op: 'state' })).trackList[0].mute === true, name: await shown() === name };

    // The context menu keeps the release of the right button to itself
    await page.evaluate(() => document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, button: 2, buttons: 2 })));
    await rename('Late menu');
    out.menu = await page.waitForFunction(() => lastState.trackList[0].name === 'Late menu', null, { timeout: 5000 }).then(() => true, () => false);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

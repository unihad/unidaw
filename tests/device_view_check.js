// Own view of a device in the Flow UI (device_view_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "device-view" open and no own view of the
// 4OSC: Build a view, + Knob, its parameter, + Envelope, + Switch, a drag
// that moves and one that resizes, Done; then the knob, the number field, the
// envelope, Undo, All parameters, Edit → Delete view and Undo of that, and a
// change of the view by an agent (setDeviceView from outside).
//   node tests/device_view_check.js --port <port> [--width w --height h] [--shot <dir>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');
const phone = width < 600;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (/^(set|delete)|^undo$/.test(body.op)) sent.push(body);
    });
    const since = async (fn, wait = 700) => { const k = sent.length; await fn(); await page.waitForTimeout(wait); return sent.slice(k); };
    const snap = async (name) => { if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-device-view-${name}-${phone ? 'phone' : 'desktop'}.png`) }); };
    const els = () => page.evaluate(() => [...document.querySelectorAll('.dvel')].map(e => ({ type: e.dataset.type, param: e.dataset.param || null, name: e.querySelector('.dvname').textContent, area: e.style.gridArea })));
    // After a change the page loads the new version and draws the card again, late
    // under load: wait for that, or the element to drag is replaced on the way
    const settled = async () => {
      const version = await page.evaluate(async () => (await api('position', {}, false)).version);
      await page.waitForFunction(v => lastState.version === v && dvVersion === v && !liveRefreshing
        && ![...busyOps.values()].some(b => !POLL_OPS.has(b.op)), version);
    };
    const drag = async (sel, dx, dy, steps = 8) => {
      await settled();
      await page.locator(sel).scrollIntoViewIfNeeded();
      const b = await page.locator(sel).boundingBox();
      const x = b.x + b.width / 2, y = b.y + b.height / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x + dx, y + dy, { steps });
      await page.mouse.up();
    };
    // Arrow keys with a pause: the card is drawn again after each one, the control
    // keeps the focus and the next key changes the value again
    const keys = async (sel, key, n = 3) => {
      await settled();
      await page.focus(sel);
      const res = [];
      for (let i = 0; i < n; i++) {
        const old = await page.$(sel);
        const got = await since(() => page.keyboard.press(key), 300);
        await page.waitForFunction(e => !e.isConnected, old, { timeout: 8000 }).catch(() => {});
        res.push({ ops: got.map(o => [o.op, o.name]), focus: await page.evaluate(q => document.activeElement === document.querySelector(q), sel), redrawn: !await old.evaluate(e => e.isConnected) });
      }
      return res;
    };
    const knobText = () => page.evaluate(() => document.querySelector('.dv-knob .dvknob').getAttribute('aria-valuetext'));

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(500);
    const openCard = async () => {
      if (!await page.isVisible('.slot[data-name="Synth"] .sname')) await page.click('.docktab[data-tab="routing"]');
      await page.click('.slot[data-name="Synth"] .sname');
    };
    await openCard();
    await page.waitForSelector('#dvBuild');
    out.listBefore = await page.evaluate(() => ({ params: document.querySelectorAll('.onecard .param:not(.modroute)').length, view: document.querySelectorAll('.dvgrid').length }));

    // Editor: nothing is sent until Done
    let ops = await since(async () => {
      await page.click('#dvBuild');
      await page.click('.dvpal [data-add="knob"]');
      const f = page.locator('.dvprops [data-bind="param"]');
      await f.click();
      await f.fill('filter freq');
      await f.press('Enter');
      await page.waitForSelector('.dvel[data-param="Filter Freq"]');
      await page.click('.dvpal [data-add="envelope"]');
    }, 300);
    const cell = await page.evaluate(() => { const c = getComputedStyle(document.querySelector('.dvgrid')); return [parseFloat(c.gridTemplateColumns) + parseFloat(c.columnGap), parseFloat(c.gridAutoRows) + parseFloat(c.rowGap)]; });
    // the knob one cell to the right, then its corner one cell down
    ops = ops.concat(await since(() => drag('.dvel[data-param="Filter Freq"]', cell[0], 0), 200));
    out.moved = (await els())[0].area;
    ops = ops.concat(await since(() => drag('.dvel[data-type="envelope"] .dvgrip', 0, cell[1]), 200));
    out.resized = (await els())[1].area;
    // onto another control of another size: refused
    ops = ops.concat(await since(() => drag('.dvel[data-type="envelope"]', 0, -2 * cell[1]), 200));
    out.refused = { area: (await els())[1].area, status: await page.evaluate(() => document.querySelector('#status .msg').textContent) };
    // keyboard: back to the left
    ops = ops.concat(await since(async () => { await page.focus('.dvel[data-param="Filter Freq"]'); await page.keyboard.press('ArrowLeft'); }, 200));
    out.keyMoved = (await els())[0].area;
    out.keyFocus = await page.evaluate(() => (document.activeElement.dataset || {}).el || null);
    ops = ops.concat(await since(async () => {
      await page.click('.dvpal [data-add="choice"]');
      await page.click('.dvpal [data-add="switch"]');
    }, 200));
    out.built = await els();
    out.editorOps = ops.map(o => o.op);
    await snap('editor');
    out.doneOps = (await since(() => page.click('#dvDone'))).map(o => o.op);
    await page.waitForSelector('.dvgrid:not(.edit) .dvknob');
    out.view = await els();
    out.listHidden = await page.evaluate(() => document.querySelectorAll('.onecard .param:not(.modroute)').length);
    out.fits = await page.evaluate(() => { const g = document.querySelector('.dvgrid').getBoundingClientRect(); return g.left >= 0 && g.right <= innerWidth + 0.5; });
    out.small = await page.evaluate(() => [...document.querySelectorAll('.dvgrid *')].filter(e => e.childNodes.length && [...e.childNodes].some(n => n.nodeType === 3 && n.textContent.trim()) && e.tagName !== 'title' && parseFloat(getComputedStyle(e).fontSize) < 11).length);

    // The knob: a drag sends setParameter, also on the way
    out.before = await knobText();
    ops = await since(() => drag('.dv-knob .dvknob', 0, -40, 20), 1500);
    out.knobOps = [...new Set(ops.map(o => o.op))];
    out.knobParams = ops.length ? [ops[ops.length - 1].name] : [];
    out.knobSent = ops.length;
    out.turned = await knobText();
    await snap('view');
    // Undo: the knob turns back by itself
    if (phone) await page.keyboard.press('Control+z'); else await page.click('#undoBtn');   // (in ⋯ on the phone)
    await page.waitForFunction(t => document.querySelector('.dv-knob .dvknob').getAttribute('aria-valuetext') === t, out.before).catch(() => {});
    out.undone = await knobText();
    // typed value and arrow key
    const num = page.locator('.dv-knob input.dvval');
    ops = await since(async () => { await num.click(); await num.fill('500 Hz'); await num.press('Enter'); });
    out.typed = { params: ops.map(o => [o.name, o.real]), text: await knobText() };
    ops = await since(async () => { await page.focus('.dvknob'); await page.keyboard.press('ArrowUp'); });
    out.keyTurned = ops.length === 1 && ops[0].name === 'Filter Freq';
    out.keysKnob = await keys('.dv-knob .dvknob', 'ArrowUp');
    await snap('keys');
    out.keysEnv = await keys('.dvenv ellipse[data-stage="decay"]', 'ArrowDown');
    out.keysSwitch = await keys('.dvswitch', 'Space', 2);
    // envelope: the corner down = less sustain
    ops = await since(() => drag('.dvenv ellipse[data-stage="decay"]', 0, 12));
    out.envParams = [...new Set(ops.map(o => o.name))];
    // choice and switch
    ops = await since(async () => {
      const s = page.locator('.dv-choice select');
      const opts = await s.locator('option').allTextContents(), now = await s.inputValue();
      out.choice = { count: opts.length, pick: opts.find(o => o !== now) };
      await s.selectOption(out.choice.pick);
    });
    out.choiceOps = ops.map(o => [o.op, o.name, o.value]);
    const was = await page.getAttribute('.dvswitch', 'aria-checked');
    ops = await since(() => page.click('.dvswitch'));
    out.switched = { ops: ops.map(o => o.op), changed: was !== await page.getAttribute('.dvswitch', 'aria-checked') };

    // All parameters and back
    await page.click('#dvAll');
    await page.waitForSelector('.onecard .param:not(.modroute)');
    out.all = await page.evaluate(() => ({ params: document.querySelectorAll('.onecard .param:not(.modroute)').length, view: document.querySelectorAll('.dvgrid').length }));
    await page.click('#dvShow');
    await page.waitForSelector('.dvgrid');

    // An agent changes the view: the open card follows
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH },
      body: JSON.stringify({ op: 'setDeviceView', plugin: 'Synth', view: { columns: 4, elements: [{ type: 'slider', param: 'Filter Freq', w: 1, h: 4 }, { type: 'label', label: 'By the agent' }] } }) }));
    await page.waitForSelector('.dvel[data-type="label"]');
    out.agent = await els();
    const box = await page.locator('.dv-slider input[type=range]').boundingBox();
    out.vertical = box.height > box.width;
    ops = await since(() => page.mouse.click(box.x + box.width / 2, box.y + box.height * 0.2));
    out.sliderHigh = ops.length ? ops[ops.length - 1].value : null;
    out.keysSlider = await keys('.dv-slider input[type=range]', 'ArrowDown');

    // A curve on the parameter marks its control
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH },
      body: JSON.stringify({ op: 'setAutomation', param: 'p1.Filter Freq', points: [{ time: 0, value: 0.2 }, { time: 4, value: 0.8 }] }) }));
    out.auto = await page.waitForSelector('.dvel.auto[data-param="Filter Freq"]', { timeout: 8000 }).then(() => true).catch(() => false);

    // Reload: the view opens at once; Delete view, Undo
    await page.reload();
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(500);
    await openCard();
    await page.waitForSelector('.dvgrid');
    out.reloaded = (await els()).map(e => e.type);
    await page.click('#dvEditBtn');
    out.deleteOps = (await since(() => page.click('#dvDelete'))).map(o => o.op);
    await page.waitForSelector('#dvBuiltin.on').catch(() => {});
    out.builtinBack = await page.evaluate(() => !!document.querySelector('.dvgrid') && document.querySelector('#dvBuiltin').classList.contains('on') && !document.querySelector('#dvShow'));
    await page.click('#status .toastbtn');
    await page.waitForSelector('#dvShow.on');   // the own view: the built-in one has a .dvgrid too
    out.undoDelete = (await els()).map(e => e.type);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
    if (shot) await browser.contexts()[0]?.pages()[0]?.screenshot({ path: path.join(shot, 'error.png') }).catch(() => {});
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

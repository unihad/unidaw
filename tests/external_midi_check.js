// External MIDI in the Flow UI (external_midi_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "external-midi" open: the card of the
// module Hardware (built-in view) takes a port, also shown in the list, and shows what it plays, names a controller,
// refuses a wrong number and a name used twice, renames and removes; the
// controller lane of the clip Riff offers the names, draws one with its CC
// number, and its entry "Names…" leads back to the card. With --sink (a name)
// it starts a device of its own (midi2_sink.py), which shows in the menu Port
// of the open card and leaves it by itself, then goes and comes back while a
// field in the card is in use. The status line is in sight without scrolling.
//   node tests/external_midi_check.js --port <port> --device <name> [--sink <name>] [--width w --height h] [--shot <png prefix>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');
const { spawn } = require('child_process');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

let device = null;
const plugIn = () => { device = spawn('python3', [path.join(__dirname, 'midi2_sink.py'), '--name', arg('sink'), '--midi1'], { stdio: 'ignore' }); };
const unplug = () => { if (device) device.kill(); device = null; };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    // Ops the page sends all the time (POLL_OPS in flow.html)
    const POLLS = ['position', 'levels', 'liveAnalyzer', 'inputLevel', 'interfaceMeters', 'push2', 'agentStatus'];
    const sent = [], open = new Set();
    const ended = rq => open.delete(rq);
    page.on('requestfinished', ended);
    page.on('requestfailed', ended);
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let b = {};
      try { b = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLLS.includes(b.op)) open.add(rq);
      if (['setControllerNames', 'setParameter', 'setControllers', 'render'].includes(b.op)) sent.push(b);
    });
    // No command on its way for 300 ms: the redraws after an op are through
    const quiet = async () => {
      const end = Date.now() + 20000;
      for (let since = Date.now(); Date.now() - since < 300 && Date.now() < end;) {
        await page.waitForTimeout(30);
        if (open.size) since = Date.now();
      }
    };
    // Waits for what the step leads to on the page, not for a fixed time: on a
    // loaded machine the op and the two reads behind it take over a second.
    // If it never comes, the values read next say what is wrong.
    const ops = async (fn, done, arg) => {
      const k = sent.length;
      await fn();
      await page.waitForFunction(done, arg, { timeout: 20000 }).catch(() => {});
      await quiet();
      return sent.slice(k);
    };
    const named = ([cc, name]) => (document.querySelector('.ccrow[data-cc="' + cc + '"] input')?.value ?? null) === name
                                  && lastState.routing.plugins.some(p => p.externalMidi && ((p.externalMidi.controllers || {})[cc] ?? null) === name);
    const says = text => document.querySelector('#status').textContent.includes(text);
    const card = () => page.evaluate(() => {
      const c = document.querySelector('.onecard'), r = c.getBoundingClientRect();
      const body = c.querySelector('.cardbody');
      const l = c.querySelector('#extMidiLine').getBoundingClientRect();
      const seen = [l.top + 2, l.bottom - 2].every(y => (document.elementFromPoint(l.left + 4, y) || {}).id === 'extMidiLine');
      return { seen, line: c.querySelector('#extMidiLine').textContent, off: c.querySelector('#extMidiLine').classList.contains('off'),
               names: [...c.querySelectorAll('.ccrow[data-cc]')].map(e => [e.dataset.cc, e.querySelector('input').value]),
               inside: r.left >= -0.5 && r.right <= innerWidth + 0.5 && body.scrollWidth <= body.clientWidth + 1 };
    });
    const status = () => page.evaluate(() => document.querySelector('#status').textContent);
    const add = async (cc, name) => {
      await page.fill('#ccAddNo', cc);
      await page.fill('#ccAddName', name);
      await page.press('#ccAddName', 'Enter');
    };

    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForSelector('.clip[data-name="Riff"]', { timeout: 30000 });
    await quiet();
    await page.evaluate(() => { setRoutingMode('simple'); showComponent('routing'); });
    await page.click('.slot[data-name="Hardware"] .sname');
    await page.waitForSelector('#extMidiLine');
    out.before = await card();
    out.port = await ops(() => page.selectOption('.dvel[data-param="Port"] select', arg('device')),
                         () => !document.querySelector('#extMidiLine').classList.contains('off'));
    out.connected = await card();
    out.controls = await page.evaluate(() => [...document.querySelectorAll('.onecard .dvel')].map(e => e.dataset.param));
    await page.click('#dvAll');   // the list has the same port
    out.list = await page.inputValue('[data-setting="Port"]');
    await page.click('#dvBuiltin');
    await page.waitForSelector('.dvel[data-param="Port"]');
    if (shot) await page.screenshot({ path: shot + '-port.png' });

    out.add = await ops(() => add('71', 'Resonance'), () => document.querySelector('.ccrow[data-cc="71"]') && !document.querySelector('#ccAddName').value);
    out.added = await card();
    out.empty = await page.evaluate(() => [document.querySelector('#ccAddNo').value, document.querySelector('#ccAddName').value]);
    out.wrong = await ops(() => add('200', 'Drive'), says, 'from 0 to 127');
    out.wrongText = await status();
    out.twice = (await ops(() => add('72', 'cutoff'), says, 'would both be')).length;
    out.twiceText = await status();
    out.kept = await page.evaluate(() => document.querySelector('#ccAddName').value);
    out.rename = await ops(async () => { await page.fill('.ccrow[data-cc="71"] input', 'Reso'); await page.press('.ccrow[data-cc="71"] input', 'Enter'); },
                           named, ['71', 'Reso']);
    out.renamed = await card();
    if (shot) await page.screenshot({ path: shot + '-card.png' });

    // Controller lane of the piano roll
    await page.evaluate(() => {
      const tr = lastState.trackList.find(t => (t.clips || []).some(c => c.name === 'Riff'));   // the clip lies on a lane
      return openClipEdit(tr, tr.clips.find(c => c.name === 'Riff'));
    });
    await page.waitForSelector('#ccSel option[value="names"]', { state: 'attached' });
    const lane = () => page.evaluate(() => ({ sel: document.querySelector('#ccSel').value, label: document.querySelector('#ccName').textContent,
      options: [...document.querySelectorAll('#ccSel option')].map(o => o.textContent), bars: document.querySelectorAll('#ccLane .ccbar').length }));
    out.lane = await lane();
    await page.selectOption('#ccSel', '71');
    out.laneReso = await lane();
    await page.locator('#ccLane').scrollIntoViewIfNeeded();
    const b = await page.locator('#ccScroll').boundingBox();
    out.draw = await ops(async () => {
      await page.mouse.move(b.x + 3, b.y + b.height * 0.8);
      await page.mouse.down();
      await page.mouse.move(b.x + 40, b.y + b.height * 0.3, { steps: 6 });
      const saved = page.waitForResponse(rs => (rs.request().postData() || '').includes('"setControllers"'), { timeout: 20000 }).catch(() => {});
      await page.mouse.up();
      await saved;
    }, () => document.querySelectorAll('#ccLane .ccbar').length);
    out.laneDrawn = await lane();
    if (shot) await page.screenshot({ path: shot + '-lane.png' });
    await page.selectOption('#ccSel', 'names');
    await page.waitForFunction(() => document.activeElement.id === 'ccAddName', null, { timeout: 20000 }).catch(() => {});
    out.back = await page.evaluate(() => ({ focus: document.activeElement.id, sel: ccShown }));

    out.del = await ops(() => page.click('.ccrow[data-cc="71"] button'), named, ['71', null]);
    out.after = await card();

    // The device goes and comes back: the open card says so by itself, without
    // an op, and leaves the field in use alone
    if (arg('sink')) {
      const line = async (re) => {
        await page.waitForFunction(s => new RegExp(s).test(document.querySelector('#extMidiLine').textContent), re, { timeout: 20000 }).catch(() => {});
        return card();
      };
      const see = async (name) => {
        if (!shot) return;
        await page.screenshot({ path: shot + name });
      };
      // The menu Port follows by itself, in the view and in the list
      const inMenu = (want) => page.waitForFunction(([name, want]) => {
        const o = [...document.querySelector('.onecard .dvel[data-param="Port"] select, .onecard [data-setting="Port"]').options].find(o => o.value.startsWith(name));
        return !!o === want && { port: o ? o.value : '' };
      }, [arg('sink'), want], { timeout: 15000 }).then(h => h.jsonValue()).catch(() => null);
      await page.fill('#ccAddName', 'Drive');
      plugIn();
      out.menuNew = await inMenu(true);
      out.menuKept = await page.evaluate(() => [document.querySelector('.dvel[data-param="Port"] select').value, document.querySelector('#ccAddName').value, document.activeElement.id]);
      await page.fill('#ccAddName', '');
      if (shot) await page.screenshot({ path: shot + '-new.png' });
      unplug();
      out.menuGone = await inMenu(false);
      await page.click('#dvAll');
      plugIn();
      out.menuList = await inMenu(true);
      await page.click('#dvBuiltin');
      await page.waitForSelector('.dvel[data-param="Port"]');
      const port = out.sinkPort = (out.menuList || {}).port;
      await page.evaluate(p => api('setParameter', { plugin: 'Hardware', settings: { Port: p } }), port);
      out.plugged = await line('^Plays ' + port);
      await quiet();
      await page.fill('#ccAddName', 'Drive');
      const k = sent.length;
      unplug();
      out.gone = await line('is not there');
      await see('-gone.png');
      await page.focus('.dvel[data-param="Port"] select');   // where the focus is after choosing a port
      plugIn();
      out.returned = await line('^Plays ');
      await see('-back.png');
      out.field = await page.evaluate(() => [document.querySelector('#ccAddName').value, document.activeElement.tagName]);
      out.quietly = sent.length === k;
      await page.fill('#ccAddName', '');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  unplug();
  await browser.close();
  console.log(JSON.stringify(out));
})();

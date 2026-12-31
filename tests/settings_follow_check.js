// The settings dialog follows OSC, the Mackie Control, Push 2 and the port of
// Sync in while it is open
// (settings_follow_flow in run_tests.py): headless Chromium (playwright,
// NODE_PATH) at 1366 x 768 and phone size, test project mackie-modes open, OSC
// listening on --osc. The buttons of the device run the op `mackie`, so the
// script calls it from outside the page. With --midi also Push 2 on the Midi
// Through loopback (aseqsend) and Sync in with a MIDI device that comes and goes
// (tests/midi2_sink.py).
//   node tests/settings_follow_check.js --port <port> --osc <port> [--midi <device name>] [--shots <folder>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');
const dgram = require('dgram');
const path = require('path');
const { spawn, execFileSync } = require('child_process');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), osc = +arg('osc'), shots = arg('shots'), midi = arg('midi');
const LOOP = 'Midi Through Port-0';
const SIZES = { desktop: { width: 1366, height: 768 }, phone: { width: 390, height: 844 } };

const pad = (s) => { const b = Buffer.from(s + '\0'); return Buffer.concat([b, Buffer.alloc((4 - b.length % 4) % 4)]); };
const sendOsc = (address) => new Promise((res, rej) => {
  const s = dgram.createSocket('udp4');
  s.send(Buffer.concat([pad(address), pad(',')]), osc, '127.0.0.1', e => { s.close(); if (e) rej(e); else res(); });
});

const cc = (n) => execFileSync('aseqsend', ['-p', '14:0', 'B0 ' + n + ' 7F'], { timeout: 10000 });   // a button of Push 2
const plugIn = (name) => spawn('python3', [path.join(__dirname, 'midi2_sink.py'), '--name', name, '--midi1', '--duplex'], { stdio: 'ignore' });
const unplug = (p) => new Promise(res => { if (!p || p.exitCode !== null || p.signalCode) { res(); return; } p.on('exit', res); p.kill(); });

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  for (const [size, viewport] of Object.entries(SIZES)) {
    const o = out[size] = {};
    let device = null;
    const page = await browser.newPage({ viewport });
    const other = await browser.newPage();   // "outside": the device, another window
    page.on('pageerror', e => out.errors.push(size + ': ' + String(e)));
    const run = (op, params) => other.evaluate(([a, b]) => api(a, b, false), [op, params]);
    const until = (sel, text) => page.waitForFunction(([q, t]) => (document.querySelector(q) || {}).textContent?.includes(t), [sel, text], { timeout: 10000 })
      .then(() => true, () => false);
    const mackie = () => page.evaluate(() => [document.querySelector('select[name="mackieMode"]').value,
      document.querySelector('#mackieVpots').textContent, document.querySelector('#mackieValues').textContent]);
    try {
      await other.goto(`http://127.0.0.1:${port}/ui`);
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
      await other.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
      await run('mackie', { mode: 'pan', track: 'Keys' });
      await page.evaluate(() => document.querySelector('#audioBtn').click());   // folded into the menu on the phone
      await page.waitForSelector('#oscStatus', { timeout: 10000 });

      // OSC: the last message, then another one while a field is being typed in
      await sendOsc('/unidaw/section/Nope1');
      o.osc = await until('#oscStatus', '/unidaw/section/Nope1');
      const portField = page.locator('#oscRows input[type="number"]');
      await portField.fill('1234');
      await sendOsc('/unidaw/section/Nope2');
      o.oscTyping = await until('#oscStatus', '/unidaw/section/Nope2');
      o.typed = await portField.inputValue();
      await portField.fill(String(osc));
      await page.evaluate(() => document.activeElement.blur());
      await page.waitForTimeout(500);
      await page.click('#oscAddresses summary');
      o.addresses = await page.isVisible('#oscAddresses pre') && (await page.textContent('#oscAddresses pre')).includes('/unidaw/plugin/<module>/<parameter>');
      if (shots) await page.screenshot({ path: `${shots}/osc-${size}.png` });
      const allow = page.locator('#oscRows input[placeholder="this computer only"]');
      await allow.fill('my tablet');
      await allow.press('Tab');
      o.allow = await page.textContent('#oscRefused', { timeout: 5000 });   // in the section: the dialog can cover the status line
      await page.evaluate(() => document.activeElement.blur());
      await run('oscSettings', { enabled: false });
      o.oscOff = await until('#oscStatus', 'Off') && await page.evaluate(() => document.querySelector('#oscRows select').value) === '0';
      await run('oscSettings', { enabled: true });

      // Mackie: buttons Send and Plug-in, a V-Pot, Select
      o.pan = await mackie();
      await run('mackie', { mode: 'send' });
      await until('#mackieVpots', 'sends into');
      o.send = await mackie();
      await page.locator('#mackieStatus').scrollIntoViewIfNeeded();
      if (shots) await page.screenshot({ path: `${shots}/mackie-send-${size}.png` });
      const edge = await other.evaluate(async () => {
        const m = await api('mackie', {}, false), r = await api('routing', {}, false);
        return r.edges.find(e => e.to === m.target.plugin && Math.abs(e.level - 0.2) < 0.001);
      });
      await run('setEdge', { from: edge.from, to: edge.to, level: 0.5 });
      o.value = await until('#mackieValues', 'Keys 50 %');
      await run('setEdge', { from: edge.from, to: edge.to, level: 0.2 });
      await run('mackie', { mode: 'plugin', track: 'Bass' });
      await until('#mackieVpots', 'Bass: 4OSC');
      await page.waitForSelector('select[name="mackieTrack"]', { timeout: 5000 });
      o.plugin = await mackie();
      o.track = await page.inputValue('select[name="mackieTrack"]');
      await page.locator('#mackieStatus').scrollIntoViewIfNeeded();
      o.inside = await page.evaluate(() => [...document.querySelectorAll('#oscRows > *, #mackieRows > *')].every(e => {
        const b = e.getBoundingClientRect();
        return b.left >= 0 && b.right <= innerWidth && b.width > 0;
      }));
      if (shots) await page.screenshot({ path: `${shots}/mackie-plugin-${size}.png` });
      if (!midi) continue;

      // Push 2: plugged in, another track, Device, a list that has the focus
      const pads = () => page.inputValue('select[name="push2Track"]');
      o.pushOff = await until('#push2Status', 'Not found');
      await run('push2', { port: LOOP, track: 'Keys' });
      o.pushOn = await until('#push2Status', 'Connected: ' + LOOP + ' · pads play Keys · encoders: volume/pan');
      await page.waitForSelector('select[name="push2Track"]', { timeout: 5000 });
      await page.waitForFunction(() => document.querySelector('#push2Display').src.startsWith('data:'), null, { timeout: 5000 });
      const picture = await page.$('#push2Display');
      await run('push2', { track: 'Bass' });
      o.pushTrack = await until('#push2Status', 'pads play Bass') && await pads();
      cc('6E');
      o.pushMode = await until('#push2Status', 'encoders: plugin knobs');
      o.picture = await picture.evaluate(e => e.isConnected);   // rows not drawn anew: the picture does not blink
      await picture.scrollIntoViewIfNeeded();
      if (shots) await page.screenshot({ path: `${shots}/push2-${size}.png` });
      await page.focus('select[name="push2Track"]');
      await run('push2', { track: 'Keys' });
      o.pushFocus = await until('#push2Status', 'pads play Keys') && await pads();
      await page.evaluate(() => document.activeElement.blur());
      o.pushBlur = await page.waitForFunction(() => document.querySelector('select[name="push2Track"]').value === 'Keys', null, { timeout: 5000 })
        .then(() => true, () => false);
      cc('70');
      await until('#push2Status', 'encoders: volume/pan');
      await run('push2', { port: '' });
      o.pushGone = await until('#push2Status', 'Not found') && await page.locator('select[name="push2Track"]').count() === 0;

      // Sync in: the device of the chosen port goes and comes back
      const name = midi + ' ' + size;
      device = plugIn(name);
      let chase = null;
      for (let i = 0; i < 60 && !chase; ++i) {
        chase = ((await run('midiChase', {})).ports || []).find(p => p.includes(name));
        if (!chase) await page.waitForTimeout(250);
      }
      if (!chase) throw new Error('no port of ' + name);
      await run('midiChase', { port: chase });
      o.chase = await until('#midiChaseStatus', 'Start the MTC source') && await page.inputValue('select[name="midiChasePort"]') === chase;
      await unplug(device);
      o.chaseGone = await until('#midiChaseStatus', chase + ' is not connected');
      await page.locator('#midiChaseStatus').scrollIntoViewIfNeeded();
      if (shots) await page.screenshot({ path: `${shots}/sync-in-gone-${size}.png` });
      device = plugIn(name);
      o.chaseBack = await until('#midiChaseStatus', 'Start the MTC source');
      if (shots) await page.screenshot({ path: `${shots}/sync-in-back-${size}.png` });
      await run('midiChase', { port: '' });
      o.chaseOff = await page.waitForFunction(() => document.querySelector('#midiChaseStatus').hidden
        && document.querySelector('select[name="midiChasePort"]').value === '', null, { timeout: 5000 }).then(() => true, () => false);
    } catch (e) {
      out.errors.push(size + ': ' + String(e).split('\n')[0]);
    } finally {
      await unplug(device);
      await page.close();
      await other.close();
    }
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

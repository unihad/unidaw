// Choice of the audio interface in the settings (audio_device_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) at 1366x768 and the settings (#audioBtn):
// Output (#audioOut) and Input (#audioIn) show the pair in use; Input None,
// Output <alt>, Input and Output back each send one audioSettings with the
// device, the dialog redraws with the new value.
//   node tests/audio_device_check.js --port <port> --alt <output device> [--shots <dir>]
// With --gone (the chosen output has vanished, own instance of the test):
// the settings show it as a disabled entry with a warning line, choosing
// <alt> sends one audioSettings and the warning goes.
//   node tests/audio_device_check.js --port <port> --alt <output device> --gone 1 [--shots <dir>]
// Output: one JSON line with the values, the sent commands and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const alt = arg('alt');
const shots = arg('shots');
const goneMode = !!arg('gone');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: [], answers: 0 };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('seen')) { localStorage.clear(); sessionStorage.setItem('seen', '1'); } } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    const isDeviceSet = (req) => {
      if (!req.url().endsWith('/command') || req.method() !== 'POST') return null;
      try {
        const b = JSON.parse(req.postData() || '{}');
        return b.op === 'audioSettings' && ('outputDevice' in b || 'inputDevice' in b) ? b : null;
      } catch (e) { return null; }
    };
    page.on('request', req => { const b = isDeviceSet(req); if (b) out.sent.push(b); });
    page.on('response', res => { if (isDeviceSet(res.request())) out.answers++; });
    await page.goto(url);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && tree.nodes && tree.nodes.length >= 1, null, { timeout: 30000 });
    await page.waitForSelector('#audioBtn', { state: 'visible', timeout: 30000 });
    await page.waitForTimeout(500);

    if (goneMode) {
      const state = () => page.evaluate(() => {
        const sel = document.querySelector('#audioOut'), o = sel.selectedOptions[0], w = document.querySelector('#audioOutGone');
        const b = w && w.getBoundingClientRect();
        return { text: o.textContent, disabled: o.disabled, options: [...sel.options].filter(x => !x.disabled).map(x => x.value),
                 warning: w ? w.textContent : '', inWindow: !b || (b.width > 0 && b.left >= 0 && b.right <= innerWidth && b.top >= 0 && b.bottom <= innerHeight),
                 inputWarning: !!document.querySelector('#audioInGone'), device: document.querySelector('#setAudio .setval').textContent };
      });
      await page.click('#audioBtn');
      await page.waitForSelector('#audioOut', { state: 'visible', timeout: 20000 });
      out.before = await state();
      await shot('audio-gone-desktop.png');
      if (shots) {
        await page.setViewportSize({ width: 390, height: 844 });
        await page.waitForTimeout(400);
        if (!(await page.$('#audioOut'))) await page.evaluate(() => doAudioSettings());
        await page.waitForSelector('#audioOut', { state: 'visible', timeout: 10000 });
        await page.locator('#audioOut').scrollIntoViewIfNeeded();
        await page.waitForTimeout(300);
        out.phone = await state();
        await shot('audio-gone-phone.png');
        await page.setViewportSize({ width: 1366, height: 768 });
        await page.waitForTimeout(400);
        if (!(await page.$('#audioOut'))) await page.click('#audioBtn');
        await page.waitForSelector('#audioOut', { state: 'visible', timeout: 10000 });
      }
      await page.selectOption('#audioOut', alt);
      await page.waitForFunction(() => !document.querySelector('#audioOutGone'), null, { timeout: 20000 });
      out.after = await state();
      await shot('audio-gone-chosen-desktop.png');
      return;
    }

    await page.click('#audioBtn');
    await page.waitForSelector('#audioOut', { state: 'visible', timeout: 20000 });
    out.out = await page.locator('#audioOut').inputValue();
    out.in = await page.locator('#audioIn').inputValue();
    out.outOptions = await page.locator('#audioOut option').evaluateAll(os => os.map(o => o.value));
    out.inOptions = await page.locator('#audioIn option').evaluateAll(os => os.map(o => o.value));
    out.labels = await page.evaluate(() => ['#audioOut', '#audioIn'].map(s => document.querySelector(s).previousElementSibling.textContent));
    await shot('audio-device-desktop.png');

    // one choice: select, wait for the answer and the redraw
    const choose = async (sel, value) => {
      if ((await page.locator(sel).inputValue()) === value) return;
      const n = out.answers;
      await page.selectOption(sel, value);
      for (let i = 0; i < 300 && out.answers <= n; i++) await page.waitForTimeout(100);
      await page.waitForTimeout(300);
      await page.waitForSelector(sel, { state: 'visible', timeout: 10000 });
    };
    await choose('#audioIn', '');
    out.afterNone = await page.locator('#audioIn').inputValue();
    out.status = await page.evaluate(() => sayMsg);
    await choose('#audioOut', alt);
    await choose('#audioIn', out.in);
    await choose('#audioOut', out.out);

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(400);
      if (!(await page.$('#audioOut'))) await page.evaluate(() => doAudioSettings());
      await page.waitForSelector('#audioOut', { state: 'attached', timeout: 10000 });
      await page.locator('#audioOut').scrollIntoViewIfNeeded();
      await page.waitForTimeout(300);
      await shot('audio-device-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

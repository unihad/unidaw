// Status line after "Reload" of a plugin host (sandbox_reload_toast_flow in
// run_tests.py). Opens the Flow UI of a unidaw instance with the plugin
// sandbox (one TestGain module) in headless Chromium (playwright, NODE_PATH)
// and kills its host from here: first crash → the host comes back by itself
// and the status line says so; second crash → blocked, the status line
// offers Reload; a click on it → "… reloaded" stays, no later poll replaces
// it with the old crash text. Before that it reads the texts of the choice
// "Runs …" in the card of the module (tooltip and options).
//   node tests/sandbox_reload_toast_check.js --port <port> [--size 1366x768] [--shot <png>]
// Output: one JSON line {hosting, back, down, reloadButton, said, after, state, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const [width, height] = arg('size', '1366x768').split('x').map(Number);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    // the page knows the sandbox state (first poll of /position done)
    await page.waitForFunction(() => typeof lastSandboxSeq !== 'undefined' && lastSandboxSeq !== null
      && lastState && lastState.routing && lastState.routing.plugins.some(p => p.sandbox), null, { timeout: 30000 });
    // every message of the status line from here on
    await page.evaluate(() => {
      window.__said = [];
      const orig = say;
      window.say = (msg, err, action) => { window.__said.push(msg || ''); return orig(msg, err, action); };
    });
    const sandbox = () => page.evaluate(async () => {
      const r = await api('routing', {}, false);
      return (r.plugins || []).find(p => p.sandbox).sandbox;
    });
    const status = () => page.evaluate(() => document.querySelector('#status .msg')?.textContent || '');

    // 0. the choice "Runs …" in the card: tooltip and options as the user reads them
    out.hosting = await page.evaluate(() => {
      const sel = hostingRow(lastState.routing.plugins.find(p => p.sandbox)).querySelector('.hostsel');
      return [sel.title, ...[...sel.options].map(o => o.textContent)];
    });

    // 1. crash: back by itself — said once
    let sb = await sandbox();
    process.kill(sb.pid, 'SIGKILL');
    await page.waitForFunction(() => window.__said.some(m => m.includes('was reloaded with its last known state')),
      null, { timeout: 15000 });
    out.back = await status();

    // 2. second crash within 60 s: blocked, Reload in the status line
    sb = await sandbox();
    process.kill(sb.pid, 'SIGSEGV');
    await page.waitForSelector('#status .toastbtn', { timeout: 15000 });
    out.down = await status();
    out.reloadButton = await page.textContent('#status .toastbtn');

    // 3. Reload: "… reloaded" and no old crash text after it
    await page.evaluate(() => { window.__said = []; });
    await page.click('#status .toastbtn');
    await page.waitForFunction(() => window.__said.some(m => m.endsWith(' reloaded')), null, { timeout: 15000 });
    await page.waitForTimeout(2500);   // several polls of /position (2 Hz)
    out.said = await page.evaluate(() => window.__said);
    out.after = await status();
    out.state = (await sandbox()).state;
    if (shot) await page.screenshot({ path: shot });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

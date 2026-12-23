// Mono export in the export popover (render_mono_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) at 1366x768 with an open song and opens the export popover:
// Channels shows Stereo by default; with Mono, "Export file" sends render
// with channels 1, "Export stems" renderStems with channels 1 and "Batch
// export" renderBatch with channels 1 (all three really render); the popover
// opens again with Mono; Stereo sends no channels.
//   node tests/render_mono_check.js --port <port> --file <path without extension> [--shots <dir>]
// Output: one JSON line with the sent commands, the answers and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const file = arg('file');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: [], answers: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('seen')) { localStorage.clear(); sessionStorage.setItem('seen', '1'); } } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    page.on('request', req => {
      if (!req.url().endsWith('/command') || req.method() !== 'POST') return;
      let body = {};
      try { body = JSON.parse(req.postData() || '{}'); } catch (e) {}
      if (['render', 'renderStems', 'renderBatch'].includes(body.op)) out.sent.push(body);
    });
    page.on('response', async res => {
      if (!res.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(res.request().postData() || '{}'); } catch (e) {}
      if (!['render', 'renderStems', 'renderBatch'].includes(body.op)) return;
      try { out.answers.push(await res.json()); } catch (e) {}
    });
    await page.goto(url);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && tree.nodes && tree.nodes.length >= 1, null, { timeout: 30000 });
    await page.waitForSelector('#renderBtn', { state: 'visible', timeout: 30000 });
    await page.waitForTimeout(500);

    const openExport = async () => {
      if (!(await page.$('#swatchPop'))) await page.click('#renderBtn');
      await page.waitForSelector('#exportChannels', { state: 'visible', timeout: 10000 });
    };
    const fileField = () => page.locator('#swatchPop input[type="text"]');
    const waitSent = async n => { for (let i = 0; i < 300 && out.answers.length < n; i++) await page.waitForTimeout(100); };

    await openExport();
    out.defaultChannels = await page.locator('#exportChannels').inputValue();
    out.labels = await page.locator('#exportChannels option').allTextContents();
    await page.selectOption('#exportChannels', '1');
    await fileField().fill(file);
    await shot('render-mono-desktop.png');
    await page.locator('#swatchPop button', { hasText: /^Export file$/ }).click();
    await waitSent(1);

    await openExport();
    out.reopened = await page.locator('#exportChannels').inputValue();
    await fileField().fill(file + '-stems');
    await page.locator('#swatchPop input[type="checkbox"]').first().check();
    await page.locator('#swatchPop button', { hasText: /^Export stems$/ }).click();
    await waitSent(2);

    await openExport();
    await page.locator('#swatchPop input[type="checkbox"]').first().uncheck();
    await fileField().fill(file + '-batch');
    await page.locator('#swatchPop button', { hasText: /^Batch export$/ }).click();
    await waitSent(3);

    await openExport();
    await page.locator('#swatchPop input[type="checkbox"]').first().uncheck();   // Stems stays remembered
    await page.selectOption('#exportChannels', '2');
    await fileField().fill(file + '-stereo');
    await page.locator('#swatchPop button', { hasText: /^Export file$/ }).click();
    await waitSent(4);

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(400);
      // on the phone Export sits in the ⋯ menu — the screenshot only needs the popover
      if (!(await page.$('#swatchPop'))) await page.evaluate(() => doRender());
      await page.waitForSelector('#exportChannels', { state: 'attached', timeout: 10000 });
      await page.selectOption('#exportChannels', '1');
      await page.locator('#exportChannels').scrollIntoViewIfNeeded();
      await page.waitForTimeout(300);
      await shot('render-mono-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

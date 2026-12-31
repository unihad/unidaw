// Confirmation of "Compact…" (compact_names_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), clicks the button in the song tree twice: the first dialog is
// cancelled, the second one confirmed.
//   node tests/compact_names_check.js --port <port>
// Output: one JSON line {dialogs, opsCancel, ops, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];

(async () => {
  const browser = await chromium.launch();
  const out = { dialogs: [], errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    let ops = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { const op = JSON.parse(rq.postData() || '{}').op; if (/^treeCompact/.test(op)) ops.push(op); } catch (e) {}
    });
    let accept = false;
    page.on('dialog', async d => { out.dialogs.push(d.message()); await (accept ? d.accept() : d.dismiss()); });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.click('#compactBtn');
    for (const t0 = Date.now(); Date.now() - t0 < 30000 && out.dialogs.length < 1; ) await page.waitForTimeout(100);
    await page.waitForTimeout(500);
    out.opsCancel = ops;

    ops = [];
    accept = true;
    const done = page.waitForResponse(rs => rs.url().endsWith('/command') && /"op":\s*"treeCompact"/.test(rs.request().postData() || ''),
                                      { timeout: 30000 });
    await page.click('#compactBtn');
    await done;
    await page.waitForTimeout(500);
    out.ops = ops;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

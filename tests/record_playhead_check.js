// Record starts at the playhead (record_from_playhead_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the armed MIDI track Keys and the sections Verse (0-8 s) and
// Break (8-12 s) and presses R:
// - after a click in the ruler at 5 s, and again after the stop;
// - with Break selected; with Break selected and then the ruler at 5 s;
// - with neither: from the playhead, the next take from the same place;
// - with the loop on Break and the cursor at 5 s: from the loop start.
//   node tests/record_playhead_check.js --port <port> [--shots <dir>]
// Output: one JSON line {<case>: {section, start, status, from}, errors}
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
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      try {
        const b = JSON.parse(rs.request().postData() || '{}');
        if (b.op === 'record') sent.push({ ...b, reply: await rs.json() });
      } catch (e) {}
    });
    const open = async () => {
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('.section[data-name="Break"]', { timeout: 30000 });
      await page.waitForTimeout(800);
    };
    const rec = on => page.waitForFunction(on => $('#recBtn').classList.contains('rec') === on, on, { timeout: 15000 });
    const until = async n => { for (let i = 0; i < 150 && sent.length < n; i++) await page.waitForTimeout(100); };
    // R, the status line, R again
    const take = async (name) => {
      const k = sent.length;
      await page.keyboard.press('r');
      await page.waitForFunction(() => /^recording /.test($('#status').textContent.trim()) || /recording Keys/.test($('#status').textContent), null, { timeout: 15000 });
      const status = await page.evaluate(() => $('#status').textContent);
      await rec(true);
      await page.waitForTimeout(400);
      if (shots) await page.screenshot({ path: path.join(shots, `agent-daw-record-${name}.png`) });
      await page.keyboard.press('r');
      await until(k + 2);
      await rec(false);
      await page.waitForTimeout(700);
      const s = sent[k] || {};
      out[name] = { section: s.section, start: s.start, from: (s.reply || {}).start, status };
    };
    const ruler = async t => {
      const b = await page.locator('#linearRuler').boundingBox();
      await page.mouse.click(b.x + t * await page.evaluate(() => pps), b.y + b.height - 4);
      await page.waitForTimeout(300);
    };
    const section = async () => {
      await page.locator('.section[data-name="Break"]').click({ position: { x: 12, y: 8 } });
      await page.waitForFunction(() => selectedSection === 'Break', null, { timeout: 5000 });
      await page.waitForTimeout(500);
    };

    await open();
    await ruler(5);
    out.hint = await page.evaluate(() => $('#status').textContent);
    await take('ruler');
    await take('again');
    await section();
    await take('section');
    await ruler(5);
    await take('sectionRuler');

    // Neither cursor nor selection: play, stop, R
    await open();
    await page.evaluate(async () => { setCursor(null); await api('loop', {}); await api('play', { on: true, from: 2 }); });
    await page.waitForTimeout(600);
    await page.evaluate(() => api('play', { on: false }));
    await page.waitForTimeout(700);
    out.free = await page.evaluate(() => [cursorPos, selectedSection, playPos]);
    await take('playhead');
    await take('playheadAgain');

    await page.evaluate(() => api('loop', { section: 'Break', on: true }));
    await ruler(5);
    await take('loop');
    await page.evaluate(() => api('loop', {}));

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await open();
      await take('phone');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();

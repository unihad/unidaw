// unidaw quits or crashes under the open Flow UI (unidaw_gone_flow in
// run_tests.py). Headless Chromium (playwright, NODE_PATH). The test owns the
// process: this script prints "kill", "start-same" or "start-new" (same or
// new token) and waits for "ok" on stdin.
//   node tests/unidaw_gone_check.js --port <port> [--shots <folder>]
// Output: at the end one JSON line {before, same, desktop, phone, errors}
const { chromium } = require('playwright');
const lines = require('readline').createInterface({ input: process.stdin })[Symbol.asyncIterator]();

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');
const ask = async (word) => { console.log(word); await lines.next(); };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    for (const [name, viewport] of [['desktop', { width: 1366, height: 768 }], ['phone', { width: 390, height: 844 }]]) {
      const page = await browser.newPage({ viewport });
      // without unidaw every request fails, that is the point here
      page.on('pageerror', e => { if (!/Failed to fetch/.test(String(e))) out.errors.push(name + ': ' + e); });
      const shot = async (what) => { if (shots) await page.screenshot({ path: `${shots}/agent-daw-unidaw-gone-${name}-${what}.png` }); };
      const song = () => page.waitForFunction(() => tree && document.querySelector('#addAudioBtn'), null, { timeout: 30000 });
      const barText = (part) => page.waitForFunction(p => {
        const b = document.querySelector('#goneBar');
        return b.offsetWidth && b.textContent.includes(p);
      }, part, { timeout: 15000 });
      const bar = () => page.evaluate(() => {
        const b = document.querySelector('#goneBar').getBoundingClientRect();
        return { text: document.querySelector('#goneText').textContent, reload: !!document.querySelector('#goneReload').offsetWidth,
                 inside: b.left >= 0 && b.top >= 0 && b.right <= innerWidth && b.bottom <= innerHeight };
      });
      // the click itself, wherever the control sits at this size
      const click = async (sel) => {
        await page.evaluate(s => { say(''); document.querySelector(s).click(); }, sel);
        await page.waitForFunction(() => /does not answer/.test(document.querySelector('#status').textContent), null, { timeout: 10000 });
        return page.textContent('#status');
      };

      await page.goto(`http://127.0.0.1:${port}/ui`);
      await song();

      if (name === 'desktop') {
        await page.waitForTimeout(2500);   // two polls of GET /progress
        out.before = await page.isVisible('#goneBar');
        await ask('kill');
        await barText('does not answer');
        await ask('start-same');
        await page.waitForFunction(() => !document.querySelector('#goneBar').offsetWidth, null, { timeout: 15000 });
        await song();
        out.same = { bar: await page.isVisible('#goneBar'), song: await page.evaluate(() => !!tree) };
      }

      const q = out[name] = {};
      await ask('kill');
      await barText('does not answer');
      q.down = await bar();
      q.play = await click('#playBtn');
      q.track = await click('#addAudioBtn');
      await shot('down');
      await ask('start-new');
      await barText('reload this page');
      q.back = await bar();
      q.status = await page.textContent('#status');
      await shot('back');
      await Promise.all([page.waitForNavigation(), page.click('#goneReload')]);
      await song();
      const n = await page.evaluate(async () => (await api('state')).trackList.length);
      await page.evaluate(() => document.querySelector('#addAudioBtn').click());
      await page.waitForFunction(() => /added audio track/.test(document.querySelector('#status').textContent), null, { timeout: 15000 });
      q.after = { bar: await page.isVisible('#goneBar'), song: await page.evaluate(() => !!tree),
                  tracks: await page.evaluate(async () => (await api('state')).trackList.length) - n };
      await page.close();

      if (name === 'desktop') {   // the phone starts from the first token again
        await ask('kill');
        await ask('start-same');
      }
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
  process.exit(0);
})();

// Split… of the Reference panel in the Flow UI (split_window_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with a reference mix.wav in the project:
// the files come from the file dialog, never from a typed path. The reply of
// splitLayer gets a level with a float tail (-19.400000000000002), as the
// daemon can send it.
//   node tests/split_window_check.js --port <port> --files <dir with chords.wav, pad.wav> [--shot <dir>]
// Output: one JSON line {desktop, phone, prompts, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), files = arg('files'), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { prompts: 0, errors: [] };

  async function walk (name, opts) {
    const o = out[name] = {};
    const ctx = await browser.newContext(opts);
    const page = await ctx.newPage();
    const sent = [];
    page.on('pageerror', e => out.errors.push(name + ': ' + e));
    page.on('dialog', d => { out.prompts++; d.dismiss(); });
    await page.route('**/command', async route => {
      const body = JSON.parse(route.request().postData() || '{}');
      if (body.op !== 'splitLayer') return route.continue();
      sent.push(body);
      const reply = await route.fetch();
      const json = await reply.json();
      if (json.parts) json.parts[1].levelDb = -19.400000000000002;
      return route.fulfill({ response: reply, json });
    });
    const choose = async (button, names) => {
      const [chooser] = await Promise.all([page.waitForEvent('filechooser', { timeout: 5000 }), page.click(button)]);
      await chooser.setFiles(names.map(n => path.join(files, n)));
    };
    const names = () => page.$$eval('#splitRows input', l => l.map(i => i.value));
    const locked = () => page.$eval('#splitGo', b => b.disabled);
    const open = async () => {
      await page.click('#refPartMenu');
      await page.click('#refSplitBtn');
      await page.waitForSelector('#splitDlg');
    };
    const snap = async (what) => { if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-split-window-${what}-${name}.png`) }); };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree === 'object' && tree && refFile(), null, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.evaluate(() => showComponent('reference'));
    await page.waitForSelector('#refPartMenu', { state: 'visible', timeout: 10000 });

    await open();
    o.start = [await page.textContent('#splitTarget'), await locked()];
    await choose('#splitAddBtn', ['chords.wav']);
    o.one = [await names(), await locked()];
    await choose('#splitAddBtn', ['chords.wav', 'pad.wav']);
    o.two = [await names(), await locked()];
    await page.click('#splitRows .splitrow:nth-child(2) button');
    o.removed = await names();
    Object.assign(o, await page.evaluate(() => {
      const els = [document.querySelector('#splitDlg'), ...document.querySelectorAll('#splitDlg button, #splitDlg input:not([type=file])')];
      return { inside: els.every(e => { const r = e.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    }));
    await snap('files');

    // A name the daemon refuses: the window stays with its entries
    await page.fill('#splitRows .splitrow:nth-child(2) input', 'rest');
    await page.click('#splitGo');
    await page.waitForFunction(() => /unique plain name/.test(document.querySelector('#status .msg').textContent), null, { timeout: 20000 });
    o.wrong = { open: await page.isVisible('#splitDlg'), names: await names(), say: await page.textContent('#status .msg') };

    await page.fill('#splitRows .splitrow:nth-child(2) input', 'soft pad');
    sent.length = 0;
    await page.click('#splitGo');
    await page.waitForSelector('#aList .res[data-op="splitLayer"] li', { timeout: 60000 });
    o.sent = sent.length === 1 ? sent[0] : sent;
    o.closed = await page.waitForSelector('#splitDlg', { state: 'detached', timeout: 5000 }).then(() => true);
    o.lines = await page.$$eval('#aList .res[data-op="splitLayer"] li', l => l.map(x => x.textContent));
    await page.$eval('#aList .res[data-op="splitLayer"]', e => e.scrollIntoView({ block: 'center' }));
    await snap('card');

    await page.evaluate(() => showComponent('reference'));
    await open();
    await choose('#splitTargetBtn', ['pad.wav']);
    o.other = await page.textContent('#splitTarget');
    await page.keyboard.press('Escape');
    o.esc = await page.$('#splitDlg') === null;
    await ctx.close();
  }

  try {
    await walk('desktop', { viewport: { width: 1366, height: 768 } });
    await walk('phone', { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

// The producer chat in the Agent tab of the Flow UI (producer_chat_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) whose agent CLI (stub) already runs:
// a slow step shows its op with pulsing dots, then the box of its changes;
// "Undo this step"; a question at the end of a step stands out; a track the
// agent creates shows in the timeline while the focus stays in the chat field.
//   node tests/producer_chat_check.js --port <port> --slow <msg> --ask <msg> --add <msg> [--shots <dir>]
// Output: one JSON line {running, done, head, headAfter, ask, plain, added, errors}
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
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 }).catch(async e => {
      // say what the page has: loaded at all, the button, a state
      const seen = await page.evaluate(() => ({
        ready: document.readyState, button: !!document.querySelector('#audioBtn'),
        state: typeof lastState !== 'undefined' && !!(lastState && lastState.ok),
      })).catch(x => String(x).split('\n')[0]);
      throw new Error(`${String(e).split('\n')[0]} — page: ${JSON.stringify(seen)}`);
    });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    const send = async text => {
      const n = await page.$$eval('#agentLog .achanges', els => els.length);
      await page.fill('#agentInput', text);
      await page.press('#agentInput', 'Enter');
      return n;
    };

    // Slow step: the op shows with dots while it runs, then ✓ and the box
    const n = await send(arg('slow'));
    const wait = await page.waitForSelector('#agentLog .amsg.tool .wait', { timeout: 10000 });
    out.running = await wait.evaluate(e => e.parentElement.textContent);
    if (shots) await page.screenshot({ path: path.join(shots, 'agent-daw-producer-chat-running-desktop.png') });
    await page.waitForFunction(k => document.querySelectorAll('#agentLog .achanges').length > k, n, { timeout: 15000 });
    out.done = await page.$$eval('#agentLog .amsg.tool', els => els[els.length - 1].textContent);
    const box = (await page.$$('#agentLog .achanges')).pop();
    out.head = await box.$eval('.ahead span', e => e.textContent);

    await page.click('#agentLog .agentUndoBtn:not(:disabled)');
    await page.waitForFunction(el => el.classList.contains('undone'), box, { timeout: 5000 });
    out.headAfter = await box.$eval('.ahead span', e => e.textContent);

    // A question at the end of a step stands out; a plain answer does not
    await send(arg('ask'));
    const ask = await page.waitForSelector('#agentLog .amsg.ask', { timeout: 10000 });
    out.ask = await ask.evaluate(e => ({ cls: e.className, text: e.textContent, bar: getComputedStyle(e).borderLeftWidth }));
    out.plain = await page.$$eval('#agentLog .amsg', els => els.filter(e => e.textContent.startsWith('Done: ')).map(e => e.className));

    // The agent creates a track: it shows without a click, the focus stays in
    // the chat field (a focused field used to hold back the redraw)
    await send(arg('add'));
    const row = await page.waitForSelector('.ltrow[data-name="Bass"]', { timeout: 10000 }).catch(() => null);
    out.added = { row: !!row, focus: await page.evaluate(() => document.activeElement && document.activeElement.id) };
    if (shots) await page.screenshot({ path: path.join(shots, 'agent-daw-producer-chat-new-track-desktop.png') });
    if (shots) {
      await page.screenshot({ path: path.join(shots, 'agent-daw-producer-chat-desktop.png') });
      const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
      phone.on('pageerror', e => out.errors.push(String(e)));
      await phone.goto(`http://127.0.0.1:${port}/ui`);
      // on the phone the top bar folds #audioBtn into the ⋯ menu: wait for the state
      await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
      await phone.waitForTimeout(800);
      const tab = await phone.$('.docktab[data-tab="agent"]');
      if (tab && await tab.isVisible()) await tab.click();
      await phone.waitForTimeout(1500);
      const el = await phone.$('#agentLog .amsg.ask');
      if (el && await el.isVisible()) await el.scrollIntoViewIfNeeded();
      await phone.screenshot({ path: path.join(shots, 'agent-daw-producer-chat-phone.png') });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

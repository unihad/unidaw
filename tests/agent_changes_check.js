// Changes of the agent in the Flow UI (agent_changes_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) whose agent CLI (stub) already runs, opens the tab Agent, sends a
// message and waits for the box of changes under the answer: the changed
// places are marked, a click on a change marks it again, "Undo this step"
// takes the step back.
//   node tests/agent_changes_check.js --port <port> --text <message> [--shot <png>] [--phone-shot <png>]
// Output: one JSON line {head, items, marked, unmarked, undoDisabled, clickMarked,
//   redrawMarked, headAfter, undoneClass, undoDisabledAfter, title, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const text = arg('text');
const shot = arg('shot');
const phoneShot = arg('phone-shot');

const marked = (page) => page.$$eval('.agentHi', els => els.map(e => e.className.split(' ')[0] + ':' + (e.dataset.name || e.dataset.plugin || '')));

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    const before = await page.$$eval('#agentLog .achanges', els => els.length);

    await page.fill('#agentInput', text);
    await page.press('#agentInput', 'Enter');
    await page.waitForFunction(n => document.querySelectorAll('#agentLog .achanges').length > n
      && !document.querySelector('#agentSendBtn').disabled, before, { timeout: 15000 });
    // the redraw after the new version must keep the marks
    await page.waitForTimeout(1200);
    const box = (await page.$$('#agentLog .achanges')).pop();
    out.head = await box.$eval('.ahead span', e => e.textContent);
    out.items = await box.$$eval('li button', els => els.map(e => e.textContent));
    out.marked = await marked(page);
    out.undoDisabled = await box.$eval('.agentUndoBtn', e => e.disabled);
    if (shot) await page.screenshot({ path: shot });

    // The marks expire; a click on a change marks its place again
    await page.waitForFunction(() => !document.querySelector('.agentHi'), null, { timeout: 10000 });
    out.unmarked = true;
    // Wait for both marks and read them in the same step: a redraw between a
    // wait and a later read can drop a mark (under load, two suite groups)
    await (await box.$$('li button'))[0].click();
    const both = () => {
      const m = [...document.querySelectorAll('.agentHi')].map(e => e.className.split(' ')[0] + ':' + (e.dataset.name || e.dataset.plugin || ''));
      return m.includes('ltrow:Keys') && m.includes('chain:Keys') ? m : null;
    };
    out.clickMarked = await page.waitForFunction(both, null, { timeout: 5000 }).then(h => h.jsonValue())
      .catch(() => marked(page));
    // A redraw of the timeline keeps the mark at once, not only at the next
    // tick (click, redraw and read in one task: no timing)
    out.redrawMarked = await page.evaluate(b => {
      b.querySelector('li button').click();
      renderLinear(lastState);
      return !!document.querySelector('.ltrow.agentHi');
    }, box);

    await (await box.$('.agentUndoBtn')).click();
    await page.waitForFunction(b => b.classList.contains('undone'), box, { timeout: 10000 });
    out.headAfter = await box.$eval('.ahead span', e => e.textContent);
    out.undoneClass = true;
    out.undoDisabledAfter = await box.$eval('.agentUndoBtn', e => e.disabled);
    out.title = await box.$eval('.agentUndoBtn', e => e.title);

    if (phoneShot) {
      const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
      phone.on('pageerror', e => out.errors.push(String(e)));
      await phone.goto(`http://127.0.0.1:${port}/ui`);
      // on the phone the top bar folds #audioBtn into the ⋯ menu: wait for the state
      await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
      await phone.waitForTimeout(800);
      const tab = await phone.$('.docktab[data-tab="agent"]');
      if (tab && await tab.isVisible()) await tab.click();
      await phone.waitForTimeout(1500);
      const el = (await phone.$$('#agentLog .achanges')).pop();
      if (el && await el.isVisible()) await el.scrollIntoViewIfNeeded();
      await phone.screenshot({ path: phoneShot });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

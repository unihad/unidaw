// Stop, Start and New chat in the Agent tab (agent_resume_flow in
// run_tests.py). The stub "claude" does not run yet; an answer that never
// comes is stopped by click, then Start goes on and New chat begins anew.
//   node tests/agent_resume_check.js --port <port> --hold <file> --history <file of the stub> [--shots <dir>]
// Output: one JSON line {first, stopped, resumed, fresh, phone, errors}
const fs = require('fs');
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const open = async (width, height) => {
      const page = await browser.newPage({ viewport: { width, height } });
      page.on('pageerror', e => out.errors.push(String(e)));
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
      await page.waitForTimeout(800);
      await page.evaluate(() => showComponent('agent'));
      await page.waitForFunction(() => agentState, null, { timeout: 5000 });
      return page;
    };
    const page = await open(1366, 768);
    const button = (text) => page.waitForFunction(t => document.querySelector('#agentStartBtn').textContent === t, text, { timeout: 10000 });
    const look = (p = page) => p.evaluate(() => ({
      newChat: document.querySelector('#agentNewChatBtn').getClientRects().length > 0,
      note: [...document.querySelectorAll('#agentLog .amsg.note')].pop()?.textContent,
      cut: document.querySelectorAll('#agentLog .amsg.note.cut').length }));
    const ask = async () => {
      await page.fill('#agentInput', 'What did I ask before?');
      await page.press('#agentInput', 'Enter');
      await page.waitForFunction(() => /asked/.test([...document.querySelectorAll('#agentLog .amsg')].pop().textContent)
        && !agentState.agent.busy, null, { timeout: 10000 });
      return page.evaluate(() => [...document.querySelectorAll('#agentLog .amsg')].pop().textContent);
    };

    await page.click('#agentStartBtn');
    await button('Stop');
    out.first = await look();
    const hold = 'hold ' + arg('hold');
    await page.fill('#agentInput', hold);
    await page.press('#agentInput', 'Enter');
    // Not before the CLI has read the message: until then it keeps no conversation
    for (const end = Date.now() + 15000; !fs.readFileSync(arg('history'), 'utf8').includes(hold);) {
      if (Date.now() > end) throw new Error('the stub did not read the message');
      await page.waitForTimeout(50);
    }
    await page.waitForFunction(() => agentState.agent.busy, null, { timeout: 5000 });
    await page.click('#agentStartBtn');
    await button('Start');
    out.stopped = await look();
    await page.click('#agentStartBtn');
    await button('Stop');
    out.resumed = { ...await look(), answer: await ask() };
    if (shots) await page.screenshot({ path: shots + '/agent-daw-agent-resume-desktop.png' });
    await page.click('#agentStartBtn');
    await button('Start');

    // Phone: New chat inside the window, begins a new conversation
    const phone = await open(390, 844);
    const btn = await phone.waitForSelector('#agentNewChatBtn', { timeout: 5000 });
    await btn.scrollIntoViewIfNeeded();
    out.phone = await phone.evaluate(() => {
      const r = document.querySelector('#agentNewChatBtn').getBoundingClientRect();
      return { inside: r.left >= 0 && r.right <= innerWidth && r.height > 0, scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shots) await phone.screenshot({ path: shots + '/agent-daw-agent-resume-phone.png' });
    await phone.close();

    await page.click('#agentNewChatBtn');
    await button('Stop');
    out.fresh = { ...await look(), answer: await ask() };
    if (shots) await page.screenshot({ path: shots + '/agent-daw-agent-new-chat-desktop.png' });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

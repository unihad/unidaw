// The Agent tab of the Flow UI (agent_cli_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// whose agent CLI already runs, opens the tab Agent, sends a message with
// Enter and waits until its tool call shows a mark and the turn has ended.
//   node tests/agent_chat_check.js --port <port> --text <message> [--shot <png>]
// Output: one JSON line {button, info, before, clis, cli, cliDisabled, lines, sent, inputAfter, sendDisabled, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const text = arg('text');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'agentSend') sent.push(body);
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    out.button = await page.textContent('#agentStartBtn');
    out.info = await page.textContent('#agentInfo');
    out.before = await page.$$eval('#agentLog .amsg', els => els.length);
    out.clis = await page.$$eval('#agentCli option', els => els.map(o => [o.value, o.textContent]));
    out.cli = await page.inputValue('#agentCli');
    out.cliDisabled = await page.isDisabled('#agentCli');

    await page.fill('#agentInput', text);
    await page.press('#agentInput', 'Enter');
    // the turn has ended: the last line is the answer after a tool line with a mark
    await page.waitForFunction(n => {
      const els = [...document.querySelectorAll('#agentLog .amsg')].slice(n);
      return els.some(e => e.classList.contains('tool') && e.querySelector('.ok, .bad'))
        && !document.querySelector('#agentSendBtn').disabled;
    }, out.before, { timeout: 15000 });
    out.lines = await page.$$eval('#agentLog .amsg', (els, n) => els.slice(n).map(e => ({ cls: e.className, text: e.textContent })), out.before);
    out.sent = sent;
    out.inputAfter = await page.inputValue('#agentInput');
    out.sendDisabled = await page.isDisabled('#agentSendBtn');
    if (shot) await page.screenshot({ path: shot });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

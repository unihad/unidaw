// One more message while the agent works (agent_follow_up_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) whose agent CLI (stub) already runs: a slow op, a second message
// with Enter meanwhile — it waits, then the agent got it, one box of changes
// for both —, a request from the search while the agent works, Stop while a
// message waits, phone size. The agent works until this script has seen the
// waiting message: the stub holds until a file in the folder --hold exists
// (--slow holds on <dir>/slow), so a slow machine cannot end the step too early.
//   node tests/agent_follow_up_check.js --port <port> --slow <msg> --also <msg> --hold <dir> [--shots <dir>]
// Output: one JSON line {busy, waiting, got, head, idlePlaceholder, palette, lost, phone, errors}
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const holdFile = name => path.join(arg('hold'), name);
const release = name => fs.writeFileSync(holdFile(name), '');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async (name, p = page) => { if (shots) await p.screenshot({ path: path.join(shots, 'agent-daw-agent-follow-up-' + name + '.png') }); };
    const send = async text => { await page.fill('#agentInput', text); await page.press('#agentInput', 'Enter'); };
    const idle = () => page.waitForFunction(() => agentState && !agentState.agent.busy, null, { timeout: 15000 });
    const running = n => page.waitForFunction(n => document.querySelectorAll('#agentLog .amsg.tool').length > n
      && document.querySelector('#agentLog .amsg.tool .wait'), n, { timeout: 10000 });
    const tools = () => page.$$eval('#agentLog .amsg.tool', els => els.length);
    const last = () => page.$$eval('#agentLog .amsg.user', els => {
      const e = els[els.length - 1];
      return { cls: e.className, text: e.querySelector('.await') && e.querySelector('.await').textContent };
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    await idle();

    // A slow op, meanwhile one more message
    let n = await tools();
    const boxes = await page.$$eval('#agentLog .achanges', els => els.length);
    await send(arg('slow'));
    await running(n);
    out.busy = await page.evaluate(() => ({ send: !document.querySelector('#agentSendBtn').disabled, placeholder: document.querySelector('#agentInput').placeholder }));
    await send(arg('also'));
    await page.waitForSelector('#agentLog .amsg.user.waiting', { timeout: 5000 });
    out.waiting = { ...await last(), field: await page.inputValue('#agentInput') };
    await shot('waiting-desktop');
    release('slow');
    // (seen from the moment it changes: the rest of the step is quick)
    await page.waitForFunction(() => !document.querySelector('#agentLog .amsg.user.waiting'), null, { timeout: 10000 });
    out.got = { ...await last(), working: await page.evaluate(() => {
      const log = [...document.querySelectorAll('#agentLog > *')];
      const own = log.filter(e => e.classList.contains('user')).pop();
      return log.indexOf(own) < log.length - 1;   // the work goes on below the message
    }) };
    await idle();
    await page.waitForFunction(k => document.querySelectorAll('#agentLog .achanges').length > k, boxes, { timeout: 5000 });
    out.head = await page.$$eval('#agentLog .achanges .ahead span', els => els[els.length - 1].textContent);
    out.idlePlaceholder = await page.evaluate(() => document.querySelector('#agentInput').placeholder);
    await shot('got-desktop');

    // A request from the search while the agent works in the chat
    await send('hold ' + holdFile('search'));
    await page.waitForFunction(() => agentState.agent.busy, null, { timeout: 5000 });
    await page.keyboard.press('Control+k');
    await page.waitForSelector('#paletteInput', { state: 'visible', timeout: 5000 });
    await page.fill('#paletteInput', 'Make Bass quieter');
    await page.press('#paletteInput', 'Control+Enter');
    out.palette = { waited: !!await page.waitForSelector('#paletteAgentLog .amsg.user.waiting', { timeout: 5000 }).catch(() => null) };
    release('search');
    out.palette.answer = !!await page.waitForFunction(() => paletteAgent && paletteAgent.ended, null, { timeout: 15000 }).catch(() => null);
    out.palette.log = await page.$$eval('#paletteAgentLog .amsg', els => els.map(e => e.textContent));
    await page.keyboard.press('Escape');
    await page.evaluate(() => closePalette());
    await page.waitForSelector('#paletteInput', { state: 'hidden', timeout: 5000 });   // until then the dialog holds the focus
    await idle();

    // Stop while a message waits: it says that the agent never read it
    await send('hold ' + holdFile('stop'));   // never released: Stop ends it
    await page.waitForFunction(() => agentState.agent.busy, null, { timeout: 5000 });
    await send('One more thing: pan Keys a little to the left, and leave the bass where it is.');
    await page.waitForSelector('#agentLog .amsg.user.waiting', { timeout: 5000 });
    await page.click('#agentStartBtn');
    // (this message: the history of the chat already has a lost one)
    await page.waitForFunction(() => !document.querySelector('#agentLog .amsg.user.waiting'), null, { timeout: 10000 });
    out.lost = await last();
    await shot('stopped-desktop');

    // Phone: the message and its line fit
    const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
    phone.on('pageerror', e => out.errors.push(String(e)));
    await phone.goto(`http://127.0.0.1:${port}/ui`);
    await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await phone.waitForTimeout(800);
    await phone.evaluate(() => showComponent('agent'));
    const line = await phone.waitForSelector('#agentLog .amsg.user.lost', { timeout: 10000 });
    await line.scrollIntoViewIfNeeded();
    out.phone = await phone.evaluate(() => {
      const r = [...document.querySelectorAll('#agentLog .amsg.user.lost')].pop().getBoundingClientRect();
      return { inside: r.left >= 0 && r.right <= innerWidth && r.height > 0, scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    await shot('phone', phone);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

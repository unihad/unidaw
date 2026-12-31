// A message to the agent shows at once and goes out once (agent_send_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) whose agent CLI (stub) already runs, and holds the
// agentSend requests back like a slow unidaw: Enter several times and a click
// on Send, the same text sent again on purpose, an error with Send again, a
// lost reply, the search, a button clicked twice, phone size.
//   node tests/agent_send_check.js --port <port> [--shots <dir>]
// Output: one JSON line {sending, twice, sent, failed, again, lostReply, palette, paletteError, button, phone, errors}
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
    const shot = async (name, p = page) => { if (shots) await p.screenshot({ path: path.join(shots, 'agent-daw-agent-send-' + name + '.png') }); };

    // What happens to an agentSend: pass, hold (until release), error, lose (unidaw gets it, the reply is lost)
    let mode = 'pass', held = [], sends = [];
    const release = () => { mode = 'pass'; for (const go of held) go(); held = []; };
    const slow = async route => {
      const body = JSON.parse(route.request().postData() || '{}');
      if (body.op !== 'agentSend') return route.continue();
      sends.push(body);
      if (mode === 'hold') await new Promise(res => held.push(res));
      if (mode === 'error') return route.fulfill({ json: { ok: false, error: 'agent not reachable' } });
      if (mode === 'lose') { await route.fetch(); return route.abort(); }
      return route.continue();
    };
    await page.route('**/command', slow);

    const lines = (text, p = page, log = '#agentLog') => p.$$eval(log + ' .amsg.user', (els, t) => els
      .filter(e => e.firstChild.textContent === t)
      .map(e => ({ cls: e.className, note: e.querySelector('.await') ? e.querySelector('.await').textContent : '' })), text);
    const settled = () => page.waitForFunction(() => agentState && !agentState.agent.busy
      && !document.querySelector('#agentLog .amsg.user:is(.sending, .waiting)'), null, { timeout: 20000 });
    const answers = text => page.$$eval('#agentLog .amsg', (els, t) => els.filter(e => e.textContent === 'stub: ' + t).length, text);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    await settled();

    // unidaw does not answer yet: Enter three times and Send — one message
    mode = 'hold';
    await page.fill('#agentInput', 'go on');
    for (let i = 0; i < 3; i++) await page.press('#agentInput', 'Enter');
    await page.click('#agentSendBtn');
    out.sending = { field: await page.inputValue('#agentInput'), lines: await lines('go on') };
    await shot('sending-desktop');
    // The same text again on purpose is a second message
    await page.fill('#agentInput', 'go on');
    await page.press('#agentInput', 'Enter');
    out.twice = (await lines('go on')).length;
    release();
    await settled();
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog .amsg')].filter(e => e.textContent === 'stub: go on').length === 2, null, { timeout: 15000 });
    out.sent = { lines: (await lines('go on')).length, requests: sends.length, ids: new Set(sends.map(s => s.sendId)).size };

    // An error: the text stays with the reason, Send again sends it
    mode = 'error';
    await page.fill('#agentInput', 'pan Keys left');
    await page.press('#agentInput', 'Enter');
    await page.waitForSelector('#agentLog .amsg.user.failed', { timeout: 5000 });
    out.failed = { field: await page.inputValue('#agentInput'), lines: await lines('pan Keys left'),
                   buttons: await page.$$eval('#agentLog .amsg.user.failed button', els => els.map(e => e.textContent)) };
    await shot('failed-desktop');
    mode = 'pass';
    await page.click('#agentLog .amsg.user.failed button');
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog .amsg')].some(e => e.textContent === 'stub: pan Keys left'), null, { timeout: 15000 });
    await settled();
    out.again = { lines: await lines('pan Keys left'), answers: await answers('pan Keys left') };

    // The reply got lost, unidaw has the message: Send again does not double it
    mode = 'lose';
    await page.evaluate(() => { window.agentPollKept = agentPoll; agentPoll = async () => {}; clearTimeout(agentTimer); });   // the click comes before the next poll
    await page.fill('#agentInput', 'louder bass');
    await page.press('#agentInput', 'Enter');
    await page.waitForSelector('#agentLog .amsg.user.failed', { timeout: 5000 });
    mode = 'pass';
    await page.click('#agentLog .amsg.user.failed button');
    await page.waitForFunction(() => !document.querySelector('#agentLog .amsg.user:is(.sending, .failed)'), null, { timeout: 5000 });
    await page.evaluate(() => { agentPoll = window.agentPollKept; agentPoll(); });
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog .amsg')].some(e => e.textContent === 'stub: louder bass'), null, { timeout: 15000 });
    await settled();
    out.lostReply = { lines: (await lines('louder bass')).length, answers: await answers('louder bass') };

    // The search: Ctrl+Enter three times is one request
    mode = 'hold';
    let n = sends.length;
    await page.keyboard.press('Control+k');
    await page.waitForSelector('#paletteInput', { state: 'visible', timeout: 5000 });
    await page.fill('#paletteInput', 'brighter chorus');
    for (let i = 0; i < 3; i++) await page.press('#paletteInput', 'Control+Enter');
    out.palette = { field: await page.inputValue('#paletteInput'), lines: await lines('brighter chorus', page, '#paletteAgentLog') };
    release();
    out.palette.answer = !!await page.waitForFunction(() => paletteAgent && paletteAgent.ended, null, { timeout: 15000 }).catch(() => null);
    out.palette.requests = sends.length - n;
    out.palette.after = (await lines('brighter chorus', page, '#paletteAgentLog')).length;
    mode = 'error';
    await page.fill('#paletteInput', 'softer verse');
    await page.press('#paletteInput', 'Enter');
    await page.waitForSelector('#paletteAgentLog .amsg.err', { timeout: 5000 });
    out.paletteError = { field: await page.inputValue('#paletteInput'), text: await page.$eval('#paletteAgentLog .amsg.err', e => e.textContent) };
    mode = 'pass';
    await page.evaluate(() => closePalette());

    // A button (hint, Prepare take) clicked twice
    n = sends.length;
    await page.evaluate(() => Promise.all([goalSend('What next?', 'Hint: test'), goalSend('What next?', 'Hint: test')]));
    out.button = sends.length - n;
    await settled();

    // Phone: both states fit
    const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
    phone.on('pageerror', e => out.errors.push(String(e)));
    await phone.route('**/command', slow);
    await phone.goto(`http://127.0.0.1:${port}/ui`);
    await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await phone.waitForTimeout(800);
    await phone.evaluate(() => showComponent('agent'));
    await phone.waitForFunction(() => !document.querySelector('#agentInput').disabled, null, { timeout: 10000 });
    mode = 'error';
    await phone.fill('#agentInput', 'One more thing: pan Keys a little to the left, and leave the bass where it is.');
    await phone.press('#agentInput', 'Enter');
    await phone.waitForSelector('#agentLog .amsg.user.failed', { timeout: 5000 });
    mode = 'hold';
    await phone.fill('#agentInput', 'And the drums a little louder.');
    await phone.press('#agentInput', 'Enter');
    await phone.waitForSelector('#agentLog .amsg.user.sending', { timeout: 5000 });
    out.phone = await phone.evaluate(() => {
      const els = [...document.querySelectorAll('#agentLog .amsg.user:is(.failed, .sending), #agentLog .amsg.user.failed button')];
      return { inside: els.length === 4 && els.every(e => { const r = e.getBoundingClientRect(); return r.left >= 0 && r.right <= innerWidth && r.height > 0; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    await shot('phone', phone);
    release();
    await phone.waitForFunction(() => !document.querySelector('#agentLog .amsg.user.sending'), null, { timeout: 10000 });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

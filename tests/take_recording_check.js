// Recording with the agent in the Flow UI (take_recording_flow in run_tests.py).
// Opens the UI of a unidaw instance with the stub agent "claude" in PATH and
// the test project "take-recording" open, in headless Chromium (playwright):
// Prepare take shows next to the arm button of an armed track only and sends
// one message with the context; Record, a MIDI take over the Midi Through
// loopback (aplaymidi), Record again; the status line says the takes are
// being rated, then the hint shows in the chat and the status line, Bass.3
// shows its score; Ask the producer makes the agent comp the best; Dismiss
// removes the hint; on the phone Prepare take lies inside the window.
//   node tests/take_recording_check.js --port <port> --mid <file.mid> [--shot <dir>]
// Output: one JSON line {prepBefore, prepArmed, prepOps, prepContext,
// agentShown, recStatus, hint, hintStatus, hintButtons, score3, askOps, comp,
// dismissed, phone, errors}
const { chromium } = require('playwright');
const { execFileSync } = require('child_process');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const mid = arg('mid');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const debug = {};
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView', 'songGoal', 'listDecisions', 'takeRatings', 'agentStart'];
  const bass = '.ltrow[data-name="Bass"]';
  const idleAgent = async (page) => {
    for (let i = 0; i < 150 && await page.evaluate(async () => (await api('agentStatus', { since: 1e9 }, false)).agent.busy); i++)
      await page.waitForTimeout(200);
  };

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    const sent = [], sendIds = new Set();   // the same sendId again (after agentStart) is the same message
    debug.sent = sent;
    debug.page = page;
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.sendId && sendIds.has(body.sendId)) return;
      sendIds.add(body.sendId);
      if (!POLL.includes(body.op)) sent.push(body.op + (body.op === 'agentSend' ? ': ' + body.text : ''));
    });

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    out.prepBefore = await page.isVisible(bass + ' .prepbtn');

    // Arm Bass: Prepare take shows next to the arm button
    await page.click(bass + ' .armbtn');
    await page.waitForSelector(bass + ' .prepbtn', { state: 'visible', timeout: 10000 });
    out.prepArmed = true;

    // Prepare take: one message with the context, the Agent tab shows it
    // (the chat keeps the events of earlier steps of this unidaw: count new ones)
    await page.evaluate(() => { showComponent('agent'); return agentPoll(); });
    const ready = () => [...document.querySelectorAll('#agentLog .amsg')].filter(e => e.textContent.startsWith('Ready: Bass')).length;
    const ready0 = await page.evaluate(ready);
    let k = sent.length;
    await page.click(bass + ' .prepbtn');
    await page.waitForFunction(`(${ready})() > ${ready0}`, null, { timeout: 30000 });
    out.prepOps = sent.slice(k).filter(x => x.startsWith('agentSend'));
    out.prepContext = await page.evaluate(() => [...document.querySelectorAll('#agentLog .amsg.user .actx')].pop().textContent);
    out.agentShown = await page.isVisible('#agentLog');
    await idleAgent(page);

    // Record a take: the status line says the rating runs, then the hint
    const hints0 = (await page.$$('#agentLog .ahint')).length;
    await page.click('#recBtn');
    await page.waitForFunction(() => $('#recBtn').classList.contains('rec'), null, { timeout: 10000 });
    await page.waitForTimeout(1000);
    execFileSync('aplaymidi', ['-p', '14:0', mid], { timeout: 20000 });
    await page.waitForTimeout(500);
    // Keep every text of the status line from the stop on: under load the take
    // rating's hint replaces "recorded …" before the page is looked at once.
    await page.evaluate(() => {
      window.statusSeen = [];
      new MutationObserver(ms => {
        for (const m of ms) for (const n of m.addedNodes) if (n.className === 'msg') statusSeen.push(n.textContent);
      }).observe($('#status'), { childList: true });
    });
    const statusText = async (start, timeout) => (await page.waitForFunction(
      (start) => statusSeen.find(t => t.startsWith(start)), start, { timeout })).jsonValue();
    await page.click('#recBtn');
    out.recStatus = await statusText('recorded ', 30000);
    await page.waitForFunction(`document.querySelectorAll('#agentLog .ahint').length > ${hints0}`, null, { timeout: 30000 });
    await page.evaluate(() => { [...document.querySelectorAll('#agentLog .ahint')].pop().id = 'testHint'; });
    const hint = '#testHint';
    out.hint = await page.textContent(hint + ' > span');
    out.hintStatus = await statusText('New take ', 10000);
    out.hintButtons = await page.$$eval(hint + ' button', bs => bs.map(b => b.textContent));
    await page.waitForSelector('.ltrow[data-name="Bass.3"] .tscore', { timeout: 15000 });
    out.score3 = await page.textContent('.ltrow[data-name="Bass.3"] .tscore');
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-take-recording-hint-desktop.png') });

    // Ask the producer: the agent comps the best
    k = sent.length;
    await page.click(hint + ' .hintask');
    await page.waitForSelector('.ltrow[data-name="Bass.comp"]', { timeout: 30000 });
    out.askOps = sent.slice(k).filter(x => x.startsWith('agentSend'));
    out.comp = true;
    await idleAgent(page);

    // Dismiss removes the hint
    const hints1 = (await page.$$('#agentLog .ahint')).length;
    await page.click(hint + ' .hintdismiss');
    out.dismissed = (await page.$$('#agentLog .ahint')).length === hints1 - 1;
    await ctx.close();

    // Phone: Prepare take of the armed track inside the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector(bass + ' .prepbtn', { timeout: 30000 });
    out.phone = await pp.evaluate((sel) => {
      const el = document.querySelector(sel);
      el.scrollIntoView({ block: 'center' });
      const r = el.getBoundingClientRect();
      return { inside: r.width > 0 && r.left >= 0 && r.right <= innerWidth, scrollX: document.documentElement.scrollWidth > innerWidth };
    }, bass + ' .prepbtn');
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-take-recording-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
    try {
      out.debug = { sent: debug.sent, status: await debug.page.textContent('#status'),
                    statusSeen: await debug.page.evaluate(() => window.statusSeen),
                    log: await debug.page.evaluate(() => [...document.querySelectorAll('#agentLog > *')].map(e => e.textContent).slice(-12)) };
    } catch (e2) { out.debug = String(e2); }
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

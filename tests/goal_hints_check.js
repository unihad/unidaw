// Hints of the song goal in the Flow UI (goal_hints_flow in run_tests.py).
// Opens the UI of a unidaw instance with the stub agent "claude" in PATH, the
// test project "goal-hints" open and a short quiet time (UNIDAW_HINT_QUIET_SEC),
// in headless Chromium (playwright): the Song goal panel with Hints and Speak
// up; a change of the song with the Agent tab closed brings the hint into the
// status line (with Ask the producer) and into the chat; Speak up on, chat
// started, the next hint goes to the agent ("Sent to the producer") and the
// panel counts the turn with its cost; Hints off greys Speak up out; phone size.
//   node tests/goal_hints_check.js --port <port> [--shot <dir>]
// Output: one JSON line {before, agentShown, hint, speakOps, speakInfo0,
// spoke, speakInfo1, off, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const debug = {};
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView', 'songGoal'];
  const openPanel = async (page) => {
    if (await page.isVisible('#goalHints')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="goal"]');
    await page.waitForSelector('#goalHints', { state: 'visible', timeout: 10000 });
  };
  const switches = (page) => page.evaluate(() => ({ hints: $('#goalHints').checked, speakUp: $('#goalSpeakUp').checked,
                                                    speakUpDisabled: $('#goalSpeakUp').disabled, info: $('#goalSpeakInfo').textContent }));
  const hints = (page) => page.evaluate(() => [...document.querySelectorAll('#agentLog .ahint')].map(h => ({
    text: h.querySelector('span').textContent, sent: (h.querySelector('.hsent') || {}).textContent || '',
    buttons: [...h.querySelectorAll('button')].map(b => b.textContent) })));

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    const sent = [];
    debug.page = page;
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op + (body.op === 'setSongGoal' ? ' ' + JSON.stringify(body) : ''));
    });
    debug.sent = sent;

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await page.waitForTimeout(1000);   // position reports the hint seq once (base)
    out.before = await switches(page);
    out.agentShown = await page.evaluate(() => shown('agent'));

    // A change of the user, the Agent tab closed: after the quiet time the
    // hint shows in the status line and in the chat
    await page.evaluate(() => api('trackMix', { track: 'Lead', volumeDb: 0 }, false));
    await page.waitForFunction(() => /Goal check after your changes/.test(($('#status .msg') || {}).textContent || ''), null, { timeout: 30000 });
    out.hint = await page.evaluate(() => ({ status: ($('#status .msg') || {}).textContent || '', action: ($('#status .toastbtn') || {}).textContent || '' }));
    out.hint.chat = await hints(page);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-goal-hints-status.png') });

    // Speak up on: the switch sends setSongGoal, the panel counts the turns
    let k = sent.length;
    await page.click('#goalSpeakUp');
    await page.waitForFunction(() => /^0 of 20 turns this session/.test($('#goalSpeakInfo').textContent), null, { timeout: 10000 });
    out.speakOps = sent.slice(k);
    out.speakInfo0 = await switches(page);

    // Chat started, the next hint goes to the agent; its answer follows
    await page.evaluate(() => api('agentStart', {}, false));
    await page.evaluate(() => api('trackMix', { track: 'Lead', volumeDb: -12 }, false));
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog .ahint .hsent')].some(s => s.textContent === 'Sent to the producer (Speak up)'),
                               null, { timeout: 30000 });
    await page.waitForFunction(() => /^1 of 20 turns this session/.test($('#goalSpeakInfo').textContent)
                                     && /last \d+ s, [\d.]+k tokens/.test($('#goalSpeakInfo').textContent), null, { timeout: 30000 });
    out.spoke = { chat: (await hints(page)).slice(-1)[0], action: await page.evaluate(() => ($('#status .toastbtn') || {}).textContent || ''),
                  answer: await page.evaluate(() => [...document.querySelectorAll('#agentLog .amsg')].map(e => e.textContent).filter(t => t.startsWith('stub: Look at this goal check')).length) };
    out.speakInfo1 = await switches(page);
    if (shot) {
      await page.locator('#goalStrip').screenshot({ path: path.join(shot, 'agent-daw-goal-hints-panel.png') });
      await page.evaluate(() => showComponent('agent'));
      await page.waitForTimeout(300);
      await page.screenshot({ path: path.join(shot, 'agent-daw-goal-hints-desktop.png') });
      await page.evaluate(() => showComponent('goal'));
    }

    // Hints off: Speak up greys out
    k = sent.length;
    await page.click('#goalHints');
    await page.waitForFunction(() => $('#goalSpeakUp').disabled, null, { timeout: 10000 });
    out.off = { ops: sent.slice(k), ...(await switches(page)) };
    await ctx.close();

    // Phone: the switches fit the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.evaluate(() => { if (!inLayout('goal')) addComponent('goal'); showComponent('goal'); });
    await pp.waitForSelector('#goalHints', { state: 'visible', timeout: 10000 });
    out.phone = await pp.evaluate(() => {
      const els = ['#goalHints', '#goalSpeakUp', '#goalHintRow'].map(q => document.querySelector(q));
      return { inside: els.every(el => { el.scrollIntoView({ block: 'center' }); const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) {
      await pp.evaluate(() => document.querySelector('#goalHintRow').scrollIntoView({ block: 'start' }));
      await pp.screenshot({ path: path.join(shot, 'agent-daw-goal-hints-phone.png') });
    }
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
    try {
      out.debug = { sent: debug.sent, status: await debug.page.textContent('#status'),
                    log: await debug.page.evaluate(() => [...document.querySelectorAll('#agentLog > *')].map(e => e.textContent).slice(-12)) };
    } catch (e2) { out.debug = String(e2); }
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

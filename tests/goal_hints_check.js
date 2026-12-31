// Hints of the song goal in the Flow UI (goal_hints_flow in run_tests.py).
// Opens the UI of a unidaw instance with the stub agent "claude" in PATH, the
// test project "goal-hints" open and a short quiet time (UNIDAW_HINT_QUIET_SEC),
// in headless Chromium (playwright): the Song goal panel with Hints and Speak
// up; a change of the song with the Agent tab closed brings the hint into the
// status line (with Ask the producer) and into the chat; Speak up on, chat
// started, the next hint goes to the agent ("Sent to the producer") and the
// panel counts the turn with its cost; Hints off greys Speak up out; phone size;
// hints only with their project, also after a reload; Dismiss, also after a reload.
//   node tests/goal_hints_check.js --port <port> [--shot <dir>]
// Output: one JSON line {before, agentShown, hint, speakOps, speakInfo0,
// spoke, speakInfo1, off, phone, projects, dismiss, errors}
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
                'agentStatus', 'listViews', 'getView', 'songGoal', 'listDecisions'];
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

    // Hints belong to their project. A new hint in the status line, then
    // another project: gone from the status line and the chat. Reloads with the
    // Agent tab open and the first position held back until the chat was read:
    // no old hint in the status line, in the chat only those of the open song.
    const hctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const hp = await hctx.newPage();
    debug.page = hp;
    hp.on('pageerror', e => out.errors.push('projects: ' + String(e)));
    let chatRead = true, held = 0;
    await hp.route('**/command', async (route) => {
      let op = '';
      try { op = JSON.parse(route.request().postData() || '{}').op; } catch (e) {}
      if (op === 'position' && !chatRead) {
        held++;
        for (let i = 0; i < 200 && !chatRead; i++) await new Promise(res => setTimeout(res, 50));
      }
      await route.continue().catch(() => {});   // (a reload drops what is still held)
    });
    const snap = async (name) => {
      if (!shot) return;
      await hp.screenshot({ path: path.join(shot, `agent-daw-goal-hints-${name}-desktop.png`) });
      await hp.setViewportSize({ width: 390, height: 844 });
      await hp.waitForTimeout(500);
      await hp.evaluate(() => { showComponent('agent'); $('#agentLog').scrollIntoView({ block: 'end' }); });
      await hp.waitForTimeout(300);
      await hp.screenshot({ path: path.join(shot, `agent-daw-goal-hints-${name}-phone.png`) });
      await hp.setViewportSize({ width: 1366, height: 768 });
      await hp.waitForTimeout(500);
    };
    const look = () => hp.evaluate(() => ({ status: ($('#status .msg') || {}).textContent || '',
      visible: [...document.querySelectorAll('#agentLog .ahint')].filter(h => h.getClientRects().length).length,
      all: document.querySelectorAll('#agentLog .ahint').length }));
    const reload = async () => {
      chatRead = false;
      held = 0;
      await hp.reload();
      await hp.waitForFunction(() => agentNext > 0 && tree && hintsFor === tree.projectDir, null, { timeout: 30000 });
      const early = held;
      chatRead = true;
      await hp.waitForTimeout(1500);
      return { ...(await look()), held: early > 0 };
    };
    await hp.goto(url);
    await hp.waitForSelector('.clip', { timeout: 30000 });
    await hp.evaluate(() => showComponent('agent'));
    await hp.waitForFunction(() => hintSeqSeen !== null && agentNext > 0, null, { timeout: 10000 });
    const home = await hp.evaluate(() => tree.projectDir);
    await hp.evaluate(() => api('setSongGoal', { hints: true, speakUp: false }, false));
    await hp.evaluate(() => api('trackMix', { track: 'Lead', volumeDb: 0 }, false));
    await hp.waitForFunction(() => /^Goal check/.test(($('#status .msg') || {}).textContent || ''), null, { timeout: 30000 });
    out.projects = { fresh: await look() };
    const opened = await hp.evaluate(() => api('openTestProject', { name: 'song-marks', keepOpen: true }, false));
    if (!opened.ok) throw new Error('openTestProject: ' + opened.error);
    await hp.evaluate(() => api('guideStop', {}, false));
    await hp.waitForFunction((d) => tree && tree.projectDir !== d, home, { timeout: 30000 });
    out.projects.other = await look();
    out.projects.otherReload = await reload();
    await snap('other-project');
    await hp.evaluate((d) => api('switchProject', { project: d }, false), home);
    await hp.waitForFunction((d) => tree && tree.projectDir === d, home, { timeout: 30000 });
    out.projects.back = await look();
    out.projects.backReload = await reload();
    await snap('own-project');

    // Dismiss takes the hint away for good, also after a reload
    const [reply] = await Promise.all([
      hp.waitForResponse(rs => /"agentDismissHint"/.test(rs.request().postData() || ''), { timeout: 10000 }),
      hp.locator('#agentLog .ahint .hintdismiss').last().click()]);
    out.dismiss = { ok: (await reply.json()).ok, now: await look(), reload: await reload() };
    await snap('dismissed');
    await hctx.close();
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

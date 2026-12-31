// Assess the song goal in the Flow UI (goal_assess_flow in run_tests.py).
// Opens the UI of a unidaw instance with the stub agent "claude" in PATH and
// the test project "goal-assess" open, in headless Chromium (playwright):
// the Song goal panel from the View menu, Assess (the stub measures and
// saves the assessment), a status per point and the next step, Do it (the
// stub raises Lead), the line "the song changed since", Assess again; then
// the phone size. While the agent works, a spinner stands in for Assess and
// Do it (every state of the busy row is recorded with a MutationObserver).
//   node tests/goal_assess_check.js --port <port> [--shot <dir>] [--line]
// --line: only read the line of the newest assessment: {old, text, errors}
// Output: one JSON line {before, assessOps, busyAssess, statuses, results,
// assessed, next, idle, listened, doOps, busyDo, old, statuses2, next2, phone, errors}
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
    if (await page.isVisible('#goalAssessBtn')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="goal"]');
    await page.waitForSelector('#goalAssessBtn', { state: 'visible', timeout: 10000 });
  };
  const statuses = (page) => page.evaluate(() => [...document.querySelectorAll('#goalPoints > li')]
    .map(li => li.dataset.point + ' ' + ((li.querySelector('.gstatus') || {}).textContent || '-')));
  const results = (page) => page.evaluate(() => [...document.querySelectorAll('#goalPoints > li')]
    .map(li => li.dataset.point + ' ' + ((li.querySelector('.gresult') || {}).textContent || '')));
  const next = (page) => page.evaluate(() => [...document.querySelectorAll('#goalNext > li')].map(li => li.querySelector('.ntext').textContent));
  const assessments = (page) => page.evaluate(() => goal.assessments.length);
  // Busy states seen since the last call: spinner text, Assess hidden, Do it buttons shown
  const watchBusy = (page) => page.evaluate(() => {
    window.goalBusySeen = [];
    const note = () => {
      if ($('#goalBusy').hidden) return;
      const s = JSON.stringify({ text: $('#goalBusyText').textContent, assessHidden: $('#goalAssessBtn').hidden,
                                 doShown: [...document.querySelectorAll('#goalNext button')].filter(b => !b.hidden).length });
      if (!goalBusySeen.includes(s)) goalBusySeen.push(s);
    };
    new MutationObserver(note).observe($('#goalStrip'), { subtree: true, childList: true, attributes: true, characterData: true });
  });
  const busySeen = (page) => page.evaluate(() => { const r = goalBusySeen.map(s => JSON.parse(s)); goalBusySeen = []; return r; });
  const idle = (page) => page.evaluate(() => ({ busyHidden: $('#goalBusy').hidden, assessHidden: $('#goalAssessBtn').hidden,
                                               doShown: [...document.querySelectorAll('#goalNext button')].filter(b => !b.hidden).length }));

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
    await openPanel(page);
    await page.waitForFunction(() => document.querySelectorAll('#goalPoints > li').length === 3, null, { timeout: 10000 });
    if (args.includes('--line')) {
      await page.evaluate(async () => { await refresh(); await loadGoal(); });
      Object.assign(out, await page.evaluate(() => { const el = $('#goalAssessed'); return { old: el.classList.contains('old'), text: el.textContent }; }));
      if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-goal-assess-restart-' + (out.old ? 'changed' : 'same') + '.png') });
      return;   // finally closes the browser and prints
    }
    out.before = { statuses: await statuses(page), assessed: await page.textContent('#goalAssessed'), nextHidden: await page.isHidden('#goalNext') };

    // Assess: the agent measures and saves, the panel reloads
    await watchBusy(page);
    let k = sent.length;
    await page.click('#goalAssessBtn');
    if (shot) await page.locator('#goalStrip').screenshot({ path: path.join(shot, 'agent-daw-goal-assess-busy.png') });
    await page.waitForFunction(() => goal.assessments.length === 1, null, { timeout: 60000 });
    await page.waitForSelector('#goalNext [data-act="do"]', { timeout: 10000 });
    out.assessOps = sent.slice(k).filter(x => x !== 'agentStart');
    out.busyAssess = await busySeen(page);
    out.idle = await idle(page);
    out.statuses = await statuses(page);
    out.results = await results(page);
    out.assessed = await page.textContent('#goalAssessed');
    out.next = await next(page);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-goal-assess-desktop.png') });

    // Play and render leave the song as it is: the line stays without the hint
    out.listened = await page.evaluate(async () => {
      const v = lastState.version;
      const rs = [await api('play', { on: true }, false), await api('play', { on: false }, false),
                  await api('render', { file: tree.projectDir + '/goal-assess-listen.wav' }, false)];
      await refresh();
      // refresh does not wait for the reply of state: under load it comes after that of songGoal
      for (let i = 0; i < 200 && !(lastState.version > v); i++) await new Promise(res => setTimeout(res, 50));
      await loadGoal();
      const el = document.querySelector('#goalAssessed');
      return { ok: rs.every(r => r.ok), moved: lastState.version > v, old: el.classList.contains('old'), text: el.textContent };
    });
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-goal-assess-after-play.png') });

    // Do it: the step goes to the agent; afterwards the assessment is old
    k = sent.length;
    await page.click('#goalNext [data-act="do"]');
    await page.waitForFunction(() => document.querySelector('#goalAssessed').classList.contains('old'), null, { timeout: 30000 });
    out.doOps = sent.slice(k);
    await page.waitForSelector('#goalAssessBtn', { state: 'visible', timeout: 30000 });
    out.busyDo = await busySeen(page);
    out.old = await page.textContent('#goalAssessed');

    // Assess again
    for (let i = 0; i < 100 && await page.evaluate(async () => (await api('agentStatus', { since: 1e9 }, false)).agent.busy); i++)
      await page.waitForTimeout(200);
    await page.click('#goalAssessBtn');
    await page.waitForFunction(() => goal.assessments.length === 2, null, { timeout: 60000 });
    out.statuses2 = await statuses(page);
    out.next2 = { items: await next(page), hidden: await page.isHidden('#goalNext') };
    out.count = await assessments(page);
    await ctx.close();

    // Phone: the panel with the assessment fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.evaluate(() => { if (!inLayout('goal')) addComponent('goal'); showComponent('goal'); });
    await pp.waitForSelector('#goalAssessBtn', { state: 'visible', timeout: 10000 });
    await pp.waitForFunction(() => document.querySelectorAll('#goalPoints .gstatus').length === 3, null, { timeout: 10000 });
    out.phone = await pp.evaluate(() => {
      const els = ['#goalAssessBtn', '#goalAssessed', '[data-point="g1"] .gstatus', '[data-point="g1"] .gresult', '[data-point="g3"] .gresult']
        .map(q => document.querySelector(q));
      return { inside: els.every(el => { el.scrollIntoView({ block: 'center' }); const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) {
      await pp.evaluate(() => document.querySelector('#goalAssessBtn').scrollIntoView({ block: 'start' }));
      await pp.screenshot({ path: path.join(shot, 'agent-daw-goal-assess-phone.png') });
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
    console.log(JSON.stringify(out));
  }
})();

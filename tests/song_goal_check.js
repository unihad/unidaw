// Song goal in the Flow UI (song_goal_flow in run_tests.py). Opens the UI of
// a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "song-goal" open: the Song goal panel from the View
// menu, the summary, a new point with Enter, Edit… (prompt), Measure… on g1
// (Club mix, Chorus, lufs 1), Delete with Undo in the status line, a goal the
// agent changes through the API shows after loadGoal, a reload; then the
// phone size.
//   node tests/song_goal_check.js --port <port> [--shot <dir>]
// Output: one JSON line {points, summary, summaryOps, addOps, added, editOps,
// edited, measureOps, measureText, info, deleteOps, deleted, undoButton,
// undoOps, undone, reloaded, reloadedSummary, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView', 'songGoal', 'goalMetrics', 'listDecisions'];

  const watch = (page, sent, tag) => {
    page.on('pageerror', e => out.errors.push(tag + String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
  };
  // The Song goal panel: from the View menu when the view hides it
  const openPanel = async (page) => {
    if (await page.isVisible('#goalNew')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="goal"]');
    await page.waitForSelector('#goalNew', { state: 'visible', timeout: 10000 });
  };
  const points = (page) => page.evaluate(() => [...document.querySelectorAll('#goalPoints > li')].map(li => li.dataset.point + ' ' + li.querySelector('.gtext').textContent));
  const waitPoints = (page, list) => page.waitForFunction(l => JSON.stringify([...document.querySelectorAll('#goalPoints > li')]
                                                                 .map(li => li.dataset.point + ' ' + li.querySelector('.gtext').textContent)) === l,
                                                          JSON.stringify(list), { timeout: 10000 });

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    const sent = [];
    watch(page, sent, '');
    page.on('dialog', d => d.type() === 'prompt' ? d.accept('Chorus as loud and wide as Club mix') : d.accept());

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await waitPoints(page, ['g1 Chorus as loud as Club mix', 'g2 Verse feels emptier than the chorus']);
    out.points = await points(page);

    // Summary: saved when the field is left
    let k = sent.length;
    await page.fill('#goalSummary', 'Warm synth song, the chorus lifts like Club mix, the drop hits hard');
    await page.click('#goalInfo');
    await page.waitForFunction(() => goal.summary.endsWith('the drop hits hard'), null, { timeout: 10000 });
    out.summaryOps = sent.slice(k);
    out.summary = await page.evaluate(() => goal.summary);

    // A new point with Enter
    k = sent.length;
    await page.fill('#goalNew', 'Bass plays eighths in the chorus');
    await page.press('#goalNew', 'Enter');
    await waitPoints(page, ['g1 Chorus as loud as Club mix', 'g2 Verse feels emptier than the chorus', 'g3 Bass plays eighths in the chorus']);
    out.addOps = sent.slice(k);
    out.added = await points(page);
    out.newEmpty = await page.inputValue('#goalNew') === '';

    // Edit… asks for the text
    k = sent.length;
    await page.click('[data-point="g1"] [data-act="edit"]');
    await page.waitForFunction(() => goal.points[0].text === 'Chorus as loud and wide as Club mix', null, { timeout: 10000 });
    out.editOps = sent.slice(k);
    out.edited = (await points(page))[0];

    // Measure… on g1: the form under the point, Chorus, Save
    k = sent.length;
    await page.click('[data-point="g1"] [data-act="measure"]');
    await page.waitForSelector('[data-point="g1"] #goalMeasureSave', { state: 'visible', timeout: 5000 });
    out.formDefaults = await page.evaluate(() => ({ op: $('#goalMeasureOp').value, ref: $('#goalMeasureRef').selectedOptions[0].textContent,
                                                    on: $('#goalMeasureOn').value, metrics: [...document.querySelectorAll('#goalMetricRows .gmrow')].map(r => r.querySelector('.gmname').selectedOptions[0].textContent + ' ±' + r.querySelector('.gmtol').value + ' ' + r.querySelector('.gmunit').textContent),
                                                    sections: [...$('#goalMeasureOn').options].map(o => o.value) }));
    out.formOps = sent.slice(k);
    await page.selectOption('#goalMeasureOn', 'Chorus');
    await page.click('#goalMeasureSave');
    await page.waitForFunction(() => !!(goal.points[0].measure && goal.points[0].measure.on), null, { timeout: 10000 });
    out.measureOps = sent.slice(k);
    out.measureText = await page.textContent('[data-point="g1"] .gmeasure');
    out.formHidden = await page.evaluate(() => $('#goalMeasure').hidden);
    out.info = await page.textContent('#goalInfo');
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-song-goal-desktop.png') });

    // Delete, then Undo in the status line
    k = sent.length;
    await page.click('[data-point="g2"] [data-act="delete"]');
    await waitPoints(page, ['g1 Chorus as loud and wide as Club mix', 'g3 Bass plays eighths in the chorus']);
    out.deleteOps = sent.slice(k);
    out.deleted = await points(page);
    out.undoButton = !!await page.$('#status .toastbtn');
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await waitPoints(page, ['g1 Chorus as loud and wide as Club mix', 'g3 Bass plays eighths in the chorus', 'g4 Verse feels emptier than the chorus']);
    out.undoOps = sent.slice(k);
    out.undone = await points(page);

    // A point the agent deletes: the panel follows when the goal is loaded again
    await page.evaluate(async () => { await api('deleteGoalPoint', { id: 'g3' }, false); await loadGoal(); });
    await waitPoints(page, ['g1 Chorus as loud and wide as Club mix', 'g4 Verse feels emptier than the chorus']);
    out.agentReload = await points(page);

    // A reload: the goal comes from the project
    await page.reload();
    // (the panel came in as a tab next to the timeline and is the active one now)
    await page.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
    await openPanel(page);
    await waitPoints(page, ['g1 Chorus as loud and wide as Club mix', 'g4 Verse feels emptier than the chorus']);
    out.reloaded = await points(page);
    out.reloadedSummary = await page.inputValue('#goalSummary');
    out.reloadedMeasure = await page.textContent('[data-point="g1"] .gmeasure');
    await ctx.close();

    // Phone: the panel fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.evaluate(() => { if (!inLayout('goal')) addComponent('goal'); showComponent('goal'); });
    await pp.waitForSelector('#goalNew', { state: 'visible', timeout: 10000 });
    await waitPoints(pp, ['g1 Chorus as loud and wide as Club mix', 'g4 Verse feels emptier than the chorus']);
    await pp.click('[data-point="g1"] [data-act="measure"]');
    await pp.waitForSelector('#goalMeasureSave', { state: 'visible', timeout: 5000 });
    out.phone = await pp.evaluate(() => {
      const ids = ['goalSummary', 'goalNew', 'goalAddBtn', 'goalMeasureOp', 'goalMetricRows', 'goalMetricAdd', 'goalMeasureSave', 'goalMeasureCancel'];
      return { inside: ids.every(id => { const el = document.getElementById(id); el.scrollIntoView({ block: 'center' }); const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-song-goal-phone.png') });
    await pp.click('#goalMeasureCancel');
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

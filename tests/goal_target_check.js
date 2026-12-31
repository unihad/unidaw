// The measure form of a goal point in the Flow UI (goal_target_flow in
// run_tests.py): opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project "goal-target" and a
// reference "Club mix" with a mark: Measure… on g1, the list of metrics,
// Against nothing, + Metric, a missing target, Save, the form again, ×, back
// to a compare op; a measure of the agent with a mark, a track and a metric
// outside the list; the line of an assessment with a target; phone size.
//   node tests/goal_target_check.js --port <port> [--shot <dir>]
// Output: one JSON line; a row reads name|target|tolerance|unit, "-" = no
// target field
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
  const open = async (options, tag) => {
    const page = await (await browser.newContext(options)).newPage();
    page.on('pageerror', e => out.errors.push(tag + String(e)));
    await page.goto(url);
    await page.waitForSelector('#layoutBtn', { timeout: 30000 });
    await page.waitForFunction(() => tree && goal.points.length === 2 && refList.length === 1, null, { timeout: 30000 });
    await page.evaluate(() => { if (!inLayout('goal')) addComponent('goal'); showComponent('goal'); });
    await page.waitForSelector('#goalNew', { state: 'visible', timeout: 10000 });
    return page;
  };
  const rows = page => page.evaluate(() => [...document.querySelectorAll('#goalMetricRows .gmrow')].map(r => {
    const t = r.querySelector('.gmtarget');
    return [r.querySelector('.gmname').value, t.hidden ? '-' : t.value, r.querySelector('.gmtol').value, r.querySelector('.gmunit').textContent].join('|');
  }));
  const form = async page => ({ ...await page.evaluate(() => ({ op: $('#goalMeasureOp').value, ref: $('#goalMeasureRef').selectedOptions[0].textContent })), rows: await rows(page) });
  const measure = async (page, id) => {
    await page.click(`[data-point="${id}"] [data-act="measure"]`);
    await page.waitForSelector(`[data-point="${id}"] #goalMeasureSave`, { state: 'visible', timeout: 5000 });
  };

  try {
    const page = await open({ viewport: { width: 1366, height: 768 } }, '');
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const op = JSON.parse(rq.postData() || '{}').op;
      if (op === 'setGoalPoint') sent.push(op);
    });

    // A new measure starts against the reference; the metrics are a list
    await measure(page, 'g1');
    out.opened = await form(page);
    out.listed = await page.evaluate(() => [...document.querySelector('.gmname').options].map(o => o.textContent));

    // Nothing to compare with: the op that measures the song alone, a target
    await page.selectOption('#goalMeasureRef', '');
    out.alone = await form(page);
    await page.click('#goalMetricAdd');
    await page.selectOption('#goalMetricRows .gmrow:last-child .gmname', 'dynamics.crestDb');
    out.added = await rows(page);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-goal-target-desktop.png') });
    await page.click('#goalMeasureSave');
    await page.waitForTimeout(300);
    out.missingOps = sent.slice();
    out.missing = await page.textContent('#status');
    out.focus = await page.evaluate(() => document.activeElement.className);
    await page.keyboard.type('12');
    await page.click('#goalMeasureSave');
    await page.waitForFunction(() => !!goal.points[0].measure, null, { timeout: 10000 });
    out.saveOps = sent.slice();
    out.text = await page.textContent('[data-point="g1"] .gmeasure');

    // The form again, × on a row (not on the last one), back to a compare op
    await measure(page, 'g1');
    out.reopened = await form(page);
    await page.click('#goalMetricRows .gmrow:last-child .gmdel');
    out.removed = await rows(page);
    out.lastStays = await page.isDisabled('#goalMetricRows .gmdel');
    await page.selectOption('#goalMeasureOp', 'compareReference');
    out.back = await form(page);
    await page.click('#goalMeasureCancel');

    // What the agent set and the form does not offer stays
    await measure(page, 'g2');
    out.agent = await form(page);
    await page.click('#goalMeasureSave');
    await page.waitForFunction(() => $('#goalMeasure').hidden, null, { timeout: 10000 });
    out.agentSaved = await page.evaluate(() => goal.points[1].measure);

    // An assessment keeps the distance: the line shows the value and the target
    out.result = await page.evaluate(() => {
      goal.assessments = [{ at: new Date().toISOString(), points: [{ id: 'g1', status: 'far', metrics: { lufs: -6 } }], next: [] }];
      renderGoal();
      return document.querySelector('[data-point="g1"] .gresult').textContent;
    });

    // Phone: the form fits the window
    const pp = await open({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true }, 'phone: ');
    await measure(pp, 'g1');
    out.phone = await pp.evaluate(() => {
      const els = [...document.querySelectorAll('#goalMetricRows .gmname, #goalMetricRows .gmvals > *'), $('#goalMetricAdd'), $('#goalMeasureSave'), $('#goalMeasureCancel')];
      return { inside: els.every(el => { el.scrollIntoView({ block: 'center' }); const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               oneLine: [...document.querySelectorAll('.gmvals')].every(v => v.lastChild.getBoundingClientRect().top < v.children[2].getBoundingClientRect().bottom),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-goal-target-phone.png') });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

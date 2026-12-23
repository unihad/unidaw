// Match result: candidates farther than the current sound carry a mark and
// "Load anyway" instead of "Load" (match_tune_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), shows the given matchSound result (a finished jobStatus answer)
// through the Match path of the Reference panel and reads the rows; then
// clicks "Load anyway" on the first marked row (a real loadPreset).
//   node tests/match_far_check.js --port <port> --result <json file> --plugin <module id> [--shots <dir>] [--width 1366 --height 768]
// Output: one JSON line {rows: [{text, button, far, title}], status, sent, answer, errors}
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const result = JSON.parse(fs.readFileSync(arg('result'), 'utf8'));
const plugin = arg('plugin');
const shots = arg('shots', '');
const width = +arg('width', 1366);
const height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'loadPreset') sent.push(body);
    });
    let answer = null;
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rs.request().postData() || '{}'); } catch (e) {}
      if (body.op === 'loadPreset') try { answer = await rs.json(); } catch (e) { answer = { ok: false }; }
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && typeof doMatchSound === 'function', null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // The job itself ran through the API; the page renders its result
    out.status = await page.evaluate(async ([res, pid]) => {
      soundTarget = () => ({ params: { plugin: pid }, tr: { name: 'Keys' }, inst: { id: pid }, file: '' });
      runSoundJob = async () => res;
      await doMatchSound();
      return $('#status') ? $('#status').textContent : '';
    }, [result, plugin]);
    const card = page.locator('#aList .res[data-op="matchSound"]').first();
    out.rows = await card.locator('ul.refhints > li').evaluateAll(lis => lis.filter(li => li.querySelector('b')).map(li => ({
      text: li.textContent,
      button: (li.querySelector('button') || {}).textContent || null,
      far: li.classList.contains('matchfar'),
      title: (li.querySelector('button') || {}).title || null,
    })));

    if (shots) {
      fs.mkdirSync(shots, { recursive: true });
      const name = path.join(shots, `agent-daw-match-far-${width}x${height}.png`);
      // On the phone the side panel with the result is folded away
      if (!(await card.isVisible())) await page.evaluate(() => toggleRight());
      await page.waitForTimeout(300);
      const lis = card.locator('ul.refhints > li.matchfar');
      if (await lis.count()) await lis.last().scrollIntoViewIfNeeded();
      await page.waitForTimeout(200);
      await page.screenshot({ path: name });
      out.shot = name;
    }

    const far = card.locator('ul.refhints > li.matchfar button').first();
    if (await far.count()) {
      await far.evaluate(b => b.click());
      // Wait for the answer: closing the page earlier could leave the
      // command to run later, in the middle of the next steps of the test
      for (const t0 = Date.now(); Date.now() - t0 < 30000 && !answer; ) await page.waitForTimeout(100);
      await page.waitForTimeout(300);
    }
    out.sent = sent;
    out.answer = answer;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

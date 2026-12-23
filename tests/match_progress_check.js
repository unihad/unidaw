// Match in the Flow UI: one busy bar for the whole job (render i of n) and
// the level of each candidate in the result list, very quiet ones marked
// (sound_level_guard_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), runs a real matchSound through the Match path of the
// Reference panel (target given instead of the selected track and range) and
// records every change of the busy bar while the job runs; then reads the rows.
// The page asks for the job every 0.1 s instead of every second: three short
// renders can be over within one or two of its requests. "reported" lists the
// states unidaw answered, the bar has to show exactly those.
//   node tests/match_progress_check.js --port <port> --params <json file> --track <name> [--shots <dir>] [--width 1366 --height 768]
// Output: one JSON line {samples: [{text, width, indet, hidden}], reported: [{step, steps}], rows: [{text, level, quiet}], status, result, errors}
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const params = JSON.parse(fs.readFileSync(arg('params'), 'utf8'));
const track = arg('track', 'Bass');
const shots = arg('shots', '');
const width = +arg('width', 1366);
const height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && typeof doMatchSound === 'function', null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Screenshot of the bar in the middle of the job
    let shotTaken = false;
    const run = page.evaluate(async ([p, name]) => {
      soundTarget = () => ({ params: p, tr: { name }, inst: { id: p.plugin }, file: p.reference.file });
      const orig = runSoundJob;
      runSoundJob = async (...a) => { const s = await orig(...a); window.__matchResult = s; return s; };
      window.__samples = [];
      window.__reported = [];
      const origApi = api;
      api = async (op, q, ...rest) => {
        if (op !== 'jobStatus') return origApi(op, q, ...rest);
        const s = await origApi(op, { ...q, wait: 0.1 }, ...rest);
        if (s.ok && s.status === 'running' && s.steps) window.__reported.push({ step: s.step || 0, steps: s.steps });
        return s;
      };
      const seen = new MutationObserver(() => {
        const bar = $('#busyBar');
        window.__samples.push({ text: $('#busyText').textContent, width: bar.firstChild.style.width,
                                indet: bar.classList.contains('indet'), hidden: $('#busy').classList.contains('hide') });
      });
      seen.observe($('#busyText'), { childList: true, characterData: true, subtree: true });
      try { await doMatchSound(); } finally { seen.disconnect(); api = origApi; }
      return $('#status') ? $('#status').textContent : '';
    }, [params, track]);

    if (shots) {
      fs.mkdirSync(shots, { recursive: true });
      for (const t0 = Date.now(); Date.now() - t0 < 60000; ) {
        const n = await page.evaluate(() => (window.__samples || []).filter(s => !s.hidden && /render [2-9]/.test(s.text)).length).catch(() => 0);
        if (n) break;
        await page.waitForTimeout(100);
      }
      const name = path.join(shots, `agent-daw-match-progress-${width}x${height}.png`);
      await page.screenshot({ path: name });
      out.shots = [name];
      shotTaken = true;
    }

    out.status = await run;
    out.samples = await page.evaluate(() => window.__samples);
    out.reported = await page.evaluate(() => window.__reported);
    out.result = await page.evaluate(() => window.__matchResult);
    const card = page.locator('#aList .res[data-op="matchSound"]').first();
    out.rows = await card.locator('ul.refhints > li').evaluateAll(lis => lis.filter(li => li.querySelector('b')).map(li => {
      const lv = li.querySelector('.matchlevel');
      return { text: li.textContent, level: lv ? lv.textContent : null, quiet: !!(lv && lv.classList.contains('quiet')),
               color: lv ? getComputedStyle(lv).color : null };
    }));

    if (shotTaken) {
      const name = path.join(shots, `agent-daw-match-levels-${width}x${height}.png`);
      // the phone shows the right column as a drawer
      if (!(await card.isVisible())) await page.evaluate(() => showComponent('analysis'));
      await page.waitForTimeout(300);
      await page.evaluate(() => { const q = document.querySelector('#aList .res[data-op="matchSound"] .matchlevel.quiet'); if (q) q.scrollIntoView({ block: 'center' }); });
      await page.waitForTimeout(200);
      await page.screenshot({ path: name });
      out.shots.push(name);
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

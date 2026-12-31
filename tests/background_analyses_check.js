// Long analyses in the Flow UI (background_analyses_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "background-analyses" open and an audio
// clip "Long take" of 70 s on the track Voice: Analyze of the whole song shows
// percent and Cancel in the status line and counts up while another command
// answers, Cancel ends it without a result, without Cancel the result card
// comes; Pitch in the Audio editor can be started again after Cancel. At 1366 x
// 768 and phone size.
//   node tests/background_analyses_check.js --port <port> [--shot <dir>] [--no-pitch 1]
// Output: one JSON line {desktop, phone: {text, inside, rises, others, cancelled}, result, pitch, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const CARD = '#aList .res[data-op="analyze"]';
  const picture = (page, name) => shot ? page.screenshot({ path: path.join(shot, `agent-daw-background-analyses-${name}.png`) }) : null;
  const pct = page => page.evaluate(() => +(/(\d+)%/.exec(document.getElementById('busyText').textContent) || [0, -1])[1]);
  const running = page => page.waitForFunction(() => !document.getElementById('busy').classList.contains('hide')
    && !document.getElementById('busyStop').classList.contains('hide') && / [1-9]\d?%/.test(document.getElementById('busyText').textContent),
    null, { timeout: 60000, polling: 50 });
  const ended = page => page.waitForFunction(() => !waitJobs.length, null, { timeout: 120000, polling: 50 });
  const said = page => page.evaluate(() => { const m = document.querySelector('#status .msg'); return [m.textContent, sayErr]; });

  const open = async (size, extra) => {
    const ctx = await browser.newContext({ viewport: size, ...extra });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => tree && lastState && lastState.ok, null, { timeout: 60000 });
    await page.evaluate(() => { showComponent('analysis'); $('#anaTarget').value = 'song'; syncAnaRange(); $('#anaRange').value = 'whole'; });
    return page;
  };

  const oneSize = async (page, name) => {
    const r = {};
    await page.evaluate(() => { document.getElementById('anaBtn').click(); });
    await running(page);
    const p0 = await pct(page);
    r.text = await page.evaluate(() => document.getElementById('busyText').textContent);
    r.inside = await page.evaluate(() => {
      const b = document.getElementById('busyStop').getBoundingClientRect(), t = document.getElementById('busyText').getBoundingClientRect();
      return b.width > 0 && b.right <= innerWidth && b.bottom <= innerHeight && b.top >= 0 && t.width > 60 && document.documentElement.scrollWidth <= innerWidth;
    });
    await picture(page, 'progress-' + name);
    r.others = await page.evaluate(async () => {
      const t = performance.now(), a = await api('ping', {}, false);
      return a.ok === true && performance.now() - t < 1000 && !daemonBusy();
    });
    r.rises = await page.waitForFunction(p => +(/(\d+)%/.exec(document.getElementById('busyText').textContent) || [0, -1])[1] > p, p0, { timeout: 60000, polling: 50 })
      .then(() => true, () => false);
    await page.click('#busyStop');
    await ended(page);
    await page.waitForTimeout(100);
    const [text, err] = await said(page);
    r.cancelled = [text, err, await page.evaluate(() => !document.getElementById('busyStop').classList.contains('hide') && !document.getElementById('busy').classList.contains('hide')),
                   await page.evaluate(sel => document.querySelectorAll(sel).length, CARD)];
    return r;
  };

  try {
    const page = await open({ width: 1366, height: 768 }, {});
    out.desktop = await oneSize(page, 'desktop');

    await page.click('#anaBtn');
    await page.waitForSelector(CARD, { timeout: 180000 });
    out.result = await page.evaluate(sel => { const c = document.querySelectorAll(sel); return [c.length, c[0].textContent.includes('LUFS')]; }, CARD);
    await picture(page, 'result-desktop');

    if (!arg('no-pitch')) {
      await page.evaluate(() => { aeEdit = { track: lastState.trackList.find(t => (t.clips || []).some(c => c.name === 'Long take')).name, name: 'Long take' }; showComponent('audioed'); drawAudioEditor(); aePitchToggle(); });
      await running(page);
      await picture(page, 'pitch-desktop');
      await page.click('#busyStop');
      await ended(page);
      await page.waitForTimeout(100);
      const [text] = await said(page);
      await page.evaluate(() => { aePitchToggle(); aePitchToggle(); });
      await running(page);
      out.pitch = [text, await page.evaluate(() => waitJobs.length === 1)];
      await page.evaluate(() => aePitchToggle());   // off: nobody wants it any more
      await ended(page);
    }
    await page.context().close();

    const phone = await open({ width: 390, height: 844 }, { isMobile: true, hasTouch: true });
    out.phone = await oneSize(phone, 'phone');
    await phone.context().close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

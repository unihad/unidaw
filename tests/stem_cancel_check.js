// Cancel of the stem separations in the Flow UI (stem_cancel_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with an audio clip "Long loop" on the track Voice and
// a reference song, both 90 s, and a section selected by the page. Each of
// clip stems, drum stems, stem of the reference, reference stems to tracks and
// Classes starts by a click, shows percent and Cancel in the status line, and
// Cancel ends it: no error colour, no tracks. Classes gets a separation as its
// job (the 53-class model needs 14 GB). Given finished jobs, Classes shows its
// card and the stems of the reference are known. At 1366 x 768 and phone size.
//   node tests/stem_cancel_check.js --port <port> --reference <file> [--shot <dir>]
// Output: one JSON line {desktop: {<what>: {text, inside, said, err, hidden, op}}, phone: …, again, card, stems, jobs, tracks, batches, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), reference = arg('reference'), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], batches: 0 };

  const open = async (size, extra) => {
    const ctx = await browser.newContext({ viewport: size, ...extra });
    const page = await ctx.newPage();
    page.setDefaultTimeout(60000);
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.route('**/command', route => {
      const b = JSON.parse(route.request().postData() || '{}');
      if (b.op === 'batch') out.batches++;
      if (b.op === 'separateStems' || b.op === 'compareClasses') page.lastOp = b.op;
      if (b.op !== 'compareClasses') return route.continue();
      route.continue({ postData: JSON.stringify({ op: 'separateStems', file: reference, stems: 'drumKit' }) });
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => tree && lastState && lastState.ok);
    return page;
  };

  // Starts one, waits for Cancel in the status line and clicks it
  const cancel = async (page, name, start) => {
    page.lastOp = '';
    await start();
    await page.waitForFunction(() => waitJobs.length === 1 && !document.getElementById('busy').classList.contains('hide')
      && !document.getElementById('busyStop').classList.contains('hide'), null, { polling: 50 });
    const r = await page.evaluate(() => {
      const b = document.getElementById('busyStop').getBoundingClientRect();
      return { text: document.getElementById('busyText').textContent,
               inside: b.width > 0 && b.left >= 0 && b.right <= innerWidth && b.top >= 0 && b.bottom <= innerHeight && document.documentElement.scrollWidth <= innerWidth };
    });
    if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-stem-cancel-${name}.png`) });
    await page.click('#busyStop');
    await page.waitForFunction(() => !waitJobs.length, null, { polling: 50 });
    await page.waitForTimeout(150);
    return { ...r, op: page.lastOp, ...await page.evaluate(() => ({ said: document.querySelector('#status .msg').textContent, err: !!sayErr,
      hidden: document.getElementById('busyStop').classList.contains('hide') || document.getElementById('busy').classList.contains('hide') })) };
  };

  const all = async (page, size) => {
    const clip = page.locator('.ltrow[data-name="Voice"] .clip');
    await clip.click({ position: { x: 30, y: 20 } });
    const bar = sel => () => page.locator(sel).first().click();
    const byId = id => () => page.evaluate(i => document.getElementById(i).click(), id);
    const own = {
      clip: await cancel(page, 'clip-' + size, bar('button[title^="Split into stems"]')),
      drums: await cancel(page, 'drums-' + size, bar('.drumSplitBtn')),
    };
    // On the phone the panel lies over the timeline: only now
    await page.evaluate(() => { showComponent('reference'); selectedSection = lastState.sections[0].name; });
    await page.waitForFunction(() => !document.getElementById('refClassesBtn').disabled);
    return {
      ...own,
      reference: await cancel(page, 'reference-' + size, () => page.locator('#refSrc button', { hasText: 'Vocals' }).evaluate(b => b.click())),
      toTracks: await cancel(page, 'to-tracks-' + size, byId('refStemsBtn')),
      classes: await cancel(page, 'classes-' + size, byId('refClassesBtn')),
    };
  };

  try {
    const page = await open({ width: 1366, height: 768 }, {});
    out.desktop = await all(page, 'desktop');
    // The source of the reference stays the mix, its button starts again
    out.source = await page.evaluate(() => refState().source || 'mix');
    out.again = (await cancel(page, 'again', () => page.locator('#refSrc button', { hasText: 'Vocals' }).evaluate(b => b.click()))).said;

    // Without Cancel: the result of a finished job arrives (given here, no model runs)
    const done = { separateStems: { stems: ['vocals', 'bass', 'drums', 'other'].map(stem => ({ stem, file: reference })) },
                   compareClasses: { hints: ['a hint'], tracks: [], classes: [] } };
    let kind = '';
    await page.route('**/command', route => {
      const b = JSON.parse(route.request().postData() || '{}');
      if (done[b.op]) kind = b.op;
      if (done[b.op]) return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: true, job: 'given', status: 'running' }) });
      if (b.op === 'jobStatus' && b.job === 'given') return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: true, job: 'given', status: 'done', ...done[kind] }) });
      return route.fallback();
    });
    await page.evaluate(() => document.getElementById('refClassesBtn').click());
    await page.waitForSelector('#aList .res[data-op="compareClasses"]');
    out.card = await page.evaluate(() => document.querySelector('#aList .res[data-op="compareClasses"]').textContent.includes('a hint'));
    await page.evaluate(() => ensureRefStems().then(m => { window.gotStems = m; }));
    await page.waitForFunction(() => window.gotStems !== undefined);
    out.stems = await page.evaluate(() => [Object.keys(window.gotStems || {}).join(), document.querySelector('#status .msg').textContent]);
    await page.context().close();

    const phone = await open({ width: 390, height: 844 }, { isMobile: true, hasTouch: true });
    out.phone = await all(phone, 'phone');
    const s = await phone.evaluate(async () => [(await api('jobStatus', {}, false)).jobs.map(j => j.kind + ' ' + j.status), (await api('state', {}, false)).trackList.map(t => t.name)]);
    [out.jobs, out.tracks] = s;
    await phone.context().close();
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

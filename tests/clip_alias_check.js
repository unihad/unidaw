// Linked clip copies in the Flow UI (clip_alias_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project clip-aliases: link button of the clip Riff,
// a note of Riff dragged in the piano roll, Unlink in the popover of Riff 2.
//   node tests/clip_alias_check.js --port <port> [--phone] [--shot <dir>]
// Output: one JSON line {dup, signs, outlined, note, unlink, signsAfter, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const phone = args.includes('--phone');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: phone ? { width: 390, height: 844 } : { width: 1366, height: 768 } });
    page.setDefaultTimeout(8000);
    page.on('pageerror', e => out.errors.push(String(e)));
    const done = [];
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      try {
        const body = JSON.parse(rs.request().postData() || '{}');
        if ((await rs.json()).ok) done.push(body);
      } catch (e) {}
    });
    const sent = async (op, from) => {
      for (const t0 = Date.now(); Date.now() - t0 < 15000; await page.waitForTimeout(100)) {
        const b = done.slice(from).find(x => x.op === op);
        if (b) return b;
      }
      return {};
    };
    const pick = (b, ...keys) => Object.fromEntries(['op', ...keys].filter(k => k in b).map(k => [k, b[k]]));
    const signs = () => page.evaluate(() => [...document.querySelectorAll('#linearTracks .clip[data-name] .cname')].map(c => c.textContent));
    const save = (n) => shot ? page.screenshot({ path: shot + '/clip-aliases-' + (phone ? 'phone-' : 'desktop-') + n + '.png' }) : null;
    const select = async (name) => {
      await page.evaluate((n) => {
        const t = lastState.trackList.find(x => x.clips.some(c => c.name === n));
        selectedClip = { track: t.index, name: n };
        renderLinear(lastState);
        document.querySelector('.clip[data-name="' + n + '"]').scrollIntoView({ block: 'nearest', inline: 'nearest' });
      }, name);
      await page.waitForTimeout(300);
    };
    const button = (name, cls) => page.locator('.clip[data-name="' + name + '"].sel .clbtns ' + cls + ', .clip[data-name="' + name + '"].sel + .clbtns.beside ' + cls).first();

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('.clip[data-name="Riff"]'), null, { timeout: 30000 });
    await page.waitForTimeout(800);

    await select('Riff');
    let k = done.length;
    await button('Riff', '.calias').click();
    out.dup = pick(await sent('duplicateClip', k), 'name', 'alias');
    await page.waitForSelector('.clip[data-name="Riff 2"]', { state: 'attached', timeout: 10000 });
    await page.waitForTimeout(400);
    out.signs = await signs();
    out.outlined = await page.evaluate(() => [...document.querySelectorAll('.clip.clinked:not(.sel)')].map(c => c.dataset.name));
    await save('linked');

    // First note of Riff up by two rows
    await page.evaluate(() => {
      const t = lastState.trackList.find(x => x.clips.some(c => c.name === 'Riff'));
      openClipEdit(t, t.clips.find(c => c.name === 'Riff'));
    });
    const note = page.locator('#prGrid .prnote[data-pitch="60"]').first();
    await note.waitFor({ timeout: 10000 });
    await note.scrollIntoViewIfNeeded();
    await page.waitForTimeout(500);
    const b = await note.boundingBox();
    k = done.length;
    await page.mouse.move(b.x + 4, b.y + b.height / 2);
    await page.mouse.down();
    await page.mouse.move(b.x + 4, b.y - b.height * 1.5, { steps: 6 });
    await page.mouse.up();
    out.note = pick(await sent('setMidiNotes', k), 'name');
    await page.waitForTimeout(800);
    await save('note');

    await select('Riff 2');
    await button('Riff 2', '.cprops').click();
    await page.waitForSelector('#clipUnlinkBtn', { timeout: 5000 });
    await save('unlink');
    k = done.length;
    await page.click('#clipUnlinkBtn');
    out.unlink = pick(await sent('setClip', k), 'name', 'alias');
    await page.waitForFunction(() => !document.querySelector('#linearTracks .clip .cname')?.textContent.includes('🔗'), null, { timeout: 10000 }).catch(() => {});
    out.signsAfter = await signs();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

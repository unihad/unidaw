// Sample folders in the Flow UI (sample_folders_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project sample-folders open: Kit in the chain of
// Drums → Folders… → + Add folder… → Folder of this song → Samples → Add
// this folder → search → Remove (first dismissed, then confirmed). Then a path typed
// without Enter, a wrong path, the built-in kits, and the way from the
// search (Ctrl+K). The folder dialog opens songs again afterwards.
//   node tests/sample_folders_check.js --port <port> --dir <song folder> [--shots <dir>] [--width 1366 --height 768]
// Output: one JSON line {pick, added, hits, kept, removed, hitsAfter, typed, wrong, builtin, palette, songs, cut, sent, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), dir = arg('dir'), shots = arg('shots', '');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: [], cut: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const c = JSON.parse(rq.postData() || '{}');
        if (c.op === 'sampleLibraries' && (c.add || c.remove)) out.sent.push(c.add ? { add: c.add } : { remove: c.remove });
      } catch (e) {}
    });
    let accept = false, asked = '';
    page.on('dialog', d => { asked = d.message(); (accept ? d.accept() : d.dismiss()).catch(() => {}); });
    const shot = async (name) => { if (shots) await page.screenshot({ path: `${shots}/agent-daw-sample-folders-${name}-${width < 600 ? 'phone' : 'desktop'}.png` }); };
    const isOpen = (id, on) => page.waitForFunction(([id, on]) => document.querySelector(id).open === on, [id, on], { timeout: 10000 });
    const rows = () => page.evaluate(() => [...document.querySelectorAll('#sampleDirList .sdir')]
      .map(r => ({ name: r.dataset.name, text: r.querySelector('.dim').textContent, remove: !!r.querySelector('button') })));
    // buttons of a dialog that reach out of the window
    const inside = async (where) => {
      await page.waitForTimeout(400);
      out.cut.push(...await page.evaluate(([sel, where]) => [...document.querySelectorAll(sel + ' button')].filter(b => {
        const r = b.getBoundingClientRect();
        return r.width && (r.left < 0 || r.right > innerWidth + 0.5);
      }).map(b => where + ': ' + b.textContent), [where, where]));
    };
    const row = (name) => page.locator(`#sampleDirList .sdir[data-name="${name}"]`);
    const search = async (words) => {
      await page.fill('#sampleQuery', words);
      const done = page.waitForResponse(r => (r.request().postData() || '').includes('"search"'), { timeout: 10000 });
      await page.keyboard.press('Enter');
      await done;
      await page.waitForTimeout(400);
      return page.evaluate(() => [...document.querySelectorAll('.samplerow:not([data-name]) .sname')].map(x => x.textContent));
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'), null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const slot = page.locator('.chain[data-name="Drums"] .slot[data-name="Kit"] .sname').first();
    if (!(await slot.isVisible().catch(() => false))) await page.locator('.docktab[data-tab="routing"]').first().click();
    await slot.click();
    await page.waitForSelector('.samplerbox .sfolders', { timeout: 10000 });

    // Add with clicks only
    await page.click('.samplerbox .sfolders');
    await isOpen('#sampleDirsDlg', true);
    await page.click('#sampleDirAdd');
    await isOpen('#dirPick', true);
    await page.waitForSelector('#dirList .songdir', { timeout: 10000 });
    out.pick = await page.evaluate(() => ({ title: document.querySelector('#dirPick').label, button: document.querySelector('#dirSelBtn').textContent,
      tests: !!document.querySelector('#dirTests'), songs: document.querySelector('#openProjList').children.length }));
    await page.click('#dirList .songdir');
    await page.click('#dirList button[data-name="Samples"]');
    await page.waitForFunction((p) => browsePath === p, dir + '/Samples', { timeout: 10000 });
    await inside('#dirPick');
    await shot('pick');
    await page.click('#dirSelBtn');
    await isOpen('#dirPick', false);
    await row('Samples').filter({ hasText: '1 sample ' }).waitFor({ timeout: 15000 });
    out.added = await rows();
    await inside('#sampleDirsDlg');
    await shot('list');
    await page.keyboard.press('Escape');
    await isOpen('#sampleDirsDlg', false);
    await page.waitForTimeout(400);
    out.hits = await search('warm chord');

    // Remove: dismissed keeps it, confirmed takes it out, also from the hits
    await page.click('.samplerbox .sfolders');
    await row('Samples').locator('button').click();
    await page.waitForTimeout(400);
    out.kept = { asked, there: (await rows()).some(r => r.name === 'Samples') };
    accept = true;
    await row('Samples').locator('button').click();
    await row('Samples').waitFor({ state: 'detached', timeout: 10000 });
    out.removed = await rows();
    await page.click('#sampleDirsDlg .dirfoot .ghost');
    await isOpen('#sampleDirsDlg', false);
    await page.waitForTimeout(800);
    out.hitsAfter = await page.evaluate(() => [...document.querySelectorAll('.samplerow:not([data-name]) .sname')].map(x => x.textContent));

    // From the search (Ctrl+K); a wrong path keeps the dialog, a typed one counts without Enter
    await page.keyboard.press('Control+k');
    await isOpen('#paletteDlg', true);
    await page.fill('#paletteInput', 'sample folder');
    await page.waitForTimeout(800);
    out.palette = await page.evaluate(() => (document.querySelector('#paletteList [role="option"]') || {}).textContent || '');
    await page.keyboard.press('Enter');
    await isOpen('#sampleDirsDlg', true);
    // (the first search over everything can hold the list back: the dialog is open meanwhile)
    await row('Built-in kits').waitFor({ timeout: 60000 });
    await page.click('#sampleDirAdd');
    await isOpen('#dirPick', true);
    await page.waitForSelector('#dirList .songdir', { timeout: 10000 });
    await page.fill('#dirPath', dir + '/nowhere');
    await page.click('#dirSelBtn');
    await page.waitForTimeout(600);
    out.wrong = await page.evaluate(() => ({ open: document.querySelector('#dirPick').open, status: document.querySelector('#status').textContent }));
    await page.fill('#dirPath', dir + '/Samples');
    await page.click('#dirSelBtn');
    await isOpen('#dirPick', false);
    await row('Samples').waitFor({ timeout: 10000 });
    out.typed = (await rows()).map(r => r.name);
    await row('Samples').locator('button').click();
    await row('Samples').waitFor({ state: 'detached', timeout: 10000 });

    // Esc in the folder dialog leaves the list open; the dialog opens songs again
    await page.click('#sampleDirAdd');
    await isOpen('#dirPick', true);
    await page.waitForTimeout(500);
    await page.keyboard.press('Escape');
    await isOpen('#dirPick', false);
    await page.waitForTimeout(400);
    out.escList = await page.evaluate(() => document.querySelector('#sampleDirsDlg').open);
    await page.evaluate(() => { document.querySelector('#sampleDirsDlg').open = false; });
    await page.waitForTimeout(400);
    await page.evaluate(() => dirOpen());
    await page.waitForSelector('#dirTests', { state: 'attached', timeout: 10000 });
    out.songs = await page.evaluate(() => ({ title: document.querySelector('#dirPick').label, button: document.querySelector('#dirSelBtn').textContent,
      songdir: !!document.querySelector('#dirList .songdir'), newBtn: document.querySelector('#dirNewBtn').getClientRects().length > 0 }));
  } catch (e) {
    out.errors.push(String(e.stack || e).split('\n').filter((l, i) => !i || l.includes('sample_folders_check')).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

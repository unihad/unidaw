// Look inside a song folder in the dialog "Open project folder"
// (song_folders_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) with the test
// project song-folders active: folder icon → the active song under "Open
// projects" (browse its folder) → click "Live take" (a song folder: browsed,
// not opened) → "+ New folder" Vocals → "↑ Up" → "Open this song". Then
// back up to the folder of the first song and a double-click on it opens it.
// Last, entries that open on one click, with a double-click: the closed song
// in the recent list of the dialog and of the start panel, a test project.
// Before that one the start folder: own folders in view, test projects folded,
// the path field.
//   node tests/song_folders_check.js --port <port> --dir <song folder> [--shots <folder>] [--width 1366 --height 768]
// Output: one JSON line {guide, top, inside, selBtn, vocals, afterUp, opened, dbl, dblOps, recent, start, startFolder, path, cut, testProj, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const dir = arg('dir');
const shots = arg('shots');
const width = +arg('width', 1366), height = +arg('height', 768);
const live = dir + '/Live take';

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { sent.push(JSON.parse(rq.postData() || '{}')); } catch (e) {}
    });
    const shot = async (name) => { if (shots) await page.screenshot({ path: path.join(shots, name + '.png') }); };
    const at = (p) => page.waitForFunction((p) => browsePath === p, p, { timeout: 10000 });
    const listing = () => page.evaluate(() => [...document.querySelectorAll('#dirList button[data-name]')]
      .map(b => ({ name: b.dataset.name, song: !!b.querySelector('.songtag'), title: b.title })));

    const guide = () => page.evaluate(async () => (await api('guideState')).guide || {});
    out.guide = {};

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && tree.projectDir, null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Folder icon, then the active song under "Open projects": its folder
    await page.click('#projBtn');
    await page.waitForSelector('#openProjList .openproj.active button', { timeout: 10000 });
    await page.click('#openProjList .openproj.active button');
    await at(dir);
    await page.waitForTimeout(300);
    out.top = await listing();
    await shot('inside-song-folder');

    // A song folder inside: one click browses it (the dialog stays open)
    await page.click('#dirList button[data-name="Live take"]');
    await at(live);
    await page.waitForTimeout(300);
    out.inside = { open: await page.evaluate(() => $('#dirPick').open), list: await listing(), project: await page.evaluate(() => tree.projectDir) };
    out.selBtn = await page.evaluate(() => $('#dirSelBtn').textContent);

    // New folder there
    await page.click('#dirNewBtn');
    await page.fill('#dirNewName', 'Vocals');
    await page.click('#dirNewRow button');
    await at(live + '/Vocals');
    out.vocals = true;
    await page.waitForTimeout(300);
    out.guide.created = (await guide()).target;
    await shot('guide-after-create');

    // Up: back in the song folder, Vocals listed
    await page.click('#dirUpBtn');
    await at(live);
    await page.waitForTimeout(300);
    out.afterUp = await listing();
    out.guide.up = (await guide()).target;
    await shot('subfolder-created');

    // Open this song
    await page.click('#dirSelBtn');
    await page.waitForFunction((p) => tree && tree.projectDir === p, live, { timeout: 30000 });
    await page.waitForTimeout(500);
    out.opened = { project: await page.evaluate(() => tree.projectDir), open: await page.evaluate(() => $('#dirPick').open) };

    out.guide.opened = (await guide()).done;
    await page.evaluate(() => api('guideStop'));

    // Double-click on a song folder opens it without browsing into it
    await page.waitForTimeout(500);
    await page.click('#projBtn');
    await page.waitForSelector('#openProjList .openproj.active button', { timeout: 10000 });
    await page.click('#openProjList .openproj.active button');
    await at(live);
    await page.click('#dirUpBtn');
    await at(dir);
    await page.click('#dirUpBtn');
    await at(path.dirname(dir));
    await page.waitForTimeout(300);
    const k = sent.length;
    await page.dblclick('#dirList button[data-name="' + path.basename(dir) + '"]');
    await page.waitForFunction((p) => tree && tree.projectDir === p, dir, { timeout: 30000 });
    await page.waitForTimeout(500);
    out.dbl = { project: await page.evaluate(() => tree.projectDir), open: await page.evaluate(() => $('#dirPick').open) };
    out.dblOps = sent.slice(k).filter(s => s.op === 'listDir' || s.op === 'treeOpen' || s.op === 'switchProject')
      .map(s => s.op + (s.path ? ' ' + s.path : ''));

    // Entries that open on one click: a double-click opens once, no error
    const OPENS = ['treeOpen', 'treeSeed', 'openTestProject', 'switchProject'];
    const dblOpen = async (sel, text, done, arg) => {
      const from = sent.length;
      await page.locator(sel, { hasText: text }).first().dblclick();
      await page.waitForFunction(done, arg, { timeout: 60000 });
      await page.waitForTimeout(1000);
      return { ops: sent.slice(from).map(s => s.op).filter(o => OPENS.includes(o)),
               project: await page.evaluate(() => tree.projectDir),
               status: await page.evaluate(() => $('#status').textContent) };
    };
    const isOpen = (p) => tree && tree.projectDir === p;
    await page.evaluate((p) => api('treeClose', { project: p }), live);
    await page.click('#projBtn');
    await page.waitForSelector('#dirList .recentdir', { timeout: 10000 });
    out.recent = await dblOpen('#dirList .recentdir', 'Live take', isOpen, live);
    await shot('double-click-recent');

    // Start panel: no song open
    await page.evaluate(async (dirs) => { for (const p of dirs) await api('treeClose', { project: p }); }, [dir, live]);
    await page.reload();
    await page.waitForSelector('#recentList .recent', { state: 'visible', timeout: 30000 });
    out.start = await dblOpen('#recentList .recent', live, isOpen, live);

    await page.click('#projBtn');
    await page.waitForFunction(() => document.querySelectorAll('#dirTests .testproj').length, null, { timeout: 10000 });
    // Start folder: the own folders are in view without scrolling, the test
    // projects are folded into one row above them
    out.startFolder = await page.evaluate(() => {
      const list = $('#dirList'), own = list.querySelector('button[data-name]');
      const box = list.getBoundingClientRect(), b = own && own.getBoundingClientRect();
      return { inView: !!b && b.top >= box.top && b.bottom <= box.bottom, scrolled: list.scrollTop,
               open: $('#dirTests').open, tests: list.querySelectorAll('.testproj').length,
               head: $('#dirTests summary').textContent };
    });
    await shot('start-folder');

    // Path field: a typed path, one from the folder shown, a wrong one
    const go = async (text) => { await page.fill('#dirPath', text); await page.press('#dirPath', 'Enter'); };
    await go(dir);
    await at(dir);
    await go('Live take');
    await at(live);
    await go(dir + '/nowhere');
    await page.waitForFunction(() => $('#status').textContent.includes('no such dir'), null, { timeout: 10000 });
    out.path = { browse: await page.evaluate(() => browsePath), field: await page.inputValue('#dirPath') };
    await shot('path-not-found');

    await page.evaluate(() => dirOpen());
    await page.click('#dirTests summary');
    await page.waitForSelector('#dirList .testproj', { timeout: 10000 });
    await shot('test-projects-open');
    // Phone width: no tag of a test project is cut off
    await page.setViewportSize({ width: 390, height: 844 });
    out.cut = await page.evaluate(() => {
      const right = $('#dirList').getBoundingClientRect().right;
      return [...document.querySelectorAll('#dirList .testproj')].filter(b => b.querySelector('.songtag').getBoundingClientRect().right > right).map(b => b.textContent);
    });
    await shot('test-projects-phone');
    await page.setViewportSize({ width, height });
    out.testProj = await dblOpen('#dirList .testproj', 'song folder', (p) => tree && tree.projectDir && tree.projectDir !== p, live);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

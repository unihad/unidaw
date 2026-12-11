// Look inside a song folder in the dialog "Open project folder"
// (song_folders_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) with the test
// project song-folders active: folder icon → the active song under "Open
// projects" (browse its folder) → click "Live take" (a song folder: browsed,
// not opened) → "+ New folder" Vocals → "↑ Up" → "Open this song". Then
// back up to the folder of the first song and a double-click on it opens it.
//   node tests/song_folders_check.js --port <port> --dir <song folder> [--shots <folder>] [--width 1366 --height 768]
// Output: one JSON line {top, inside, selBtn, vocals, afterUp, opened, dbl, dblOps, errors}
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

    // Up: back in the song folder, Vocals listed
    await page.click('#dirUpBtn');
    await at(live);
    await page.waitForTimeout(300);
    out.afterUp = await listing();
    await shot('subfolder-created');

    // Open this song
    await page.click('#dirSelBtn');
    await page.waitForFunction((p) => tree && tree.projectDir === p, live, { timeout: 30000 });
    await page.waitForTimeout(500);
    out.opened = { project: await page.evaluate(() => tree.projectDir), open: await page.evaluate(() => $('#dirPick').open) };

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
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

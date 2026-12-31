// Bar "This song cannot be saved" of the Flow UI (song_no_write_flow in
// run_tests.py). The song in --dir is open and writable; the check takes the
// write access away and gives it back. --other: a second song on disk.
//   node tests/song_no_write_check.js --port <port> --dir <song> --other <song> [--shots <folder>]
// Output: one JSON line {before, sizes, closed, again, asked, kept, gone, saved, errors}
const { chromium } = require('playwright');
const fs = require('fs');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), dir = arg('dir'), other = arg('other'), shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sizes: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    let answer = false;
    page.on('dialog', d => { out.asked = d.message(); return answer ? d.accept() : d.dismiss(); });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow', { timeout: 30000 });
    const shown = () => page.waitForSelector('#saveBar:not(.hide)', { timeout: 10000 });
    const hidden = () => page.waitForSelector('#saveBar', { state: 'hidden', timeout: 10000 });
    const isOpen = (d) => page.evaluate(async x => (await api('listProjects')).projects.some(p => p.dir === x), d);
    await page.waitForTimeout(500);
    out.before = await page.isVisible('#saveBar');

    fs.chmodSync(dir, 0o555);
    await shown();
    for (const [w, h] of [[1366, 768], [390, 844]]) {
      await page.setViewportSize({ width: w, height: h });
      await page.waitForTimeout(400);
      out.sizes.push(await page.evaluate(() => {
        const r = document.querySelector('#saveBar').getBoundingClientRect();
        const q = document.querySelector('#saveClose').getBoundingClientRect();
        const free = document.querySelector('#saveClose').contains(document.elementFromPoint(q.x + q.width / 2, q.y + q.height / 2));
        const covers = ['#topbar', '#app', '#statusbar'].filter(s => {
          const o = document.querySelector(s).getBoundingClientRect();
          return o.width > 0 && o.left < r.right - 1 && o.right > r.left + 1 && o.top < r.bottom - 1 && o.bottom > r.top + 1;
        });
        return { w: innerWidth, covers, free, inside: r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight,
                 text: document.querySelector('#saveText').textContent };
      }));
      if (shots) await page.screenshot({ path: `${shots}/agent-daw-not-saved-${w > 500 ? 'desktop' : 'phone'}.png` });
    }
    await page.setViewportSize({ width: 1366, height: 768 });

    // × hides it over several polls; another song and back shows it again
    await page.click('#saveClose');
    await page.waitForTimeout(1000);
    out.closed = !(await page.isVisible('#saveBar'));
    await page.evaluate(() => api('renameTrack', { track: 'Keys', name: 'Piano' }));
    await page.evaluate(d => api('treeOpen', { dir: d, keepOpen: true }), other);
    await page.waitForTimeout(1000);
    await page.evaluate(d => switchProject(d), dir);
    await shown();
    out.again = true;

    // Closing it from the list of open songs asks first
    await page.evaluate(d => switchProject(d), other);
    await hidden();
    await page.evaluate(d => closeProject(d), dir);
    out.kept = await isOpen(dir);
    answer = true;
    await page.evaluate(d => closeProject(d), dir);
    out.gone = !(await isOpen(dir));

    // Writing works again: saved, the bar goes by itself
    await page.evaluate(d => api('treeOpen', { dir: d, keepOpen: true }), dir);
    await page.evaluate(() => api('renameTrack', { track: 'Keys', name: 'Piano' }));
    await shown();
    await page.waitForTimeout(800);
    fs.chmodSync(dir, 0o755);
    await hidden();
    out.saved = true;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

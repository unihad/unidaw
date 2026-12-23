// Delete a track in the Flow UI (delete_track_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "delete-track" open, clicks the trash
// button in the head of the track once (arms, sends nothing) and again
// (deleteTrack), then Undo in the status line.
//   node tests/delete_track_check.js --port <port> --track <name> [--width w --height h] [--shot <png>]
// Output: one JSON line {visible, inside, firstOps, deleteOps, rowGone, status, undoOps, rowBack, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                  'listAutomatable', 'guideStatus'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });

    const row = '.ltrow[data-name="' + track + '"]';
    const btn = row + ' .deltrk';
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(btn, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Visible and whole inside the track head
    const geo = await page.evaluate(sel => {
      const b = document.querySelector(sel);
      const head = b.closest('.ltlabel');
      const r = b.getBoundingClientRect(), h = head.getBoundingClientRect();
      const top = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
      return { w: r.width, h: r.height, inside: r.left >= h.left - 0.5 && r.right <= h.right + 0.5 && r.top >= h.top - 0.5 && r.bottom <= h.bottom + 0.5,
               onTop: !!top && (top === b || b.contains(top)) };
    }, btn);
    out.visible = geo.w > 0 && geo.h > 0 && geo.onTop;
    out.inside = geo.inside;
    if (shot) await page.screenshot({ path: shot });

    // First click arms the button, sends nothing
    let k = sent.length;
    await page.click(btn);
    await page.waitForTimeout(300);
    out.firstOps = sent.slice(k);

    // Second click deletes
    k = sent.length;
    await page.click(btn);
    await page.waitForFunction(r => !document.querySelector(r), row, { timeout: 10000 });
    out.rowGone = true;
    await page.waitForSelector('#status .toastbtn', { timeout: 5000 });
    out.deleteOps = sent.slice(k);
    out.status = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-deleted.png') });

    // Undo in the status line brings the row back
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await page.waitForSelector(row, { timeout: 10000 });
    out.undoOps = sent.slice(k);
    out.rowBack = true;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

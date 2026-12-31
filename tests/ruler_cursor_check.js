// Ruler cursor on the grid (ruler_cursor_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// and clicks into the ruler: zoomed in the cursor snaps to the 1/16 grid,
// zoomed out to the bar, Ctrl+click places it freely. Then a MIDI clip drawn
// in the piano roll starts exactly at the snapped cursor.
//   node tests/ruler_cursor_check.js --port <port> --track <index> --at <s>
// Output: one JSON line {fine, coarse, free, fine2, status, sent, answer, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const at = +arg('at');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('response', async rs => {
      try { if (JSON.parse(rs.request().postData() || '{}').op === 'addMidiClip') out.answer = await rs.json(); } catch (e) {}
    });
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { const b = JSON.parse(rq.postData() || '{}'); if (b.op === 'addMidiClip') sent.push(b); } catch (e) {}
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Click into the ruler at song time t with the zoom z (px per second)
    const clickAt = async (t, z, modifiers) => {
      const x = await page.evaluate(([t, z]) => {
        pps = z; renderLinear(lastState);
        const sc = $('#linearScroll');
        sc.scrollLeft = Math.max(0, t * pps - 300);
        return laneOffsetPx() + t * pps;
      }, [t, z]);
      const r = await page.locator('#linearRuler').boundingBox();
      for (const k of modifiers || []) await page.keyboard.down(k);
      await page.mouse.click(x, r.y + r.height / 2);
      for (const k of modifiers || []) await page.keyboard.up(k);
      await page.waitForTimeout(200);
      return page.evaluate(() => cursorPos);
    };
    out.fine = await clickAt(at, 100);
    out.status = await page.locator('#status').textContent();
    out.coarse = await clickAt(at, 10);
    out.free = await clickAt(at, 100, ['Control']);
    out.fine2 = await clickAt(at, 100);

    // A MIDI clip from the piano roll starts at the cursor
    await page.evaluate(async (tr) => {
      selectedMidiTrack = tr;
      prNotes = [{ pitch: 60, start: 0, length: 0.5, velocity: 100 }];
      await doAddMidiClip();
    }, track);
    for (const t0 = Date.now(); Date.now() - t0 < 10000 && !sent.length; ) await page.waitForTimeout(100);
    await page.waitForTimeout(500);
    out.sent = sent;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

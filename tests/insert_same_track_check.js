// Several files on one track (insert_same_track_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH): drops --first at 0 s and --second at 4 s onto the row of the
// track "Files", inserts --first with the button at the play cursor (8 s)
// and drops --second over the first clip (1 s, Shift = no snapping), then
// --first over that take (2 s) after a change of its level: this insert opens
// a new node, whose message replaces the one of the insert.
// With --shots <dir>: a screenshot after the third insert and after the last.
//   node tests/insert_same_track_check.js --port <port> --first <wav> --second <wav> --size <w>x<h> [--shots <dir>]
// Output: one JSON line {steps: [{add, reply, status}], errors}
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);

(async () => {
  const browser = await chromium.launch();
  const out = { steps: [], errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-name="Files"]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // One insert: the addClip it sends, its reply and the status line
    const insert = async (act) => {
      const reply = page.waitForResponse(r => r.url().endsWith('/command') && (r.request().postData() || '').includes('"addClip"'), { timeout: 15000 });
      await act();
      const r = await reply;
      await page.waitForTimeout(1000);
      out.steps.push({ add: JSON.parse(r.request().postData()), reply: await r.json(),
                       status: await page.evaluate(() => document.querySelector('#status .msg').textContent) });
    };
    const drop = (file, t) => insert(() => page.evaluate(([b64, name, t]) => {
      document.querySelector('#linearScroll').scrollLeft = Math.max(0, t * pps - 30);
      const row = document.querySelector('#linearTracks .ltrow[data-name="Files"]');
      row.scrollIntoView({ block: 'nearest' });
      const r = row.getBoundingClientRect(), x = laneOffsetPx() + t * pps, y = r.top + r.height / 2;
      const dt = new DataTransfer();
      dt.items.add(new File([Uint8Array.from(atob(b64), c => c.charCodeAt(0))], name, { type: 'audio/wav' }));
      const el = document.elementFromPoint(x, y);
      for (const k of ['dragenter', 'dragover', 'drop'])
        el.dispatchEvent(new DragEvent(k, { dataTransfer: dt, bubbles: true, cancelable: true, clientX: x, clientY: y, shiftKey: true }));
    }, [fs.readFileSync(file).toString('base64'), path.basename(file), t]));
    const shot = async (name) => { if (arg('shots')) await page.screenshot({ path: `${arg('shots')}/insert-${name}-${arg('size')}.png` }); };

    await drop(arg('first'), 0);
    await drop(arg('second'), 4);
    await page.evaluate(() => { cursorPos = 8; drawCursor(); });
    await insert(() => page.setInputFiles('#audioFile', arg('first')));
    await shot('next-to-each-other');
    await drop(arg('second'), 1);
    await shot('over-a-clip');
    await page.evaluate(track => api('setClip', { track, name: 'high', gainDb: -3 }), out.steps[3].reply.track);
    await page.waitForTimeout(800);
    await drop(arg('first'), 2);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

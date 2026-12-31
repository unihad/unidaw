// Video bar in the ruler of the Flow UI (video_bar_flow in run_tests.py).
// The open project carries a silent 6 s video at offset 0 (setVideo {file}).
//   node tests/video_bar_check.js --port <port> --dir <project folder> [--shots <folder>]
// "Starts at" 2 and -1, a drag to the left, then the project closed and
// opened again: after each step the bars in the ruler, the status line, the
// field and the offset of the daemon.
// Output: one JSON line {steps: {<name>: {bars: [{left, width}], pps, say, field, offset,
// duration, title, soundOff}}, phone, cleared: <bars after ×>, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const url = `http://127.0.0.1:${arg('port')}/ui`;
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { steps: {}, errors: [] };
  try {
    const open = async (width, height) => {
      const page = await browser.newPage({ viewport: { width, height } });
      page.on('pageerror', e => out.errors.push(String(e)));
      await page.goto(url);
      await ready(page);
      return page;
    };
    const ready = (page) => page.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.video
                                                       && document.querySelector('.vidbar'), null, { timeout: 30000 });
    const look = (page) => page.evaluate(() => ({
      bars: [...document.querySelectorAll('.vidbar')].map(b => ({ left: parseFloat(b.style.left), width: b.getBoundingClientRect().width })),
      pps, say: sayMsg, field: document.querySelector('#videoOffset').value, offset: lastState.video.offset,
      duration: lastState.video.duration, title: document.querySelector('.vidbar').title.split('\n')[0],
      soundOff: document.querySelector('#videoAudioBtn').disabled,
    }));
    const shot = (page, name) => shots ? page.screenshot({ path: `${shots}/agent-daw-video-bar-${name}.png` }) : null;
    // The offset of the daemon is in and the timeline drawn from it
    const settled = async (page, seq, ok) => {
      await page.waitForFunction(([n]) => saySeq > n && sayMsg.startsWith('video starts at'), [seq], { timeout: 10000 });
      await page.waitForFunction(ok, null, { timeout: 10000 });
      await page.waitForTimeout(300);
    };

    const page = await open(1366, 768);
    out.steps.start = await look(page);
    for (const v of ['2', '-1']) {
      const seq = await page.evaluate(() => saySeq);
      await page.fill('#videoOffset', v);
      await page.keyboard.press('Enter');
      await settled(page, seq, `lastState.video.offset === ${v}`);
      out.steps['typed ' + v] = await look(page);
      await shot(page, 'starts-at-' + v);
    }

    // Drag from -1 by about one more second to the left
    const seq = await page.evaluate(() => saySeq);
    const box = await page.locator('.vidbar').last().boundingBox();
    const px = await page.evaluate(() => pps);
    const x = box.x + box.width / 2, y = box.y + box.height / 2;
    await page.mouse.move(x, y);
    await page.mouse.down();
    await page.mouse.move(x - px / 2, y, { steps: 5 });
    await page.mouse.move(x - px, y, { steps: 5 });
    await page.mouse.up();
    await settled(page, seq, 'lastState.video.offset < -1.5');
    out.steps.dragged = await look(page);

    // Closed and opened again: the numbers come from the project file now
    await page.evaluate(async (dir) => { await api('treeClose'); await api('treeOpen', { dir }); }, arg('dir'));
    await page.reload();
    await ready(page);
    await page.waitForTimeout(500);
    out.steps.reopened = await look(page);
    await shot(page, 'reopened');
    await page.close();

    const phone = await open(390, 844);
    await phone.waitForTimeout(500);
    out.phone = await look(phone);
    await shot(phone, 'reopened-phone');
    await phone.evaluate(() => clearVideo());
    await phone.waitForFunction(() => !lastState.video, null, { timeout: 10000 });
    await phone.waitForTimeout(300);
    out.cleared = await phone.evaluate(() => document.querySelectorAll('.vidbar').length);
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

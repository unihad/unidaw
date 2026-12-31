// Hint for a bend while MPE is off in the instrument (mpe_hint_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), bends the C5 of the clip "Riff" on track
// "4OSC" with Shift+drag and reads the status line. Then does what the hint
// says — track head, instrument, switch MPE — and bends again.
//   node tests/mpe_hint_check.js --port <port> --size <w>x<h> [--shots <dir>]
// Output: one JSON line {first, visible, second, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async (name) => { if (arg('shots')) await page.screenshot({ path: arg('shots') + '/mpe-hint-' + name + '-' + arg('size') + '.png' }); };
    const row = '.ltrow[data-name="4OSC"]:not(.lanerow)';
    const note = page.locator('#prGrid .prnote[data-pitch="72"]');
    const bend = async (rows) => {
      await note.evaluate(e => e.scrollIntoView({ block: 'center' }));   // in one step: a redraw may come in between
      const b = await note.evaluate(e => { const r = e.getBoundingClientRect(); return { x: r.x, y: r.y, width: r.width, height: r.height }; });   // boundingBox is null when a redraw comes in between
      await page.keyboard.down('Shift');
      await page.mouse.move(b.x + 8, b.y + b.height / 2);
      await page.mouse.down();
      await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2 - rows * b.height, { steps: 5 });
      const reply = page.waitForResponse(r => (r.request().postData() || '').includes('"editNotes"'), { timeout: 15000 });
      await page.mouse.up();
      await page.keyboard.up('Shift');
      await reply;
      await page.waitForFunction(() => /^bend \+/.test(document.querySelector('#status .msg')?.textContent || ''), null, { timeout: 10000 });
      return page.locator('#status .msg').textContent();
    };

    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForSelector(row + ' .ltlabel', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.locator(row + ' .clip[data-name="Riff"]').dblclick();
    await note.waitFor({ timeout: 10000 });
    await page.waitForTimeout(500);

    out.first = await bend(2);
    // the whole text: inside the window and not cut off in its box
    out.visible = await page.evaluate(() => {
      const r = document.createRange();
      r.selectNodeContents(document.querySelector('#status .msg'));
      const t = r.getBoundingClientRect(), s = document.querySelector('#status').getBoundingClientRect();
      return t.left >= 0 && t.top >= 0 && t.right <= innerWidth && t.bottom <= innerHeight
             && t.right <= s.right + 1 && t.bottom <= s.bottom + 1;
    });
    await shot('status');

    // what the hint says
    await page.click(row + ' .ltlabel');
    await page.locator('#trackWin .chain .slot .sname', { hasText: '4OSC' }).click();
    const mpe = page.locator('#trackWin .plugcard .dvswitch[aria-label="MPE"], #trackWin .plugcard .dvswitch[title="MPE"]').first();
    await mpe.waitFor({ timeout: 10000 });
    await mpe.evaluate(e => e.scrollIntoView({ block: 'center' }));   // in one step: a redraw of the card may come in between
    await shot('card');
    const set = page.waitForResponse(r => (r.request().postData() || '').includes('"setParameter"'), { timeout: 10000 });
    await mpe.click();
    await set;
    await page.locator('#trackWin .popx').first().click();   // Esc would end the clip edit too
    await page.waitForTimeout(500);   // the roll draws again after the setting
    await page.evaluate(() => say(''));
    out.second = await bend(3);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

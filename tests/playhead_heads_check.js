// The playhead line does not run over the track heads (playhead_heads_flow in
// run_tests.py): headless Chromium (playwright, NODE_PATH), 1366 x 768 and phone
// size. The heads are compared as pictures, with the line and with it taken out.
//   node tests/playhead_heads_check.js --port <port> [--shots <dir>]
// Output: one JSON line {desktop: {...}, phone: {...}, errors}
const { chromium } = require('playwright');
const args = process.argv.slice(2);
const opt = n => args.includes(n) ? args[args.indexOf(n) + 1] : null;
const port = opt('--port'), shots = opt('--shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const run = async (name, viewport) => {
    const o = out[name] = {};
    const ctx = await browser.newContext({ viewport });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(name + ': ' + e));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#linearTracks .clip', { timeout: 30000 });
    await page.waitForTimeout(500);
    // x: the line against the right edge of the heads; same: the line changes nothing in the picture of the heads
    const look = async left => {
      await page.evaluate(v => { document.querySelector('#linearScroll').scrollLeft = v; }, left);
      await page.waitForTimeout(250);
      const r = await page.evaluate(() => {
        const box = q => document.querySelector(q).getBoundingClientRect();
        const h = box('#linearTracks .ltlabel'), s = box('#secRow .ltlabel'), p = box('#playhead');
        const seen = getComputedStyle(document.querySelector('#playhead')).visibility === 'visible';
        return { x: p.left - h.right, seen, scroll: document.querySelector('#linearScroll').scrollLeft,
                 clip: { x: h.left, y: s.top, width: h.width - 10, height: h.bottom - s.top } };   // 10 px: the glow of a line at the edge
      });
      const { clip, ...q } = r;
      const a = await page.screenshot({ clip });
      const style = await page.addStyleTag({ content: '#playhead { display: none !important; }' });
      const b = await page.screenshot({ clip });
      await style.evaluate(e => e.remove());
      return { ...q, same: a.equals(b) };
    };
    o.zero = await look(0);
    o.behind = await look(90);
    if (shots) await page.screenshot({ path: `${shots}/agent-daw-playhead-${name}.png` });
    o.back = await look(0);
    // Off the zero, by a click in the ruler: seen until the scrolling takes it behind the heads
    const at = await page.evaluate(() => { const r = document.querySelector('#linearRuler').getBoundingClientRect(); return { x: r.left + 60, y: r.bottom - 4 }; });
    await page.mouse.click(at.x, at.y);
    await page.waitForTimeout(400);
    o.moved = await look(20);
    o.movedBehind = await look(150);
    await page.keyboard.press('Home');
    await page.waitForTimeout(400);
    await ctx.close();
  };
  for (const [name, viewport] of [['desktop', { width: 1366, height: 768 }], ['phone', { width: 390, height: 844 }]])
    await run(name, viewport).catch(e => out.errors.push(name + ': ' + String(e).split('\n')[0]));
  console.log(JSON.stringify(out));
  await browser.close();
})();

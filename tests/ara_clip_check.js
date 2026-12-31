// ARA editor in the clip settings (ara_clip_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "ara-clip" open and an ARA plugin installed: opens the
// clip in the Audio editor, picks the plugin in the row "ARA editor", opens and
// closes its window with "Edit in …", removes it with × and takes that back
// with Undo in the status line. Records the ops the page sends per step.
//   node tests/ara_clip_check.js --port <port> --clip <name> --plugin <name>
//        [--width 1366 --height 768] [--shot <prefix>] [--missing]
// --missing: the plugin of the clip is not installed: only mark and message.
// Output: one JSON line {steps: {name: [ops]}, params, …, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), clip = arg('clip'), plugin = arg('plugin');
const width = +arg('width', 1366), height = +arg('height', 768), shot = arg('shot');
const OPS = ['setClipAra', 'pluginWindow', 'undo', 'setClip', 'addClipPlugin'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {}, params: {} };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (OPS.includes(body.op)) sent.push(body);
    });
    const step = async (name, fn, until) => {
      const k = sent.length;
      await fn();
      await page.waitForFunction(until, null, { timeout: 60000 }).catch(() => out.errors.push(name + ': expected state not shown'));
      await page.waitForTimeout(300);
      out.steps[name] = sent.slice(k).map(s => s.op);
      out.params[name] = sent.slice(k).map(s => { const p = Object.assign({}, s); delete p.op; return p; })[0] || null;
    };
    const status = () => page.evaluate(() => document.querySelector('#status') ? document.querySelector('#status').textContent : '');
    const inside = (sel) => page.evaluate(sel => {
      const b = document.querySelector(sel).getBoundingClientRect();
      return b.width > 0 && b.left >= 0 && b.right <= innerWidth && b.top >= 0 && b.bottom <= innerHeight;
    }, sel);
    const snap = async (name) => { if (shot) await page.screenshot({ path: shot + '-' + name + '.png' }); };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const el = page.locator('#linearTracks .clip[data-name="' + clip + '"]').first();
    out.title0 = await el.getAttribute('title');
    const b0 = await el.boundingBox();
    await page.mouse.dblclick(b0.x + Math.min(b0.width * 0.4, 120), b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });

    if (args.includes('--missing')) {
      out.head = await page.textContent('#aeAra');
      await page.click('#aeAra');
      await page.waitForTimeout(300);
      out.status = await status();
      out.red = await el.evaluate(e => e.classList.contains('cmissing'));
      await snap('missing');
    } else {
      out.headHidden = !(await page.isVisible('#aeAra'));
      await page.click('#aeProps');
      await page.locator('#clipAraAdd').scrollIntoViewIfNeeded();
      await page.focus('#clipAraAdd');
      await page.waitForFunction(() => document.querySelectorAll('#clipAraAdd option').length > 1, null, { timeout: 120000 });
      out.options = await page.$$eval('#clipAraAdd option', os => os.map(o => o.textContent));
      await step('set', () => page.selectOption('#clipAraAdd', { label: plugin }), () => !!document.querySelector('#clipAraOpen'));
      out.rowInside = await inside('#clipAraOpen') && await inside('#clipAraClear');
      await snap('settings');
      await page.keyboard.press('Escape');
      out.head = await page.textContent('#aeAra');
      out.mark = await el.locator('.cname').textContent();
      out.headInside = await inside('#aeAra');
      await step('open', () => page.click('#aeAra'), () => document.querySelector('#aeAra').getAttribute('aria-pressed') === 'true');
      await snap('editor');
      await step('close', () => page.click('#aeAra'), () => document.querySelector('#aeAra').getAttribute('aria-pressed') === 'false');
      await page.click('#aeProps');
      await page.locator('#clipAraClear').scrollIntoViewIfNeeded();
      await step('clear', () => page.click('#clipAraClear'), () => !!document.querySelector('#clipAraAdd'));
      await page.keyboard.press('Escape');
      await step('undo', () => page.locator('button:visible', { hasText: /^Undo$/ }).last().click(), () => aeFind() && !!aeFind().cl.ara);
    }
    out.scroll = await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth);
  } catch (e) { out.errors.push(String(e).slice(0, 600)); }
  await browser.close();
  console.log(JSON.stringify(out));
})();

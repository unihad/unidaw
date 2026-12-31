// The place "send" in a song without a bus (send_no_bus_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with a guide on the place send of Bass:
// from Complex to Simple, then "+ Add plugin…" is lit because there is no
// bus; the Reverb picked there makes "+ send" of Bass light up.
//   node tests/send_no_bus_check.js --port <port> --width <w> --height <h> [--shot <path prefix>]
// Output: one JSON line {complex: {lit, text}, noBus: {lit, text, inView},
//   rows: {track: lacks a bus}, withBus: {lit, text, options}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const shot = arg('shot');
const width = +arg('width');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height: +arg('height') }, isMobile: width < 900, hasTouch: width < 900 });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.ok && guide, null, { timeout: 30000 });
    // What is lit once `want` is (else what is lit instead), and the hint of the box
    const look = async (want) => {
      await page.waitForFunction(w => { const el = document.querySelector('.guideHi'); return el && el.matches(w); }, want, { timeout: 8000 }).catch(() => {});
      return page.evaluate(() => {
        const el = document.querySelector('.guideHi'), m = $('#guideMissing');
        return { lit: !el ? '' : el.matches('.rmodes button') ? 'mode:' + el.dataset.mode
                      : el.matches('.sendsel') ? 'send:' + el.closest('.chain').dataset.name : el.id || el.className,
                 text: m.style.display === 'none' ? '' : m.textContent };
      });
    };
    await page.evaluate(() => { showComponent('routing'); setRoutingMode('complex'); });
    out.complex = await look('.rmodes button[data-mode="simple"]');
    await page.click('.rmodes button[data-mode="simple"]');
    out.noBus = await look('#addPluginSel');
    out.noBus.inView = await page.evaluate(() => {
      const r = $('#addPluginSel').getBoundingClientRect();
      return document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2) === $('#addPluginSel');
    });
    out.rows = await page.evaluate(() => Object.fromEntries([...document.querySelectorAll('#routing .chain[data-chain]')]
      .map(r => [r.dataset.name, r.classList.contains('nobus')])));
    if (shot) await page.screenshot({ path: shot + '-1-no-bus.png' });
    // The user opens the list (it loads on focus) and picks the Reverb
    await page.focus('#addPluginSel');
    const reverb = () => [...$('#addPluginSel').options].find(o => { try { return JSON.parse(o.value).name === 'Reverb'; } catch (e) { return false; } });
    await page.waitForFunction(reverb, null, { timeout: 40000 });
    await page.selectOption('#addPluginSel', await page.evaluate(`(${reverb})().value`));
    out.withBus = await look('.sendsel');
    out.withBus.options = await page.evaluate(() => [...document.querySelectorAll('.guideHi option')].slice(1).map(o => o.textContent.replace(/ \(p\d+\)$/, '')));
    if (shot) await page.screenshot({ path: shot + '-2-bus.png' });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();

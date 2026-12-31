// The message of an op that also opens a new node, in the Flow UI
// (auto_node_message_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) and runs one step.
//   node tests/auto_node_message_check.js --port <port> --step tempo|search|knob [--width w --height h] [--shot <dir>]
// Output: one JSON line {said: every text of the status line, status, err, cut: its first part is not whole on screen, later, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const step = arg('step');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: width < 600 ? 2 : 1 });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof lastState === 'object' && lastState && lastState.routing);
    await page.waitForTimeout(500);
    const status = () => page.evaluate(() => document.querySelector('#status .msg')?.textContent || '');
    await page.evaluate(() => {
      window.__said = [];
      new MutationObserver(() => window.__said.push(document.querySelector('#status .msg')?.textContent || ''))
        .observe(document.querySelector('#status'), { childList: true });
    });
    const hint = () => page.waitForFunction(() => (document.querySelector('#status .msg')?.textContent || '').includes('starts a new variant'));

    if (step === 'tempo') {
      await page.locator('#linearSections .section[data-name="A"] .sectempo').click();
      await page.locator('#swatchPop input[type=number]').first().fill('60');
      await page.click('#swatchPop .primary');
    } else if (step === 'search') {
      await page.keyboard.press('Control+k');
      await page.waitForSelector('#paletteInput');
      await page.fill('#paletteInput', 'reverb');
      await page.waitForFunction(() => /^reverb/i.test(document.querySelector('#paletteList .phit.active[data-kind=plugin] .ptitle')?.textContent || ''));
      await page.keyboard.press('Enter');
    } else {
      if (!await page.isVisible('.slot[data-name="4OSC"] .sname')) await page.click('.docktab[data-tab="routing"]');
      await page.click('.slot[data-name="4OSC"] .sname');
      const k = page.locator('.dvel[data-param="Filter Freq"] .dvknob');
      await k.evaluate(e => e.scrollIntoView({ block: 'center' }));
      const b = await k.boundingBox();
      await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2);
      await page.mouse.down();
      await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2 - 20, { steps: 5 });
      await page.waitForTimeout(400);
      await page.mouse.up();
    }
    await hint();
    await page.waitForTimeout(700);   // nothing replaces it afterwards
    out.status = await status();
    out.faded = await page.evaluate(() => document.querySelector('#status').classList.contains('hide'));
    // The message of the op is what the line has room for: its width up to the first "; "
    out.cut = await page.evaluate(() => {
      const m = document.querySelector('#status .msg'), r = document.createRange(), i = m.textContent.indexOf('; ');
      r.setStart(m.firstChild, 0);
      r.setEnd(m.firstChild, i < 0 ? m.textContent.length : i);
      return r.getBoundingClientRect().right > m.getBoundingClientRect().right + 1;
    });
    out.said = await page.evaluate(() => window.__said);
    if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-new-node-message-${step}-${width < 600 ? 'phone' : 'desktop'}.png`) });

    if (step === 'knob') {   // the reason goes once the knob works, also with the hint behind it
      await page.selectOption('.dvel[data-param="Filter Type"] select', 'lowpass');
      await page.waitForFunction(() => !(document.querySelector('#status .msg')?.textContent || '').includes('needs'));
      out.later = await status();
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

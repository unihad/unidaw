// Decisions in the Flow UI (decisions_flow in run_tests.py). Opens the UI of
// a running unidaw instance in headless Chromium (playwright, NODE_PATH) with
// the test project "decisions" open and the agent (stub) started: the
// Decisions panel from the View menu, a new one with Enter, a double one
// refused, Edit… (prompt), Delete with Undo; a second window follows without
// a click; the chat message says which decisions went along; a reload; then
// the phone size.
//   node tests/decisions_check.js --port <port> [--shot <dir>]
// Output: one JSON line, see the checks in decisions_flow
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shot = arg('shot');
const OPS = ['setDecision', 'deleteDecision'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const list = page => page.evaluate(() => [...document.querySelectorAll('#decList > li')].map(li => li.dataset.decision + ' ' + li.querySelector('.dtext').textContent));
  const waitList = (page, want) => page.waitForFunction(w => JSON.stringify([...document.querySelectorAll('#decList > li')]
    .map(li => li.dataset.decision + ' ' + li.querySelector('.dtext').textContent)) === w, JSON.stringify(want), { timeout: 10000 });
  const openPanel = async page => {
    if (await page.isVisible('#decNew')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="decisions"]');
    await page.waitForSelector('#decNew', { state: 'visible', timeout: 10000 });
  };
  const open = async (viewport, tag, extra = {}) => {
    const page = await (await browser.newContext({ viewport, ...extra })).newPage();
    page.on('pageerror', e => out.errors.push(tag + String(e)));
    await page.goto(url);
    await page.waitForFunction(() => lastState && lastState.ok && tree, null, { timeout: 30000 });
    return page;
  };

  try {
    const page = await open({ width: 1366, height: 768 }, '');
    const second = await open({ width: 1366, height: 768 }, 'second: ');
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const body = JSON.parse(rq.postData() || '{}');
      if (OPS.includes(body.op)) sent.push(body.op);
    });
    page.on('dialog', d => d.accept('Keys stay dry'));

    await openPanel(page);
    await openPanel(second);
    out.start = await list(page);

    await page.fill('#decNew', 'The tempo stays at 100 BPM');
    await page.press('#decNew', 'Enter');
    const d1 = 'd1 Keys stay dry: no reverb, no delay', d2 = 'd2 No sidechain on the bass', d3 = 'd3 The tempo stays at 100 BPM';
    await waitList(page, [d1, d2, d3]);
    out.newEmpty = await page.inputValue('#decNew') === '';
    out.info = await page.textContent('#decInfo');
    await waitList(second, [d1, d2, d3]);
    out.second = true;

    // The same again: refused with the reason, the text stays in the field
    await page.fill('#decNew', 'no sidechain on the bass');
    await page.click('#decAddBtn');
    await page.waitForFunction(() => $('#status').textContent.includes('already decided'), null, { timeout: 5000 });
    out.double = { status: await page.textContent('#status'), text: await page.inputValue('#decNew') };
    await page.fill('#decNew', '');

    await page.click('[data-decision="d1"] [data-act="edit"]');
    await waitList(page, ['d1 Keys stay dry', d2, d3]);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-decisions-desktop.png') });

    await page.click('[data-decision="d2"] [data-act="delete"]');
    await waitList(page, ['d1 Keys stay dry', d3]);
    await page.click('#status .toastbtn', { timeout: 5000 });
    out.final = ['d1 Keys stay dry', d3, 'd4 No sidechain on the bass'];
    await waitList(page, out.final);
    await waitList(second, out.final);
    out.ops = sent.slice();

    // A message to the agent says what went along, its question stands out
    await page.click('.docktab[data-tab="agent"]');
    await page.fill('#agentInput', 'Put a reverb on Keys');
    await page.press('#agentInput', 'Enter');
    const ask = await page.waitForSelector('#agentLog .amsg.ask', { timeout: 15000 });
    out.ask = await ask.textContent();
    out.notes = await page.$$eval('#agentLog .anotes', els => els[els.length - 1].textContent);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-decisions-chat-desktop.png') });

    await page.reload();
    await page.waitForFunction(() => lastState && lastState.ok && tree, null, { timeout: 30000 });
    await waitList(page, out.final);
    out.reloaded = true;

    const phone = await open({ width: 390, height: 844 }, 'phone: ', { isMobile: true, hasTouch: true });
    await phone.waitForTimeout(500);
    await phone.evaluate(() => { if (!inLayout('decisions')) addComponent('decisions'); showComponent('decisions'); });
    await phone.waitForSelector('#decNew', { state: 'visible', timeout: 10000 });
    await waitList(phone, out.final);
    out.phone = await phone.evaluate(() => ({
      inside: [...document.querySelectorAll('#decNew, #decAddBtn, #decList button')].every(el => {
        el.scrollIntoView({ block: 'center' });
        const r = el.getBoundingClientRect();
        return r.width > 0 && r.left >= 0 && r.right <= innerWidth;
      }),
      scrollX: document.documentElement.scrollWidth > innerWidth }));
    if (shot) await phone.screenshot({ path: path.join(shot, 'agent-daw-decisions-phone.png') });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

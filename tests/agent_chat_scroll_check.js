// Scrolling of the Agent chat in the Flow UI (agent_chat_scroll_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) whose agent CLI (stub: it answers
// "stub: <text>", "sleep" after 1.5 s) already runs:
// - long answers: the log is at its end after each one
// - scrolled up while an answer comes in: the place stays, "↓ New" shows,
//   a click on it goes to the end
// - ↑ Prev / ↓ Next and Alt+↑ / Alt+↓: the own messages in turn at the top
//   of the log, after the last one the end; locked where nothing is left
// - phone size: the history opens at its end, ↑ Prev inside the window
//   node tests/agent_chat_scroll_check.js --port <port> --long <msg> [--shots <dir>]
// Output: one JSON line {ends, kept, newShown, newEnd, prev, next, keys, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const long = arg('long');

// What the log shows: at its end, scrollTop, index of the own message at
// its top (-1: none within 8 px), the buttons
const look = () => {
  const log = document.querySelector('#agentLog');
  const users = [...log.querySelectorAll(':scope > .amsg.user')];
  const top = log.getBoundingClientRect().top;
  return {
    end: log.scrollTop + log.clientHeight >= log.scrollHeight - 8,
    scrollTop: Math.round(log.scrollTop),
    atTop: users.findIndex(u => Math.abs(u.getBoundingClientRect().top - top) < 8),
    jumped: users.findIndex(u => u.classList.contains('jumped')),
    users: users.length,
    newShown: !document.querySelector('#agentNewBtn')?.hidden,
    prev: !document.querySelector('#agentPrevBtn')?.disabled,
    next: !document.querySelector('#agentNextBtn')?.disabled,
  };
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], ends: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.ok, null, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    const idle = () => page.waitForFunction(() => agentState && !agentState.agent.busy && !document.querySelector('#agentLog .wait'), null, { timeout: 15000 });
    const send = async (text) => {
      const n = await page.$$eval('#agentLog > .amsg:not(.user)', els => els.length);
      await page.fill('#agentInput', text);
      await page.press('#agentInput', 'Enter');
      await page.waitForFunction(k => document.querySelectorAll('#agentLog > .amsg:not(.user)').length > k, n, { timeout: 15000 });
      await idle();
      await page.waitForTimeout(300);
    };

    // Three long answers: each time the log follows to its end
    for (let i = 1; i <= 3; i++) {
      await send(long.replace('#', String(i)));
      out.ends.push((await page.evaluate(look)).end);
    }

    // Scrolled up while an answer comes in: the place stays, ↓ New shows
    await page.fill('#agentInput', 'sleep');
    await page.press('#agentInput', 'Enter');
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog > .amsg.user')].some(u => u.textContent === 'sleep'), null, { timeout: 5000 });
    const box = await (await page.$('#agentLog')).boundingBox();
    await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
    await page.mouse.wheel(0, -600);
    await page.waitForTimeout(400);
    const before = (await page.evaluate(look)).scrollTop;
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog > .amsg')].some(e => e.textContent === 'stub: sleep'), null, { timeout: 10000 });
    await idle();
    await page.waitForTimeout(300);
    const after = await page.evaluate(look);
    out.kept = { before, after: after.scrollTop, end: after.end };
    out.newShown = after.newShown;
    if (shots) await page.screenshot({ path: path.join(shots, 'agent-daw-agent-chat-new-desktop.png') });
    await page.click('#agentNewBtn');
    await page.waitForTimeout(200);
    const n = await page.evaluate(look);
    out.newEnd = { end: n.end, newShown: n.newShown, next: n.next, prev: n.prev };

    // ↑ Prev until locked, then ↓ Next until locked: which own message is at the top
    out.prev = [];
    for (let i = 0; i < 8 && (await page.evaluate(look)).prev; i++) {
      await page.click('#agentPrevBtn');
      await page.waitForTimeout(150);
      const l = await page.evaluate(look);
      out.prev.push([l.atTop, l.jumped]);
      if (i === 0 && shots) await page.screenshot({ path: path.join(shots, 'agent-daw-agent-chat-prev-desktop.png') });
    }
    out.prevLocked = !(await page.evaluate(look)).prev;
    out.next = [];
    for (let i = 0; i < 8 && (await page.evaluate(look)).next; i++) {
      await page.click('#agentNextBtn');
      await page.waitForTimeout(150);
      const l = await page.evaluate(look);
      out.next.push(l.end ? 'end' : l.atTop);
    }
    out.nextLocked = !(await page.evaluate(look)).next;

    // The keys in the message field: Alt+↑ twice, Alt+↓ once, the focus stays
    await page.focus('#agentInput');
    out.keys = [];
    for (const k of ['Alt+ArrowUp', 'Alt+ArrowUp', 'Alt+ArrowDown']) {
      await page.keyboard.press(k);
      await page.waitForTimeout(150);
      const l = await page.evaluate(look);
      out.keys.push(l.end ? 'end' : l.atTop);
    }
    out.keysFocus = await page.evaluate(() => document.activeElement && document.activeElement.id);

    // Phone size: the history at its end, ↑ Prev inside the window and working
    const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
    phone.on('pageerror', e => out.errors.push(String(e)));
    await phone.goto(`http://127.0.0.1:${port}/ui`);
    await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await phone.waitForTimeout(800);
    const tab = await phone.$('.docktab[data-tab="agent"]');
    if (tab && await tab.isVisible()) await tab.click();
    await phone.waitForFunction(() => document.querySelectorAll('#agentLog > .amsg.user').length >= 4, null, { timeout: 10000 });
    await phone.waitForTimeout(500);
    const p = { start: await phone.evaluate(look) };
    const btn = await phone.$('#agentPrevBtn');
    const bb = btn && await btn.boundingBox();
    p.prevInside = !!bb && bb.x >= 0 && bb.y >= 0 && bb.x + bb.width <= 390 && bb.y + bb.height <= 844;
    if (bb) {
      await btn.click();
      await phone.waitForTimeout(200);
      p.afterPrev = await phone.evaluate(look);
    }
    if (shots) await phone.screenshot({ path: path.join(shots, 'agent-daw-agent-chat-phone.png') });
    out.phone = { startEnd: p.start.end, prevInside: p.prevInside, afterPrevTop: p.afterPrev ? p.afterPrev.atTop : null,
                  scrollX: await phone.evaluate(() => document.documentElement.scrollWidth > window.innerWidth) };
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

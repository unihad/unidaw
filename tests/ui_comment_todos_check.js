// Comments to the agent as todos (ui_comment_todos_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the stub "claude" in PATH, the test project
// ui-comment-todos open and one comment not sent yet: Comment, then "Send to
// agent" in the list — the Agent tab opens, the chat shows the message, the
// writeUiTodo call with ✓ and a line "Todo written: …"; the comment shows
// "sent" and its todo file; Settings has the section Agent with the todo
// folder. Then the same list at phone size.
//   node tests/ui_comment_todos_check.js --port <port> [--shot <dir>]
// Output: one JSON line {agentShown, user, context, tools, todoLines, sent,
//   settings, phone, errors}
const path = require('path');
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

async function commentMode (page) {
  if (await page.isVisible('#commentBtn')) await page.click('#commentBtn');
  else {
    await page.click('#moreBtn');
    await page.click('#moreMenu button[data-for="commentBtn"]');
  }
  await page.waitForSelector('#commentPanel:not(.hide)', { timeout: 5000 });
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForFunction(() => tree, null, { timeout: 30000 });
    await page.waitForTimeout(800);

    await commentMode(page);
    await page.click('#cmtSendBtn');
    await page.waitForFunction(() => document.querySelectorAll('#agentLog .amsg.todo').length > 0, null, { timeout: 20000 });
    await page.waitForFunction(() => { const s = [...document.querySelectorAll('#commentList .cmtitem')].pop()?.querySelector('.cmtsent'); return s && /todo: /.test(s.textContent); }, null, { timeout: 8000 });
    await page.waitForTimeout(300);
    out.agentShown = await page.evaluate(() => shown('agent'));
    const user = (await page.$$('#agentLog .amsg.user')).pop();
    out.user = user ? await user.evaluate(e => e.firstChild.textContent) : '';
    out.context = user ? await user.$eval('.actx', e => e.textContent).catch(() => '') : '';
    out.tools = await page.$$eval('#agentLog .amsg.tool', els => els.map(e => e.textContent));
    out.todoLines = await page.$$eval('#agentLog .amsg.todo', els => els.map(e => ({ text: e.textContent, title: e.title })));
    out.sent = await page.$$eval('#commentList .cmtitem', els => els.map(e => (e.querySelector('.cmtsent') || {}).textContent || ''));
    await page.evaluate(() => { const l = $('#agentLog'); l.scrollTop = l.scrollHeight; });   // the new answer, for the picture
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-ui-comment-todos-desktop.png') });

    // Settings: the section Agent with the todo folder
    await page.keyboard.press('Escape');
    await page.click('#audioBtn');
    await page.waitForSelector('#todoFolder', { timeout: 8000 });
    await page.click('#swatchPop .setnav button[data-sec="setAgent"]');
    await page.waitForTimeout(300);
    out.settings = await page.evaluate(() => ({
      value: $('#todoFolder').value, placeholder: $('#todoFolder').placeholder,
      status: ($('#todoRows .setval') || {}).textContent || '',
      visible: (() => { const p = $('#swatchPop').getBoundingClientRect(), s = $('#setAgent').getBoundingClientRect(); return s.top >= p.top && s.top < p.bottom - 20; })(),
    }));
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-ui-comment-todos-settings.png') });
    await page.evaluate(() => closeSwatches());

    // Phone: the list with Send to agent inside the window
    const ph = await browser.newPage({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    ph.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await ph.goto(`http://127.0.0.1:${port}/ui`);
    await ph.waitForSelector('#commentBtn', { state: 'attached', timeout: 30000 });
    await ph.waitForFunction(() => tree, null, { timeout: 30000 });
    await ph.waitForTimeout(800);
    await commentMode(ph);
    await ph.waitForTimeout(400);
    out.phone = await ph.evaluate(() => {
      const r = $('#commentPanel').getBoundingClientRect(), b = $('#cmtSendBtn').getBoundingClientRect();
      return { inside: r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight,
               button: b.width > 0 && b.left >= r.left && b.right <= r.right,
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await ph.screenshot({ path: path.join(shot, 'agent-daw-ui-comment-todos-phone.png') });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

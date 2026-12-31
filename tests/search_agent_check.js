// The search asks the agent (search_agent_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the stub "claude" in PATH and the test project search-agent open:
// a request in words makes "Ask the agent" the first hit, Enter sends it, the
// answer and the change show in the search, Keys is marked, "Undo this step"
// takes it back; a query with hits keeps the agent last; "Open in chat"
// shows the step with its context in the Agent tab; a search opened from a
// component passes the component and the scope as context; the UI behind the
// search shows a change while the agent still works and the focus stays in
// the search field (follow).
// Enter right after the last letter (early): the hit runs when it is there,
// nothing goes to the agent, also without a hit, after more typing or Esc.
//   node tests/search_agent_check.js --port <port> [--shot <png>] [--phone-shot <png>]
// Output: one JSON line {firstKind, firstText, log, marked, undoEnabled, undoText,
//   early, follow, withHitsKinds, chatUser, chatContext, componentAnswer, phoneFits, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const phoneShot = arg('phone-shot');

const settled = (page) => page.waitForFunction(() => !/searching/.test(document.querySelector('#paletteFoot').textContent), null, { timeout: 60000 });   // the first search of a fresh instance scans the plugins
const kinds = (page) => page.$$eval('#paletteList .phit', els => els.map(e => e.dataset.kind));
const logText = (page) => page.$$eval('#paletteAgentLog .amsg', els => els.map(e => e.textContent));
const waitDone = (page) => page.waitForFunction(() => /^Done/.test(document.querySelector('#paletteFoot').textContent), null, { timeout: 20000 });

// Esc closes the search (the hide animation keeps it open a moment)
async function close (page) {
  for (let i = 0; i < 3 && await page.$eval('#paletteDlg', d => d.open); i++) {
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 2000 }).catch(() => {});
  }
  await page.waitForTimeout(400);
}

async function ask (page, text) {
  // Ctrl+K opens the search (and closes an open one)
  if (!await page.$eval('#paletteDlg', d => d.open)) await page.keyboard.press('Control+k');
  await page.waitForSelector('#paletteInput', { state: 'visible' });
  await page.fill('#paletteInput', text);
  await settled(page);
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForTimeout(800);

    // Enter before the hits, with the reply of the search held back
    const sent = [];
    page.on('request', q => { const b = q.postData() || ''; if (/"op":\s*"agentSend"/.test(b)) sent.push(b); });
    let hold = 700;
    await page.route('**/command', async route => {
      if (/"op":\s*"search"/.test(route.request().postData() || '')) await new Promise(done => setTimeout(done, hold));
      await route.continue().catch(() => {});
    });
    const early = async (text, wait) => {
      if (!await page.$eval('#paletteDlg', d => d.open)) await page.keyboard.press('Control+k');
      await page.waitForSelector('#paletteInput', { state: 'visible' });
      await page.fill('#paletteInput', text);
      await page.waitForTimeout(wait);
      const before = { kinds: await kinds(page), searching: /^searching/.test(await page.$eval('#paletteFoot', e => e.textContent)) };
      await page.press('#paletteInput', 'Enter');
      return before;
    };
    const closed = () => page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 20000 }).then(() => true, () => false);
    const track = () => page.evaluate(() => { const t = chosenTrack(); return t ? t.name : null; });
    out.early = {};
    for (const [name, wait] of [['Keys', 0], ['Bass', 300]]) {
      const before = await early(name.toLowerCase(), wait);
      out.early[name] = { ...before, closed: await closed(), track: await track() };
      await page.waitForTimeout(400);
    }
    // No hit: nothing runs, the agent is offered and waits for another Enter
    await early('make it quieter please', 0);
    await settled(page);
    await page.waitForTimeout(300);
    out.early.none = { kinds: await kinds(page), listHidden: await page.$eval('#paletteList', e => e.hidden) };
    // Typing on forgets the Enter; so does Esc
    await early('keys', 0);
    await page.fill('#paletteInput', 'bass');
    await settled(page);
    await page.waitForTimeout(300);
    out.early.typedOn = await page.$eval('#paletteDlg', d => d.open);
    await early('keys', 0);
    await page.keyboard.press('Escape');
    await page.waitForTimeout(1500);
    out.early.afterEsc = { open: await page.$eval('#paletteDlg', d => d.open), track: await track() };
    out.early.sent = sent.length;
    hold = 0;

    // Nothing else matches: the agent is the first hit, Enter sends it
    await ask(page, 'Make Keys quieter');
    out.firstKind = (await kinds(page))[0];
    out.firstText = await page.$eval('#paletteList .phit', e => e.textContent);
    await page.press('#paletteInput', 'Enter');
    await waitDone(page);
    await page.waitForTimeout(600);
    out.log = await logText(page);
    out.marked = await page.$$eval('.agentHi', els => els.map(e => e.className.split(' ')[0] + ':' + (e.dataset.name || '')));
    out.undoEnabled = await page.$eval('#paletteUndoBtn', e => !e.hidden && !e.disabled);
    out.listHidden = await page.$eval('#paletteList', e => e.hidden);
    if (shot) await page.screenshot({ path: shot });
    await page.click('#paletteUndoBtn');
    await page.waitForFunction(() => document.querySelector('#paletteUndoBtn').textContent === 'Undone', null, { timeout: 5000 });
    out.undoText = 'Undone';

    // Esc goes back to the hits; a query with hits keeps the agent last
    await page.keyboard.press('Escape');
    await page.fill('#paletteInput', 'keys');
    await settled(page);
    out.withHitsKinds = await kinds(page);
    await close(page);

    // Ask again, then "Open in chat": the Agent tab shows the step with its context
    await ask(page, 'Make Keys quieter');
    await page.press('#paletteInput', 'Enter');
    await waitDone(page);
    await page.click('#paletteChatBtn');
    await page.waitForFunction(() => [...document.querySelectorAll('#agentLog .amsg.user')].some(e => e.querySelector('.actx')), null, { timeout: 8000 });
    const last = (await page.$$('#agentLog .amsg.user')).pop();
    out.chatUser = await last.evaluate(e => e.firstChild.textContent);
    out.chatContext = await last.$eval('.actx', e => e.textContent);
    // the search closes (after its hide animation)
    out.chatOpen = await page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 3000 })
      .then(() => true, () => false);

    // A search opened from a component: component and scope go along (Ctrl+Enter asks at once)
    await page.evaluate(() => openPalette('plugin', { title: 'Routing' }));
    await page.waitForSelector('#paletteInput', { state: 'visible' });
    await page.fill('#paletteInput', 'Make Bass quieter');
    await page.keyboard.press('Control+Enter');
    await waitDone(page);
    out.componentAnswer = (await logText(page)).find(t => t.startsWith('Made Bass')) || '';
    await close(page);

    // While the agent still works, the UI behind the search shows its change
    // with the focus in the search field: the agent pans Keys, then waits 3 s
    // before its next call — in that gap the rendered song has the version of
    // the backend (before, only the end of the turn redrew)
    await ask(page, JSON.stringify([{ op: 'trackMix', params: { track: 'Keys', pan: 0.3 } }, { op: 'position', params: {}, wait: 3 }]));
    await page.press('#paletteInput', 'Enter');
    await page.waitForFunction(() => [...document.querySelectorAll('#paletteAgentLog .amsg')].some(e => /^▸ trackMix.*✓$/.test(e.textContent)), null, { timeout: 8000 });
    await page.waitForTimeout(1200);
    out.follow = await page.evaluate(async () => {
      const r = await api('position', {}, false);
      return { focus: document.activeElement && document.activeElement.id, current: tree.version === r.version,
               working: !/^Done/.test(document.querySelector('#paletteFoot').textContent) };
    });
    await waitDone(page);
    await close(page);

    if (phoneShot) {
      const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
      phone.on('pageerror', e => out.errors.push(String(e)));
      await phone.goto(`http://127.0.0.1:${port}/ui`);
      // the top bar folds its buttons into ⋯ at this width: wait for the song instead
      await phone.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
      await phone.waitForTimeout(800);
      await ask(phone, 'Make Keys quieter');
      await phone.press('#paletteInput', 'Enter');
      await waitDone(phone);
      out.phoneFits = await phone.evaluate(() => document.querySelector('#paletteAgentBar').getBoundingClientRect().right <= innerWidth);
      await phone.screenshot({ path: phoneShot });
      await close(phone);
      // Enter that waits for the hits, at both sizes (<shot>-waiting.png)
      for (const [p, path] of [[page, shot], [phone, phoneShot]]) {
        if (!path) continue;
        await p.unroute('**/command');
        await p.route('**/command', async route => {
          if (/"op":\s*"search"/.test(route.request().postData() || '')) await new Promise(done => setTimeout(done, 3000));
          await route.continue().catch(() => {});
        });
        await p.keyboard.press('Control+k');
        await p.waitForTimeout(500);
        await p.fill('#paletteInput', 'keys');
        await p.press('#paletteInput', 'Enter');
        await p.waitForTimeout(300);
        await p.screenshot({ path: path.replace(/\.png$/, '-waiting.png') });
        await close(p);
      }
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

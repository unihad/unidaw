// Comments on the UI in the Flow UI (ui_comments_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "ui-comments" open: Comment in the top bar,
// a click in the timeline asks for a comment instead of using the timeline,
// Enter saves it with a mark at the spot; a second one in Routing; Edit and
// Delete in the list, Undo in the status line; after a reload the mark sits
// on the same spot; a click in the list shows a hidden panel; Esc leaves the
// mode and the timeline works again. A comment made, changed and deleted
// outside this window shows by itself, a text being edited stays. Then a phone-size page: Comment (in ⋯
// when the bar is full) opens the list inside the window.
//   node tests/ui_comments_check.js --port <port> [--shot <dir>]
// Output: one JSON line with the measurements and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'listUiComments', 'liveAnalyzer', 'clipPeaks', 'listViews'];
  const track = (page, sent) => page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    let body = {};
    try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
    if (!POLL.includes(body.op)) sent.push(body.op);
  });
  const marks = page => page.evaluate(() => [...document.querySelectorAll('#cmtMarks .cmtmark')].map(m => {
    const r = m.getBoundingClientRect();
    return { id: +m.dataset.id, component: m.dataset.component, text: m.textContent, x: r.left + r.width / 2, y: r.top + r.height / 2 };
  }));
  const list = page => page.evaluate(() => [...document.querySelectorAll('#commentList .cmtitem')].map(it =>
    ({ id: +it.dataset.id, num: it.querySelector('.cmtnum').textContent, where: it.querySelector('.cmtwhere').textContent,
       text: (it.querySelector('.cmttext') || {}).textContent })));
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    track(page, sent);
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(600);
    out.buttonShown = await page.isVisible('#commentBtn');

    // Comment mode on: button lights, list opens, empty
    await page.click('#commentBtn');
    out.modeOn = await page.evaluate(() => document.body.classList.contains('commenting') && $('#commentBtn').classList.contains('on')
      && !$('#commentPanel').classList.contains('hide'));
    out.emptyText = await page.textContent('#commentList');

    // A click on a clip in the timeline: asks for a comment, selects nothing
    const clip = await page.$('.clip[data-name="Chords"]');
    const cb = await clip.boundingBox();
    const lp = await page.$eval('#linearPane', el => { const r = el.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height }; });
    const p1 = { x: Math.round(cb.x + cb.width / 2), y: Math.round(cb.y + cb.height / 2) };
    out.clipBefore = await page.evaluate(() => selectedClip ?? null);
    let k = sent.length;
    await page.mouse.click(p1.x, p1.y);
    await page.waitForSelector('#cmtAsk textarea', { timeout: 5000 });
    out.askTitle = await page.textContent('#cmtAsk .cmtwhere');
    out.clipAfter = await page.evaluate(() => selectedClip ?? null);
    await page.fill('#cmtAsk textarea', 'A zoom is missing here');
    await page.keyboard.press('Enter');
    await page.waitForSelector('#cmtMarks .cmtmark[data-id="1"]', { timeout: 5000 });
    out.firstOps = sent.slice(k);
    out.expectX = (p1.x - lp.x) / lp.w;
    out.expectY = (p1.y - lp.y) / lp.h;
    const m1 = (await marks(page)).find(m => m.id === 1);
    out.firstMark = m1;
    out.firstOffset = m1 ? Math.hypot(m1.x - p1.x, m1.y - p1.y) : null;
    out.frames = await page.evaluate(() => [...document.querySelectorAll('#cmtMarks .cmtframe')].map(f => f.dataset.component));
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-ui-comments-desktop.png') });

    // Second comment in Routing (the area below the timeline)
    const ps = await page.$eval('#processStrip', el => { const r = el.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height }; });
    await page.mouse.click(Math.round(ps.x + ps.w * 0.7), Math.round(ps.y + ps.h * 0.5));
    await page.waitForSelector('#cmtAsk textarea', { timeout: 5000 });
    await page.fill('#cmtAsk textarea', 'Show the chain as a list');
    await page.click('#cmtAsk button.primary');
    await page.waitForSelector('#cmtMarks .cmtmark[data-id="2"]', { timeout: 5000 });
    out.afterTwo = await list(page);
    out.framesTwo = await page.evaluate(() => [...document.querySelectorAll('#cmtMarks .cmtframe')].map(f => f.dataset.component).sort());

    // Edit comment 1 in the list
    await page.click('#commentList .cmtitem[data-id="1"] .cmtedit');
    await page.fill('#commentList .cmtitem[data-id="1"] textarea', 'A vertical zoom is missing here');
    await page.click('#commentList .cmtitem[data-id="1"] .cmtsave');
    await page.waitForFunction(() => /vertical/.test(document.querySelector('#commentList .cmtitem[data-id="1"] .cmttext')?.textContent || ''), null, { timeout: 5000 });

    // Delete comment 2, Undo in the status line brings it back (as 3)
    k = sent.length;
    await page.click('#commentList .cmtitem[data-id="2"] .cmtdel');
    await page.waitForFunction(() => !document.querySelector('#cmtMarks .cmtmark[data-id="2"]'), null, { timeout: 5000 });
    out.afterDelete = (await list(page)).length;
    out.deleteStatus = await page.textContent('#status .msg');
    await page.click('#status .toastbtn', { timeout: 5000 });
    await page.waitForSelector('#cmtMarks .cmtmark[data-id="3"]', { timeout: 5000 });
    out.deleteOps = sent.slice(k);
    out.afterUndo = await list(page);

    // Reload: comments and their spots stay
    await page.reload();
    await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(600);
    out.marksBeforeMode = (await marks(page)).length;
    await page.click('#commentBtn');
    await page.waitForSelector('#cmtMarks .cmtmark[data-id="1"]', { timeout: 5000 });
    const m1b = (await marks(page)).find(m => m.id === 1);
    out.reloadOffset = m1b && m1 ? Math.hypot(m1b.x - m1.x, m1b.y - m1.y) : null;
    out.afterReload = await list(page);

    // A hidden panel: switch the area below the timeline to the MIDI editor, a click on
    // comment 3 (Routing) in the list shows Routing again and flashes its frame
    await page.evaluate(() => showComponent('notes'));
    await page.waitForTimeout(400);
    out.hiddenWhere = await page.textContent('#commentList .cmtitem[data-id="3"] .cmtwhere');
    await page.click('#commentList .cmtitem[data-id="3"] .cmttext');
    await page.waitForSelector('#cmtMarks .cmtframe[data-component="routing"].flash', { timeout: 5000 });
    out.routingShown = await page.evaluate(() => shown('routing'));

    // Esc leaves the mode: marks gone, a click on the clip selects it again
    await page.keyboard.press('Escape');
    out.modeOff = await page.evaluate(() => !document.body.classList.contains('commenting') && !document.querySelector('#cmtMarks .cmtmark')
      && $('#commentPanel').classList.contains('hide'));
    await page.click('.clip[data-name="Chords"]');
    await page.waitForTimeout(300);
    out.clipAfterMode = await page.evaluate(() => selectedClip ?? null);

    // Another window (here: a command of its own) makes, changes and deletes a
    // comment: the open list and the marks follow without a reload
    const other = (op, params) => page.evaluate(async ([op, params]) => (await fetch('/command', { method: 'POST',
      headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op, ...params }) })).json(), [op, params]);
    const textOf = id => page.evaluate(id => document.querySelector('#commentList .cmtitem[data-id="' + id + '"] .cmttext')?.textContent ?? null, id);
    const until = (fn, a) => page.waitForFunction(fn, a, { timeout: 5000 }).then(() => true, () => false);
    await page.click('#commentBtn');
    const made = await other('setUiComment', { component: 'timeline', x: 0.5, y: 0.5, text: 'From another window' });
    const oid = made.comment.id;
    out.otherNew = await until(id => document.querySelector('#commentList .cmtitem[data-id="' + id + '"]')
      && document.querySelector('#cmtMarks .cmtmark[data-id="' + id + '"]'), oid);
    out.otherNewText = await textOf(oid);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-ui-comments-other-window.png') });
    // while comment 1 is edited here
    await page.click('#commentList .cmtitem[data-id="1"] .cmtedit');
    await page.fill('#commentList .cmtitem[data-id="1"] textarea', 'half typed');
    await other('setUiComment', { id: oid, text: 'Changed elsewhere' });
    out.otherChanged = await until(id => document.querySelector('#commentList .cmtitem[data-id="' + id + '"] .cmttext')?.textContent === 'Changed elsewhere', oid);
    await page.keyboard.type(' on');
    out.otherEditing = await page.evaluate(() => document.querySelector('#commentList .cmtitem[data-id="1"] textarea')?.value ?? null);
    await other('deleteUiComment', { id: oid });
    out.otherGone = await until(id => !document.querySelector('#commentList .cmtitem[data-id="' + id + '"]')
      && !document.querySelector('#cmtMarks .cmtmark[data-id="' + id + '"]'), oid);
    await page.keyboard.press('Escape');
    out.editCancelled = await textOf(1);
    await page.keyboard.press('Escape');

    // Phone: Comment reachable (⋯ when the bar is full), list inside the window
    const ph = await browser.newPage({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    ph.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await ph.goto(`http://127.0.0.1:${port}/ui`);
    await ph.waitForSelector('#commentBtn', { state: 'attached', timeout: 30000 });
    await ph.waitForFunction(() => tree, null, { timeout: 30000 });
    await ph.waitForTimeout(800);
    if (await ph.isVisible('#commentBtn')) await ph.click('#commentBtn');
    else {
      await ph.click('#moreBtn');
      await ph.click('#moreMenu button[data-for="commentBtn"]');
    }
    await ph.waitForSelector('#commentPanel:not(.hide)', { timeout: 5000 });
    await ph.waitForTimeout(400);
    out.phone = await ph.evaluate(() => {
      const r = $('#commentPanel').getBoundingClientRect();
      return { inside: r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight,
               items: document.querySelectorAll('#commentList .cmtitem').length,
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await ph.screenshot({ path: path.join(shot, 'agent-daw-ui-comments-phone.png') });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

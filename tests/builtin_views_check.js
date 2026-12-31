// Built-in device views in the Flow UI (builtin_views_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with a project open. With --all every module of the project
// opens its card: the view stands in it, nothing sticks out or is cut off
// (screenshot per device with --shot). Without it the test project
// "built-in-views": the view first, Cutoff, All parameters, Edit, Done,
// My view / Built-in, Edit of the built-in one over the own one with Undo,
// Delete view.
//   node tests/builtin_views_check.js --port <port> [--all] [--width w --height h] [--shot <dir>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');
const phone = width < 600;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: phone ? 2 : 1 });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (/^(set|delete)/.test(body.op)) sent.push(body.op);
    });
    const since = async (fn) => { const k = sent.length; await fn(); await page.waitForTimeout(500); return [...new Set(sent.slice(k))]; };
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof lastState === 'object' && lastState && lastState.routing);
    await page.waitForTimeout(500);

    if (args.includes('--all')) {
      out.cards = {};
      const mods = await page.evaluate(async () => (await api('routing', {}, false)).plugins.map(p => ({ id: p.id, name: p.name })));
      await page.evaluate(() => showComponent('routing'));
      for (const m of mods) {
        await page.evaluate(id => toggleParams(id), m.id);
        await page.waitForSelector(`.onecard[data-card="${m.id}"]`);
        await page.waitForTimeout(80);
        out.cards[m.name] = await page.evaluate(() => {
          const card = document.querySelector('.onecard'), grid = card.querySelector('.dvgrid');
          if (!grid) return { view: false, samples: !!card.querySelector('.samplerbox'), build: !!card.querySelector('#dvBuild') };
          const g = grid.getBoundingClientRect(), cut = [];
          for (const b of grid.querySelectorAll('.dvel')) {
            const r = b.getBoundingClientRect();
            if (r.left < g.left - 1 || r.right > g.right + 1) cut.push('out: ' + b.textContent);
            for (const t of b.querySelectorAll('.dvname, output.dvval')) if (t.scrollWidth > t.clientWidth + 1) cut.push(t.textContent);
            for (const t of b.querySelectorAll('input.dvval')) if (t.scrollWidth > t.clientWidth + 1) cut.push('value ' + t.value);
          }
          return { view: true, count: grid.querySelectorAll('.dvel').length, missing: grid.querySelectorAll('.missing').length, cut,
                   wide: grid.scrollWidth > grid.clientWidth + 1, inside: g.right <= innerWidth + 0.5 && g.left >= 0,
                   on: card.querySelector('.dvbar .on').id };
        });
        if (shot) {
          // the whole card, also what scrolls
          await page.evaluate(() => { const c = document.querySelector('.onecard').cloneNode(true); c.id = 'shotCard';
            c.style.cssText = 'position:fixed;left:0;top:0;width:100vw;height:auto;max-height:none;z-index:9999;overflow:visible;background:var(--panel-2);box-sizing:border-box';
            c.querySelector('.cardbody').style.cssText = 'overflow:visible;max-height:none;flex:none';
            const from = document.querySelector('.onecard').querySelectorAll('select, input'), to = c.querySelectorAll('select, input');
            from.forEach((e, i) => { to[i].value = e.value; });
            document.body.appendChild(c); });
          const h = await page.evaluate(() => Math.ceil(document.querySelector('#shotCard').getBoundingClientRect().height));
          await page.setViewportSize({ width, height: Math.max(200, h) });
          await page.screenshot({ path: path.join(shot, `agent-daw-builtin-view-${m.name.toLowerCase().replace(/[^a-z0-9]+/g, '-')}-${phone ? 'phone' : 'desktop'}.png`) });
          await page.evaluate(() => document.querySelector('#shotCard').remove());
          await page.setViewportSize({ width, height });
        }
        await page.evaluate(id => toggleParams(id), m.id);
      }
    } else {
      const tabs = () => page.evaluate(() => [...document.querySelectorAll('.dvbar .rmodes button')].map(b => b.id + (b.classList.contains('on') ? '*' : '')));
      const count = () => page.evaluate(() => document.querySelectorAll('.dvgrid:not(.edit) .dvel').length);
      const status = () => page.evaluate(() => document.querySelector('#status .msg').textContent);
      if (!await page.isVisible('.slot[data-name="Rung"] .sname')) await page.click('.docktab[data-tab="routing"]');
      out.opened = await since(async () => { await page.click('.slot[data-name="Rung"] .sname'); await page.waitForSelector('.dvgrid'); });
      out.tabs = await tabs();
      out.count = await count();
      out.first = await page.evaluate(() => [...document.querySelectorAll('.dvel')].slice(0, 3).map(e => e.dataset.param || e.textContent));
      out.list = await page.evaluate(() => document.querySelectorAll('.onecard .param:not(.modroute)').length);
      if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-builtin-views-card-${phone ? 'phone' : 'desktop'}.png`) });
      const k = page.locator('.dvel[data-param="Cutoff"] .dvknob');
      await k.evaluate(e => e.scrollIntoView({ block: 'center' }));
      if (shot && phone) await page.screenshot({ path: path.join(shot, 'builtin-views-knob.png') });
      const b = await k.boundingBox(), was = await k.getAttribute('aria-valuetext');
      out.knob = await since(async () => {
        await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2);
        await page.mouse.down();
        await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2 - 30, { steps: 6 });
        await page.mouse.up();
      });
      out.turned = was !== await k.getAttribute('aria-valuetext');
      await page.click('#dvAll');
      await page.waitForSelector('.onecard .param');
      out.all = { tabs: await tabs(), view: await count(), list: await page.evaluate(() => document.querySelectorAll('.onecard .param:not(.modroute)').length) };
      await page.click('#dvBuiltin');
      await page.waitForSelector('.dvgrid');

      // Edit starts from the built-in view; Done makes it the own one
      out.edit = await since(async () => {
        await page.click('#dvEditBtn');
        await page.waitForSelector('.dvgrid.edit');
        out.draft = await page.evaluate(() => ({ count: document.querySelectorAll('.dvel').length, del: !!document.querySelector('#dvDelete') }));
        await page.focus('.dvel[data-param="Cutoff"]');
        await page.keyboard.press('Delete');
      });
      out.done = await since(() => page.click('#dvDone'));
      out.own = { tabs: await tabs(), count: await count() };
      await page.click('#dvBuiltin');
      await page.waitForSelector('.dvel[data-param="Cutoff"]');
      out.back = { tabs: await tabs(), count: await count() };
      await page.click('#dvShow');
      await page.waitForFunction(() => !document.querySelector('.dvel[data-param="Cutoff"]'));

      // The built-in view over the own one: Undo brings the own one back
      await page.click('#dvBuiltin');
      await page.waitForSelector('.dvel[data-param="Cutoff"]');
      await page.click('#dvEditBtn');
      await page.click('#dvDone');
      await page.waitForSelector('#status .toastbtn');
      out.replaced = await count();
      await page.click('#status .toastbtn');
      await page.waitForFunction(() => !document.querySelector('.dvel[data-param="Cutoff"]'));
      out.undone = await count();

      await page.click('#dvEditBtn');
      out.deleted = await since(() => page.click('#dvDelete'));
      out.after = { tabs: await tabs(), count: await count(), status: await status() };
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

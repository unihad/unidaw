// 3D spectrum of a clip in the Flow UI (spectrum3d_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH; WebGL through SwiftShader) with the test project "spectrum-3d"
// open, opens the clip popover, presses "3D spectrum", then turns the view by
// dragging and zooms with the wheel, and times 60 redraws. Then picks the
// track Bass in the source menu, sets --ref as the reference and presses 3D
// in the Reference panel.
//   node tests/spectrum3d_check.js --port <port> --track <index> --clip <name>
//        --ref <audio file> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line {ops, shown, info, webgl, lit, colours, yaw0, yaw1,
//                        pitch1, zoom1, draws, avgMs,
//                        track {options, ops, info, drew},
//                        ref {btnOff, btnOn, ops, file, info, src, drew}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot');
const ref = arg('ref');

(async () => {
  const browser = await chromium.launch({ args: ['--enable-unsafe-swiftshader', '--use-angle=swiftshader', '--ignore-gpu-blocklist'] });
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [], bodies = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { const b = JSON.parse(rq.postData() || '{}'); sent.push(b.op); bodies.push(b); } catch (e) {}
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Clip popover: select the clip, then the button "Clip gain" (±)
    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';   // a single lane sits in its track's row
    await page.locator(row + ' .clip.sel .clbtns button[title^="Clip gain"], '
                       + row + ' .clip.sel + .clbtns.beside button[title^="Clip gain"]').first().click();
    await page.waitForSelector('#clipSpec3d', { timeout: 5000 });
    const k = sent.length;
    await page.click('#clipSpec3d');
    await page.waitForFunction(() => spec3d.draws > 0, null, { timeout: 15000 });
    await page.waitForTimeout(300);
    out.ops = sent.slice(k).filter(op => op === 'clipSpectrum');
    out.shown = await page.evaluate(() => shown('spectrum3d'));
    out.info = await page.evaluate(() => document.querySelector('#spec3dInfo').textContent);
    out.webgl = await page.evaluate(() => !!spec3d.gl);

    // Pixels of the surface: how many differ from the background, how many colours
    Object.assign(out, await page.evaluate(() => {
      const gl = spec3d.gl, w = gl.drawingBufferWidth, h = gl.drawingBufferHeight;
      const px = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, px);
      let lit = 0;
      const colours = new Set();
      for (let i = 0; i < px.length; i += 4) {
        if (Math.abs(px[i] - 11) + Math.abs(px[i + 1] - 14) + Math.abs(px[i + 2] - 20) > 12) lit++;
        colours.add((px[i] >> 4) << 8 | (px[i + 1] >> 4) << 4 | px[i + 2] >> 4);
      }
      return { lit: lit / (w * h), colours: colours.size, size: [w, h] };
    }));
    if (shot) await page.screenshot({ path: shot });

    // Turn: drag across the view; zoom: wheel
    out.yaw0 = await page.evaluate(() => spec3d.yaw);
    const box = await page.locator('#spec3dBox').boundingBox();
    const cx = box.x + box.width / 2, cy = box.y + box.height / 2;
    await page.mouse.move(cx, cy);
    await page.mouse.down();
    for (let i = 1; i <= 10; i++) await page.mouse.move(cx + i * 15, cy + i * 3);
    await page.mouse.up();
    await page.waitForTimeout(200);
    await page.mouse.wheel(0, -300);
    await page.waitForTimeout(200);
    Object.assign(out, await page.evaluate(() => ({ yaw1: spec3d.yaw, pitch1: spec3d.pitch, zoom1: spec3d.zoom, draws: spec3d.draws })));

    // Smooth: 60 redraws at other angles, each finished on the GPU
    out.avgMs = await page.evaluate(() => {
      const t0 = performance.now();
      for (let i = 0; i < 60; i++) { spec3d.yaw += 0.05; spec3dDraw(); spec3d.gl.finish(); }
      return (performance.now() - t0) / 60;
    });

    // Source menu: the whole track Bass (rendered through its synth)
    await page.focus('#spec3dSrc');
    const tk = { options: await page.evaluate(() => [...document.querySelectorAll('#spec3dSrc option')].map(o => o.textContent)) };
    let k2 = sent.length, d0 = await page.evaluate(() => spec3d.draws);
    await page.selectOption('#spec3dSrc', 'track:Bass');
    await page.waitForFunction(d => spec3d.draws > d && /Track Bass/.test(document.querySelector('#spec3dInfo').textContent), d0, { timeout: 30000 });
    tk.ops = sent.slice(k2).filter(op => op === 'clipSpectrum');
    tk.info = await page.evaluate(() => document.querySelector('#spec3dInfo').textContent);
    tk.drew = true;
    out.track = tk;

    // Reference panel: 3D is off without a reference, on with one, and shows the file
    const rf = { btnOff: await page.evaluate(() => document.querySelector('#refSpec3dBtn').disabled) };
    await page.evaluate(f => useReferenceFile(f), ref);
    rf.btnOn = await page.evaluate(() => !document.querySelector('#refSpec3dBtn').disabled);
    k2 = sent.length; d0 = await page.evaluate(() => spec3d.draws);
    if (await page.locator('#refSpec3dBtn').isVisible()) await page.click('#refSpec3dBtn');
    else await page.evaluate(() => openSpectrum3d({ kind: 'ref' }));
    await page.waitForFunction(d => spec3d.draws > d, d0, { timeout: 30000 });
    rf.ops = sent.slice(k2).filter(op => op === 'clipSpectrum');
    rf.file = (bodies.slice(k2).find(b => b.op === 'clipSpectrum') || {}).file;
    rf.info = await page.evaluate(() => document.querySelector('#spec3dInfo').textContent);
    rf.src = await page.evaluate(() => spec3d.src && spec3d.src.kind);
    rf.drew = true;
    out.ref = rf;
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();

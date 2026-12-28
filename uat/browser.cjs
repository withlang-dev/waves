// Render the real generated site in Chromium. Only the capture clock is manual.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const root = path.join(__dirname, '..', 'out');
const site = path.join(root, 'site');

function children(directory) {
  return fs.existsSync(directory) ? fs.readdirSync(directory).sort().reverse() : [];
}

function playwright() {
  if (process.env.WAVES_PLAYWRIGHT) return require(process.env.WAVES_PLAYWRIGHT);
  const cache = path.join(process.env.npm_config_cache || path.join(os.homedir(), '.npm'), '_npx');
  const installed = children(cache).map(id => path.join(cache, id, 'node_modules', 'playwright-core'));
  for (const name of ['playwright', 'playwright-core', ...installed]) {
    try { return require(name); } catch (error) { if (error.code !== 'MODULE_NOT_FOUND') throw error; }
  }
  throw new Error('Install Playwright and its Chromium browser or set WAVES_PLAYWRIGHT.');
}

function executable(chromium) {
  if (process.env.WAVES_CHROMIUM) return process.env.WAVES_CHROMIUM;
  if (fs.existsSync(chromium.executablePath())) return chromium.executablePath();
  if (process.platform === 'darwin') {
    const folder = process.env.PLAYWRIGHT_BROWSERS_PATH || path.join(os.homedir(), 'Library/Caches/ms-playwright');
    for (const id of children(folder).filter(x => x.startsWith('chromium_headless_shell-'))) {
      const shell = path.join(folder, id, 'chrome-headless-shell-mac-' + process.arch, 'chrome-headless-shell');
      if (fs.existsSync(shell)) return shell;
    }
  }
}

// Limit the loopback server to generated runtime files, never the workspace.
function serve(req, res) {
  const url = new URL(req.url, 'http://127.0.0.1');
  const file = url.pathname === '/' ? '/index.html' : url.pathname;
  const types = {'.html':'text/html', '.js':'text/javascript', '.wasm':'application/wasm', '.webp':'image/webp'};
  if (!/^\/(?:index\.html|(?:app|engine|gpu)\.js|waves\.wasm|shaders\/(?:ocean|spray)\.(?:vert|frag)|resources\/(?:[ad]\d\d\.webp|(?:lip|vel|spray|sky|columns)\.bin))$/.test(file)) {
    res.writeHead(404).end();
    return;
  }
  fs.readFile(path.join(site, file), (err, bytes) => {
    if (err) { res.writeHead(404).end(); return; }
    res.writeHead(200, {'Content-Type':types[path.extname(file)] || 'application/octet-stream'});
    res.end(bytes);
  });
}

async function capture(page, label) {
  await page.waitForFunction(() => window.waveTest || !document.querySelector('#error').hidden, null, {timeout:120000});
  const failure = await page.locator('#error').textContent();
  assert.equal(failure, '', 'Render failed: ' + failure);
  await page.screenshot({path:path.join(root, label+'.png'),scale:'css'});
  const stats = await page.evaluate(() => {
    const {render, engine} = window.waveTest;
    const canvas = document.querySelector('canvas');
    const gl = canvas.getContext('webgl2');
    if (!(engine.instance instanceof WebAssembly.Instance)) throw new Error('No With WebAssembly instance');
    function pixels() {
      const bytes = new Uint8Array(canvas.width * canvas.height * 4);
      gl.readPixels(0, 0, canvas.width, canvas.height, gl.RGBA, gl.UNSIGNED_BYTE, bytes);
      if (gl.getError() !== gl.NO_ERROR) throw new Error('WebGL readback failed');
      return bytes;
    }
    const first = pixels(), times = [engine.uniforms[3]];
    for (let i = 0; i < 4; i++) render(0.08);
    const later = pixels();
    times.push(engine.uniforms[3]);
    engine.reset();
    render(0);
    const reset = pixels();
    times.push(engine.uniforms[3]);
    // Advance With without drawing skipped frames, then read the actual GPU output.
    let tick = 0;
    function inspect(at) {
      while (++tick < at) engine.step(.1, canvas.width, canvas.height);
      render(.1);
      const frame = pixels();
      let low = 255, high = 0, cyan = 0;
      for (let i = 0; i < frame.length; i += 4) {
        low = Math.min(low, frame[i+1]);
        high = Math.max(high, frame[i+1]);
        if (frame[i+1] > frame[i]+24 && frame[i+2] > frame[i]+24) cyan++;
      }
      const u = engine.uniforms;
      if (high-low < 28) throw new Error('Blank frame at '+at);
      return {depth:u[11], pitch:u[8], wash:u[12], cyan:cyan*4/frame.length};
    }
    const breaking = inspect(6), submerged = inspect(14), surfaced = inspect(25);
    if (breaking.depth >= 0 || submerged.depth < .2 || submerged.pitch < .15 ||
        submerged.wash < .9 || submerged.cyan < .55 || surfaced.depth > -.05 || surfaced.wash > .1) {
      throw new Error('Unexpected immersion: '+JSON.stringify({breaking, submerged, surfaced}));
    }
    // A second crest must start while the underlying sea clock continues.
    for (let i=tick; i<68; i++) engine.step(0.1, canvas.width, canvas.height);
    if (engine.uniforms[15] !== 2 || engine.uniforms[3] < 6.7) throw new Error('Wave cycle stopped');
    if (!engine.crest.every(Number.isFinite) || !engine.sea.every(Number.isFinite)) throw new Error('Invalid sea field');
    for (let band = 0; band < 3; band++) {
      let energy = 0;
      for (let k=0; k<16384; k++) energy += engine.sea[65536*band+4*k] ** 2;
      if (!(energy>0.0001 && energy<200)) throw new Error('Unexpected spectrum energy in band '+band);
    }
    let min = 255, max = 0, changed = 0, mismatch = 0;
    for (let i = 0; i < first.length; i += 4) {
      const light = (first[i] + first[i + 1] + first[i + 2]) / 3;
      min = Math.min(min, light);
      max = Math.max(max, light);
      const delta = b => Math.abs(first[i] - b[i]) + Math.abs(first[i+1] - b[i+1]) + Math.abs(first[i+2] - b[i+2]);
      if (delta(later) > 3) changed++;
      if (delta(reset) > 3) mismatch++;
    }
    return {range:max-min, changed, mismatch, times, pixels:first.length / 4, breaking, submerged, surfaced};
  });
  assert(stats.range > 20, 'Blank or low-contrast frame: ' + JSON.stringify(stats));
  assert(stats.changed > stats.pixels * .01, 'Ocean failed to animate: ' + JSON.stringify(stats));
  assert(stats.times[1] > stats.times[0] && stats.times[2] === stats.times[0], 'Bad With clock: ' + JSON.stringify(stats));
  assert.equal(stats.mismatch, 0, 'Reinitialization changed the same frame');
  console.log(label, JSON.stringify(stats));

  await page.evaluate(() => {
    const {render, engine} = window.waveTest;
    const canvas = document.querySelector('canvas');
    engine.reset();
    render(0);
    for (let i=0; i<13; i++) engine.step(.1, canvas.width, canvas.height);
    render(.1);
  });
  await page.screenshot({path:path.join(root, label+'-underwater.png'),scale:'css'});
  for (const viewport of [{width:292,height:344}, {width:480,height:166}]) {
    await page.setViewportSize(viewport);
    const result = await page.evaluate(() => {
      window.waveTest.render(.016);
      const canvas = document.querySelector('canvas');
      const gl = canvas.getContext('webgl2');
      const {width:w, height:h} = canvas;
      const rgb = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, rgb);
      const lit = (x, y) => { const i = (x + y*w)*4; return rgb[i] + rgb[i+1] + rgb[i+2] > 3; };
      const edges = [0,0,0,0];
      for (let x=0; x<w; x++) { edges[0] += lit(x,0); edges[1] += lit(x,h-1); }
      for (let y=0; y<h; y++) { edges[2] += lit(0,y); edges[3] += lit(w-1,y); }
      return {edges, size:[w,h], uniform:Array.from(window.waveTest.engine.uniforms.slice(0,2)),
        display:[canvas.clientWidth,canvas.clientHeight], error:gl.getError()};
    });
    assert.deepEqual(result.display, [viewport.width,viewport.height]);
    assert.deepEqual(result.size, result.display);
    assert.deepEqual(result.uniform, result.size);
    assert(result.edges.every(n => n > 0), 'Black bars at viewport edge: ' + JSON.stringify(result));
    assert.equal(result.error, 0);
  }
}

// Simulate an Android browser that only exposes core WebGL 2 filtering.
// Leave the actual WebGL context, shader compilation, uploads and draws intact.
function withoutFloatLinear() {
  const proto = WebGL2RenderingContext.prototype;
  const getExtension = proto.getExtension;
  proto.getExtension = function(name) {
    return name === 'OES_texture_float_linear' ? null : getExtension.call(this, name);
  };
}

async function main() {
  const {chromium} = playwright();
  const server = http.createServer(serve);
  let browser;
  try {
    await new Promise((resolve,reject) => server.once('error',reject).listen(0,'127.0.0.1',resolve));
    browser = await chromium.launch({headless:true, executablePath:executable(chromium),
      args:['--enable-unsafe-swiftshader','--use-angle=swiftshader']});
    const origin = 'http://127.0.0.1:' + server.address().port;
    const failures = [];
    async function scenario(label, options) {
      const page = await browser.newPage(options);
      page.on('pageerror',e=>failures.push(e.message));
      page.on('console',message => { if (message.type()==='error') failures.push(message.text()); });
      await page.route('**/*', route => route.request().url().startsWith(origin + '/') ? route.continue() : route.abort());
      if (options.isMobile) await page.addInitScript(withoutFloatLinear);
      await page.goto(origin + '/?uat');
      await capture(page, label);
      // Exercise unassisted playback on the normal URL as well as the inspection clock.
      await page.setViewportSize({width:432, height:246});
      await page.goto(origin + '/');
      await page.waitForFunction(() => document.querySelector('canvas').width === 432 ||
        !document.querySelector('#error').hidden, null, {timeout:120000});
      assert.equal(await page.locator('#error').textContent(), '');
      assert.equal(await page.locator('body').innerText(), '');
      assert.equal(await page.locator('button,input,select,video').count(), 0);
      const live = await page.screenshot();
      await page.evaluate(() => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(() => done()))));
      assert(!live.equals(await page.screenshot()), 'Normal playback is static');
      await page.close();
    }
    await scenario('browser',{viewport:{width:360,height:204},deviceScaleFactor:1});
    await scenario('mobile',{viewport:{width:320,height:640},deviceScaleFactor:3,isMobile:true,hasTouch:true});
    assert.deepEqual(failures, []);
    console.log('Browser UAT passed in Chromium ' + browser.version() + ' · out/browser.png');
  } finally {
    if (browser) await browser.close();
    server.close();
  }
}

main().catch(error => { console.error(error); process.exitCode = 1; });

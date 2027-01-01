// Draws the scene and connects it to Wallpaper Engine: its sound, its settings and its frame rate.
// Also runs in a plain browser, where it stays silent.
(function () {
  const scene = window.PULSEPATH_SCENE, canvas = document.getElementById('picture');
  const ctx = canvas.getContext('2d', { alpha: false });
  const blends = ['source-over', 'lighter', 'screen', 'multiply', 'overlay', 'difference', 'exclusion', 'color-dodge'];
  const caps = ['butt', 'round', 'square'], joins = ['miter', 'round', 'bevel'];
  let engine = null, fit = 'fill', fps = 0, sound = null, soundAt = -1e9, last = 0, waiting = {};

  // Both are set up before the engine has loaded, because Wallpaper Engine calls them right away.
  if (window.wallpaperRegisterAudioListener)
    window.wallpaperRegisterAudioListener(function (bands) { sound = bands, soundAt = performance.now(); });
  window.wallpaperPropertyListener = {
    applyUserProperties: function (p) {
      Object.assign(waiting, p);
      if (engine) settings();
    },
    applyGeneralProperties: function (p) { if (p.fps) fps = p.fps.value || p.fps; }
  };

  function settings() {
    const p = waiting;
    waiting = {};
    if (p.pp_fit) fit = p.pp_fit.value;
    if (p.pp_reaction) engine._pp_reaction(p.pp_reaction.value / 100);
    for (const c of scene.controls) {
      if (!p[c.key]) continue;
      const v = p[c.key].value;
      if (typeof v === 'string' && v.trim().indexOf(' ') > 0) engine._pp_color(c.node, c.pin, ...v.trim().split(/\s+/).map(Number));
      else if (isFinite(Number(v))) engine._pp_number(c.node, c.pin, Number(v));
    }
  }

  function rgba(d, i, a) { return 'rgba(' + Math.round(d[i] * 255) + ',' + Math.round(d[i + 1] * 255) + ',' + Math.round(d[i + 2] * 255) + ',' + d[i + 3] * a + ')'; }
  function paint(d, i) {
    if (d[i] < 2) return rgba(d, i + 1, 1);
    const x0 = d[i + 9], y0 = d[i + 10], x1 = d[i + 11], y1 = d[i + 12];
    const g = d[i] === 2 ? ctx.createLinearGradient(x0, y0, x1, y1) : ctx.createRadialGradient(x0, y0, 0, x0, y0, Math.max(0.01, Math.hypot(x1 - x0, y1 - y0)));
    g.addColorStop(0, rgba(d, i + 1, 1)), g.addColorStop(1, rgba(d, i + 5, 1));
    return g;
  }

  function draw(dt) {
    if (sound && performance.now() - soundAt < 400) engine.HEAPF32.set(sound, engine._pp_audio() >> 2);
    else engine.HEAPF32.fill(0, engine._pp_audio() >> 2, (engine._pp_audio() >> 2) + 128);  // recording is off, or nothing plays
    const at = engine._pp_frame(dt) >> 2, d = engine.HEAPF32.subarray(at, at + engine.HEAPF32[at]);
    const ratio = window.devicePixelRatio || 1, w = Math.round(innerWidth * ratio), h = Math.round(innerHeight * ratio);
    if (canvas.width !== w || canvas.height !== h) canvas.width = w, canvas.height = h;
    const scale = (fit === 'fit' ? Math.min : Math.max)(w / d[1], h / d[2]);
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.globalCompositeOperation = 'source-over', ctx.globalAlpha = 1, ctx.filter = 'none';
    ctx.fillStyle = '#000', ctx.fillRect(0, 0, w, h);
    ctx.fillStyle = rgba(d, 3, 1), ctx.fillRect(0, 0, w, h);
    ctx.save();
    ctx.setTransform(scale, 0, 0, scale, (w - d[1] * scale) / 2, (h - d[2] * scale) / 2);
    ctx.beginPath(), ctx.rect(0, 0, d[1], d[2]), ctx.clip();
    for (let i = 7; i < d.length;) {
      const opacity = d[i + 1], glow = d[i + 2], strength = d[i + 3], width = d[i + 4];
      const fill = d[i + 7] > 0 ? paint(d, i + 7) : null, stroke = width > 0 && d[i + 20] > 0 ? paint(d, i + 20) : null;
      ctx.globalCompositeOperation = blends[d[i]];
      if (stroke) ctx.lineWidth = width, ctx.lineCap = caps[d[i + 5]], ctx.lineJoin = joins[d[i + 6]], ctx.miterLimit = 4;
      const shape = new Path2D();
      let n = d[i + 33];
      for (i += 34; n > 0; n--) {
        const segments = d[i], closed = d[i + 1];
        shape.moveTo(d[i + 2], d[i + 3]), i += 4;
        for (let s = 0; s < segments; s++, i += 6) shape.bezierCurveTo(d[i], d[i + 1], d[i + 2], d[i + 3], d[i + 4], d[i + 5]);
        if (closed) shape.closePath();
      }
      if (fill) ctx.fillStyle = fill;
      if (stroke) ctx.strokeStyle = stroke;
      if (glow > 0.5 && strength > 0) {
        ctx.filter = 'blur(' + glow / 2 * scale + 'px)', ctx.globalAlpha = Math.min(1, opacity * strength);
        if (fill) ctx.fill(shape);
        if (stroke) ctx.stroke(shape);
        ctx.filter = 'none';
      }
      ctx.globalAlpha = Math.min(1, opacity);
      if (fill) ctx.fill(shape);
      if (stroke) ctx.stroke(shape);
    }
    ctx.restore();
  }

  function run(now) {
    requestAnimationFrame(run);
    const passed = (now - last) / 1000;
    if (fps && passed < 1 / fps - 0.002) return;  // the limit set in Wallpaper Engine
    last = now;
    draw(Math.min(passed, 0.1));
  }

  PulsePathEngine().then(function (e) {
    const bytes = new TextEncoder().encode(scene.graph + '\0'), at = e._malloc(bytes.length);
    e.HEAPU8.set(bytes, at);
    if (!e._pp_load(at)) return console.error('PulsePath: the scene could not be read');
    e._free(at);
    engine = e;
    settings();
    window.pulsePathDraw = draw;  // lets a test step the picture
    if (location.hash !== '#still') requestAnimationFrame(run);
  });
})();

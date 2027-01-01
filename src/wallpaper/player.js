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
      if (c.midi) { engine._pp_midi(c.midi[0], c.midi[1], c.midi[2], Number(v)); continue; }
      if (typeof v === 'string' && v.trim().indexOf(' ') > 0) engine._pp_color(c.node, c.pin, ...v.trim().split(/\s+/).map(Number));
      else if (isFinite(Number(v))) engine._pp_number(c.node, c.pin, Number(v));
    }
  }

  function rgba(d, i, a) { return 'rgba(' + Math.round(d[i] * 255) + ',' + Math.round(d[i + 1] * 255) + ',' + Math.round(d[i + 2] * 255) + ',' + d[i + 3] * a + ')'; }
  const kPaint = 13;  // numbers before the colors: kind, line, stretched, where a stretched one goes, how many colors
  function paint(d, i) {
    if (d[i] < 2) return rgba(d, i + kPaint + 1, 1);
    const x0 = d[i + 1], y0 = d[i + 2], x1 = d[i + 3], y1 = d[i + 4];
    return colors(d, i, d[i] === 2 ? ctx.createLinearGradient(x0, y0, x1, y1) : ctx.createRadialGradient(x0, y0, 0, x0, y0, Math.max(0.01, Math.hypot(x1 - x0, y1 - y0))));
  }
  function colors(d, i, g) {
    for (let k = 0, s = i + kPaint; k < d[i + 12]; k++, s += 5) g.addColorStop(d[s], rgba(d, s + 1, 1));
    return g;
  }
  // A round gradient that was stretched: canvas gradients can't be, so the whole surface is while it is painted.
  function stretched(d, i) { return d[i + 5] ? { place: d.slice(i + 6, i + 12), paint: colors(d, i, ctx.createRadialGradient(0, 0, 0, 0, 0, 1)) } : null; }
  function fillStretched(it, d) {
    const p = it.stretched.place, det = p[0] * p[3] - p[1] * p[2];
    if (Math.abs(det) < 1e-9) return ctx.fill(it.shape);
    const x = [d[it.box], d[it.box + 2]], y = [d[it.box + 1], d[it.box + 3]], us = [], vs = [];
    for (const a of x) for (const b of y) us.push((p[3] * (a - p[4]) - p[2] * (b - p[5])) / det), vs.push((p[0] * (b - p[5]) - p[1] * (a - p[4])) / det);
    const u = Math.min(...us), v = Math.min(...vs);
    ctx.save();
    ctx.clip(it.shape), ctx.transform(...p), ctx.fillStyle = it.stretched.paint;
    ctx.fillRect(u, v, Math.max(...us) - u, Math.max(...vs) - v);
    ctx.restore();
  }

  function pen(c, it) {
    if (it.fill) c.fillStyle = it.fill;
    if (it.stroke) c.strokeStyle = it.stroke, c.lineWidth = it.width, c.lineCap = caps[it.cap], c.lineJoin = joins[it.join], c.miterLimit = 4;
  }

  // Blurring every glow by itself is slow. So whatever glows is drawn small onto shared sheets,
  // each sheet is blurred once, and every glow is then cut out of its sheet. PulsePath does the same.
  const sheets = [], kSheet = 4096, kSigma = 3, kPad = 10;
  function sheetAt(n, width, height) {
    const s = sheets[n] || (sheets[n] = { sharp: document.createElement('canvas'), soft: document.createElement('canvas') });
    height = Math.ceil(height / 256) * 256;
    for (const c of [s.sharp, s.soft]) if (c.width < width || c.height < height || c.width * c.height > width * height * 3) c.width = width, c.height = height;
    return s;
  }
  function makeGlows(items, d, scale, ox, oy, w, h) {
    const found = new Map(), tiles = [];
    for (const it of items) {
      const sigma = it.glow / 2 * scale, k = kSigma / sigma;
      if (!(it.glow > 0.5 && it.strength > 0) || k > 2) continue;
      for (const part of ['fill', 'stroke']) {
        if (!it[part]) continue;
        const r = 1 + (part === 'stroke' ? it.width / 2 * (it.join === 0 ? 4 : 1.5) * scale : 0), far = sigma * 3;
        const box = [d[it.box] * scale + ox - r, d[it.box + 1] * scale + oy - r, d[it.box + 2] * scale + ox + r, d[it.box + 3] * scale + oy + r];
        const x0 = Math.max(box[0], -far), y0 = Math.max(box[1], -far), x1 = Math.min(box[2], w + far), y1 = Math.min(box[3], h + far);
        const entry = found.get(it) || {};
        found.set(it, entry);
        if (x1 <= x0 || y1 <= y0) { entry[part] = null; continue; }
        const t = { it, part, k, x0, y0, cut: x0 > box[0] || y0 > box[1] || x1 < box[2] || y1 < box[3], iw: (x1 - x0) * k, ih: (y1 - y0) * k };
        t.w = Math.ceil(t.iw + kPad * 2), t.h = Math.ceil(t.ih + kPad * 2);
        if (t.w <= kSheet && t.h <= kSheet) tiles.push(t);
      }
    }
    if (!tiles.length) return found;
    tiles.sort(function (a, b) { return b.h - a.h; });
    // Only as wide as needed, because the blur works on the whole sheet.
    let area = 0, widest = 0;
    for (const t of tiles) area += t.w * t.h, widest = Math.max(widest, t.w);
    const width = Math.min(kSheet, Math.ceil(Math.max(widest, Math.sqrt(area * 1.2)) / 256) * 256), heights = [0];
    let x = 0, y = 0, row = 0;
    for (const t of tiles) {
      if (x + t.w > width) x = 0, y += row, row = 0;
      if (y + t.h > kSheet) heights.push(0), x = y = row = 0;
      t.x = x, t.y = y, t.sheet = heights.length - 1;
      x += t.w, row = Math.max(row, t.h);
      heights[t.sheet] = Math.max(heights[t.sheet], y + row);
    }
    const pens = heights.map(function (height, n) {
      const c = sheetAt(n, width, height).sharp.getContext('2d');
      c.setTransform(1, 0, 0, 1, 0, 0), c.clearRect(0, 0, c.canvas.width, c.canvas.height);
      return c;
    });
    for (const t of tiles) {
      const c = pens[t.sheet];
      if (t.cut) c.save(), c.setTransform(1, 0, 0, 1, 0, 0), c.beginPath(), c.rect(t.x + kPad, t.y + kPad, t.iw, t.ih), c.clip();
      t.place = [scale * t.k, 0, 0, scale * t.k, (ox - t.x0) * t.k + t.x + kPad, (oy - t.y0) * t.k + t.y + kPad];
      c.setTransform(...t.place);
      pen(c, t.it);
      if (typeof t.it[t.part] !== 'string') c[t.part + 'Style'] = '#fff';  // a gradient is laid over the glow below
      c[t.part](t.it.shape);
      if (t.cut) c.restore();
      const k = scale * t.k;  // from the sheet to the scene's own units
      found.get(t.it)[t.part] = { sheet: sheets[t.sheet].soft, k, x: t.x + 1, y: t.y + 1, w: t.iw + 2 * kPad - 2, h: t.ih + 2 * kPad - 2,
                                  left: (t.x0 - ox) / scale - (kPad - 1) / k, top: (t.y0 - oy) / scale - (kPad - 1) / k };
    }
    heights.forEach(function (height, n) {
      const c = sheets[n].soft.getContext('2d');
      c.globalCompositeOperation = 'copy', c.filter = 'blur(' + kSigma + 'px)';
      c.setTransform(1, 0, 0, 1, 0, 0), c.drawImage(sheets[n].sharp, 0, 0);
      c.filter = 'none';
      for (const t of tiles) {
        if (t.sheet !== n || typeof t.it[t.part] === 'string') continue;
        c.save();
        c.beginPath(), c.rect(t.x, t.y, t.w, t.h), c.clip();
        c.globalCompositeOperation = 'source-in', c.fillStyle = t.it[t.part];
        c.setTransform(...t.place);
        const k = scale * t.k;
        c.fillRect((t.x0 - ox) / scale - kPad * 2 / k, (t.y0 - oy) / scale - kPad * 2 / k, (t.w + kPad * 4) / k, (t.h + kPad * 4) / k);
        c.restore();
      }
    });
    return found;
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
    const ox = (w - d[1] * scale) / 2, oy = (h - d[2] * scale) / 2, items = [];
    for (let i = 7; i < d.length;) {
      const it = { blend: d[i], opacity: d[i + 1], glow: d[i + 2], strength: d[i + 3], width: d[i + 4], cap: d[i + 5], join: d[i + 6], shape: new Path2D() };
      i += 7;
      it.fill = d[i] > 0 ? paint(d, i) : null, it.stretched = it.fill && stretched(d, i), i += kPaint + d[i + 12] * 5;
      it.stroke = it.width > 0 && d[i] > 0 ? paint(d, i) : null, i += kPaint + d[i + 12] * 5;
      it.box = i;
      let n = d[i + 4];
      for (i += 5; n > 0; n--) {
        const segments = d[i], closed = d[i + 1];
        it.shape.moveTo(d[i + 2], d[i + 3]), i += 4;
        for (let s = 0; s < segments; s++, i += 6) it.shape.bezierCurveTo(d[i], d[i + 1], d[i + 2], d[i + 3], d[i + 4], d[i + 5]);
        if (closed) it.shape.closePath();
      }
      items.push(it);
    }
    const glows = makeGlows(items, d, scale, ox, oy, w, h);
    for (const it of items) {
      ctx.globalCompositeOperation = blends[it.blend];
      pen(ctx, it);
      if (it.glow > 0.5 && it.strength > 0) {
        ctx.globalAlpha = Math.min(1, it.opacity * it.strength);
        for (const part of ['fill', 'stroke']) {
          if (!it[part]) continue;
          const g = glows.get(it) && glows.get(it)[part];
          if (g === null) continue;  // outside the picture
          if (g) ctx.drawImage(g.sheet, g.x, g.y, g.w, g.h, g.left, g.top, g.w / g.k, g.h / g.k);
          else ctx.filter = 'blur(' + it.glow / 2 * scale + 'px)', ctx[part](it.shape), ctx.filter = 'none';
        }
      }
      ctx.globalAlpha = Math.min(1, it.opacity);
      if (it.stretched) fillStretched(it, d);
      else if (it.fill) ctx.fill(it.shape);
      if (it.stroke) ctx.stroke(it.shape);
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
    for (const c of scene.controls) if (c.midi) engine._pp_midi(...c.midi);  // where the knobs stood at export
    settings();
    window.pulsePathDraw = draw;  // lets a test step the picture
    if (location.hash !== '#still') requestAnimationFrame(run);
  });
})();

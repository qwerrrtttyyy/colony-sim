// ============================================================
// canvas-renderer.js —— 浏览器渲染前端插件
//
// 与 SDLFrontend 对等：只消费 col::Frame 快照，自己决定怎么画。
// 不依赖模拟核心；canvas/ctx 由调用方注入，因而可在 Node 里用
// mock ctx 做无头回归（自动退化为逐帧直绘路径）。
//
// v0.0.1.alpha.1 改进：
//   - 设备像素比（DPR）适配，手机高分屏不再发虚
//   - 静态瓦片层离屏烘焙（相当于原生版的区块缓存）
//   - 精灵图集运行时烘焙（色块绘制 → 一次 drawImage）
//   - UI 层完全剥离到 DOM（ui.js），画布只负责世界画面
//   - 篝火按真实精灵位置叠加 ADD 光晕
// ============================================================
import { TILE_W, TILE_H, ELEV_PX, BIOME, SPR, MODELS,
         SPR_FLIP_MASK, SPR_FLIP_ELDER, SPR_FLIP_LEADER, SPR_FLIP_STEWARD, decodeB64, shade } from './palette.js';

export class CanvasRenderer {
  constructor(canvas, ctx) {
    this.canvas = canvas;
    this.ctx = ctx || canvas.getContext('2d');
    this.name = 'canvas2d';
    this.dpr = 1;
    this.W = 0; this.H = 0;
    this.tileLayer = null;
    this.tileKey = '';
    this.sprites = new Map();     // 烘焙后的精灵位图缓存
  }

  // CSS 像素尺寸 + 设备像素比：backing store 放大，绘制坐标仍用 CSS 像素
  resize(w, h, dpr = 1) {
    this.dpr = Math.max(1, Math.min(3, dpr || 1));
    const bw = Math.round(w * this.dpr), bh = Math.round(h * this.dpr);
    if (this.canvas.width !== bw) this.canvas.width = bw;
    if (this.canvas.height !== bh) this.canvas.height = bh;
    if (this.ctx.setTransform) this.ctx.setTransform(this.dpr, 0, 0, this.dpr, 0, 0);
    this.W = w; this.H = h;
    this.tileLayer = null; this.tileKey = '';
    this.sprites.clear();
    this.glowCanvas = null; this.glowR = 0;
  }

  // 与 C++ Renderer::worldToScreen 完全同构
  isoCam(f) {
    const v = f.view;
    return [(v.camX - v.camY) * (TILE_W / 2), (v.camX + v.camY) * (TILE_H / 2)];
  }
  worldToScreen(f, ix, iy) {
    const [cx, cy] = this.isoCam(f);
    return [(ix - cx) * f.view.zoom + this.W / 2, (iy - cy) * f.view.zoom + this.H / 2];
  }
  entityScreen(f, x, y, elev) {
    return this.worldToScreen(f, (x - y) * (TILE_W / 2),
      (x + y) * (TILE_H / 2) + TILE_H / 2 - elev * ELEV_PX);
  }
  screenToTile(f, mx, my) {
    const [cx, cy] = this.isoCam(f);
    const ix = (mx - this.W / 2) / f.view.zoom + cx;
    const iy = (my - this.H / 2) / f.view.zoom + cy;
    return [ix / TILE_W + iy / TILE_H, iy / TILE_H - ix / TILE_W];
  }

  offscreen(w, h) {
    if (typeof document === 'undefined' || !document.createElement) return null;
    const c = document.createElement('canvas');
    c.width = Math.max(1, Math.ceil(w * this.dpr));
    c.height = Math.max(1, Math.ceil(h * this.dpr));
    const cx = c.getContext('2d');
    if (!cx || !cx.fillRect) return null;
    if (cx.setTransform) cx.setTransform(this.dpr, 0, 0, this.dpr, 0, 0);
    cx.imageSmoothingEnabled = false;
    return { canvas: c, ctx: cx };
  }

  // 静态瓦片层：biome/elev 只随视口矩形与 zoom 变化，无需每帧重画 2401 个菱形
  drawTiles(ctx, f) {
    const tiles = {};
    for (const k of ['biome', 'elev']) tiles[k] = decodeB64(f.tiles[k]);
    const vw = f.view.w, vh = f.view.h, z = f.view.zoom, W = this.W, H = this.H;
    for (let ly = 0; ly < vh; ly++) {
      for (let lx = 0; lx < vw; lx++) {
        const k = ly * vw + lx;
        const gx = f.view.x0 + lx, gy = f.view.y0 + ly;
        const b = tiles.biome[k], e = tiles.elev[k];
        const [sx, sy] = this.worldToScreen(f, (gx - gy) * (TILE_W / 2), (gx + gy) * (TILE_H / 2));
        if (sx < -40 * z || sy < -40 * z || sx > W + 40 * z || sy > H + 40 * z) continue;
        const col = BIOME[b] || BIOME[7];
        const jitter = 0.92 + (((gx * 7 + gy * 13) & 3) * 0.04);
        if (e >= 2) {
          ctx.fillStyle = shade(col, 0.6);
          ctx.fillRect(sx - 16 * z, sy + 8 * z, 32 * z, (e * ELEV_PX + 8) * z);
        }
        ctx.beginPath();
        ctx.moveTo(sx, sy);
        ctx.lineTo(sx + 16 * z, sy + 8 * z);
        ctx.lineTo(sx, sy + 16 * z);
        ctx.lineTo(sx - 16 * z, sy + 8 * z);
        ctx.closePath();
        ctx.fillStyle = shade(col, jitter);
        ctx.fill();
      }
    }
  }

  // 篝火辉光：径向渐变烘焙一次，之后用 globalAlpha + drawImage 表现夜间强度与呼吸。
  // 原先每帧为每个光源 createRadialGradient 并整块 fillRect，是夜间最贵的填充操作。
  ensureGlow(z) {
    const r = Math.round(110 * z);
    if (this.glowCanvas && this.glowR === r) return this.glowCanvas;
    const off = this.offscreen(r * 2, r * 2);
    if (!off || !off.ctx.createRadialGradient) { this.glowCanvas = null; this.glowR = r; return null; }
    const g = off.ctx.createRadialGradient(r, r, 0, r, r, r);
    g.addColorStop(0, 'rgba(255,170,60,1)');
    g.addColorStop(1, 'rgba(255,170,60,0)');
    off.ctx.fillStyle = g;
    off.ctx.fillRect(0, 0, r * 2, r * 2);
    this.glowCanvas = off.canvas;
    this.glowR = r;
    return this.glowCanvas;
  }

  ensureTileLayer(f) {
    // terrainRevision 必须进 key：换世界/载入存档时视口矩形可能完全不变
    const key = `${f.terrainRevision ?? 0},${f.view.x0},${f.view.y0},${f.view.w},${f.view.h},${f.view.zoom},${this.dpr},${this.W},${this.H}`;
    if (this.tileLayer && this.tileKey === key) return this.tileLayer;
    const off = this.offscreen(this.W, this.H);
    if (!off || !this.ctx.drawImage) { this.tileLayer = null; this.tileKey = key; return null; }
    this.drawTiles(off.ctx, f);
    this.tileLayer = off.canvas;
    this.tileKey = key;
    return this.tileLayer;
  }

  render(f, anim = null) {
    const ctx = this.ctx, W = this.W, H = this.H, z = f.view.zoom;
    const alpha = anim ? anim.alpha : 1;
    const phase = anim ? anim.phase : (f.meta && f.meta.animPhase) || 0;
    ctx.imageSmoothingEnabled = false;
    ctx.fillStyle = '#0c101c';
    ctx.fillRect(0, 0, W, H);

    // 本帧只用到 elev 做精灵抬升；WS 帧源直接挂上已解码数组，
    // 避免「merge 里 encodeB64 → 这里 decodeB64」的每帧往返（离线夹具走回退路径）
    const elev = f.elevArr || decodeB64(f.tiles.elev);
    const vw = f.view.w, vh = f.view.h;

    // 1) 等距瓦片（缓存命中时一次 drawImage）
    const layer = this.ensureTileLayer(f);
    if (layer) ctx.drawImage(layer, 0, 0, W, H);
    else this.drawTiles(ctx, f);

    // 2) 选中环：用每帧的 selected 字段，不再等降频 meta
    const selId = (f.selected === undefined ? null : f.selected) ?? (f.meta && f.meta.selected);
    if (selId >= 0) {
      for (const s of f.sprites) {
        if (s[6] !== selId) continue;
        const [sx, sy] = this.entityScreen(f, s[0], s[1], 0);
        ctx.strokeStyle = 'rgba(255,230,90,.9)';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.ellipse(sx, sy, 16 * z, 8 * z, 0, 0, Math.PI * 2);
        ctx.stroke();
        break;
      }
    }

    // 3) 精灵（核心已按深度键排序；动画调度器提供帧间插值坐标）
    // 热路径零分配：投影内联为标量，插值写入复用缓冲。
    // 100fps × 1000 精灵时，原先每帧 ~3000 次临时数组分配是移动端 GC 抖动主因。
    const camIX = (f.view.camX - f.view.camY) * (TILE_W / 2);
    const camIY = (f.view.camX + f.view.camY) * (TILE_H / 2);
    const halfW = W / 2, halfH = H / 2;
    const pos = this.spritePos || (this.spritePos = [0, 0]);
    const list = f.sprites;
    for (let si = 0; si < list.length; si++) {
      const s = list[si];
      let x, y;
      if (anim && anim.positionInto) { anim.positionInto(s, si, alpha, pos); x = pos[0]; y = pos[1]; }
      else { const p = anim ? anim.position(s, si, alpha) : s; x = p[0]; y = p[1]; }
      const lx = Math.floor(x) - f.view.x0, ly = Math.floor(y) - f.view.y0;
      const e = (lx >= 0 && ly >= 0 && lx < vw && ly < vh) ? elev[ly * vw + lx] : 0;
      // 与 entityScreen/worldToScreen 同构
      const sx = ((x - y) * (TILE_W / 2) - camIX) * z + halfW;
      const sy = ((x + y) * (TILE_H / 2) + TILE_H / 2 - e * ELEV_PX - camIY) * z + halfH;
      if (sx < -60 || sy < -80 || sx > W + 60 || sy > H + 80) continue;
      this.drawSprite(ctx, sx, sy, s[2], s[3], s[4], s[5], z, s[6]);
    }

    // 4) 昼夜遮罩 + 篝火点光源（按真实篝火位置，ADD 混合）
    if (f.meta.night > 0.01) {
      ctx.fillStyle = `rgba(8,12,40,${(f.meta.night * 150 / 255).toFixed(3)})`;
      ctx.fillRect(0, 0, W, H);
      const lights = [];
      for (const s of f.sprites) {
        if (s[2] !== 6 && s[2] !== 7) continue;
        lights.push(this.entityScreen(f, s[0], s[1], 0));
        if (lights.length >= 8) break;
      }
      if (!lights.length)
        lights.push(this.entityScreen(f, f.view.camX + 0.5, f.view.camY + 0.5, 0));
      const prevOp = ctx.globalCompositeOperation, prevAlpha = ctx.globalAlpha;
      ctx.globalCompositeOperation = 'lighter';
      const glow = this.ctx.drawImage ? this.ensureGlow(z) : null;
      // 统一相位的轻微呼吸（1±0.06），所有光源同拍，不再是各自随机闪
      const pulse = 1 + 0.06 * Math.sin(phase * Math.PI * 2);
      if (glow) {
        const d = this.glowR * pulse;
        ctx.globalAlpha = f.meta.night * 0.38 * pulse;
        for (const [cx, cy] of lights) ctx.drawImage(glow, cx - d, cy - d, d * 2, d * 2);
      } else {
        // 无离屏 / drawImage 的 mock ctx：退回原逐光源渐变路径
        const r = 110 * z * pulse;
        for (const [cx, cy] of lights) {
          const g = ctx.createRadialGradient(cx, cy, 0, cx, cy, r);
          g.addColorStop(0, `rgba(255,170,60,${(f.meta.night * 0.38 * pulse).toFixed(3)})`);
          g.addColorStop(1, 'rgba(255,170,60,0)');
          ctx.fillStyle = g;
          ctx.fillRect(cx - r, cy - r, r * 2, r * 2);
        }
      }
      ctx.globalAlpha = prevAlpha;
      ctx.globalCompositeOperation = prevOp || 'source-over';
    }
    this.drawClimateLayer(ctx, f, W, H, z, phase);

    // 界面层全部交给 DOM（ui.js）：此处只画世界，避免每帧重复绘制 HUD
    // 文字/卡片，也避免移动端 canvas 内硬编码坐标与 DOM 叠压。
  }

  // 季节色调 + 天气粒子：全部由 (i, animPhase) 确定性推导，无随机闪烁
  drawClimateLayer(ctx, f, W, H, z, phase) {
    const m = f.meta || {};
    const season = m.season ?? 0, w = m.weather ?? 0;
    const k = Math.max(0.2, Math.min(1, m.weatherIntensity ?? 0.5));
    const tints = ['rgba(120,210,130,.045)', 'rgba(255,205,100,.055)',
                   'rgba(225,145,65,.075)', 'rgba(150,190,255,.10)'];
    ctx.fillStyle = tints[season] || tints[0];
    ctx.fillRect(0, 0, W, H);
    if (w === 0) return;
    const hash = (i, s) => {
      let v = (Math.imul(i + 1, 2654435761) ^ Math.imul(s + 7, 1013904223)) >>> 0;
      v = Math.imul(v ^ (v >>> 15), 2246822519) >>> 0;
      return (v ^ (v >>> 13)) / 4294967296;
    };
    if (w === 3) { // 雾：缓慢横移的半透明带
      ctx.fillStyle = `rgba(190,200,215,${(0.10 * k).toFixed(3)})`;
      ctx.fillRect(0, 0, W, H);
      for (let i = 0; i < 5; i++) {
        const y = ((hash(i, 3) + phase * 0.06) % 1) * H;
        ctx.fillStyle = `rgba(215,220,230,${(0.055 * k).toFixed(3)})`;
        ctx.fillRect(0, y, W, 26 + 18 * hash(i, 9));
      }
      return;
    }
    if (w === 2) { // 雪：白点缓降 + 横向摆动
      const n = Math.floor(70 * k);
      for (let i = 0; i < n; i++) {
        const bx = hash(i, 1) * W, by = hash(i, 2) * H;
        const y = (by + phase * (14 + 24 * hash(i, 5))) % H;
        const x = bx + Math.sin(phase * 6.28 + i) * 7;
        const r = hash(i, 6) > 0.8 ? 2 : 1;
        ctx.fillStyle = 'rgba(245,250,255,.75)';
        ctx.fillRect(Math.round(x), Math.round(y), r, r);
      }
      return;
    }
    const storm = w === 4;
    if (storm) {
      ctx.fillStyle = `rgba(12,16,32,${(0.17 * k).toFixed(3)})`;
      ctx.fillRect(0, 0, W, H);
      // 相位过 0.96 的瞬间给一次极短闪电
      if (phase > 0.965) {
        ctx.fillStyle = `rgba(220,230,255,${((phase - 0.965) * 4).toFixed(3)})`;
        ctx.fillRect(0, 0, W, H);
      }
    }
    const n = Math.floor((storm ? 170 : 90) * k);
    ctx.fillStyle = storm ? 'rgba(180,205,235,.62)' : 'rgba(160,200,235,.48)';
    for (let i = 0; i < n; i++) {
      const bx = hash(i, 11) * W, by = hash(i, 12) * H;
      const y = (by + phase * (storm ? 620 : 330) * (0.7 + 0.6 * hash(i, 13))) % H;
      const x = (bx - (storm ? 26 : 10) * phase * 40) % W;
      const xx = x < 0 ? x + W : x;
      ctx.fillRect(Math.round(xx), Math.round(y), 1, storm ? 9 : 6);
      if (storm) ctx.fillRect(Math.round(xx) - 2, Math.round(y) + 6, 1, 4);
    }
  }

  // 烘焙精灵位图：色块绘制只做一次，之后每帧一次 drawImage
  bakedSprite(kind, variant, overlay, flip, z, id) {
    if (!this.ctx.drawImage) return null;
    const key = `${kind},${variant},${overlay},${flip},${z},${id >= 0 ? 1 : 0}`;
    let b = this.sprites.get(key);
    if (b) return b;
    // rawDrawSprite 的坐标全部乘以 z，画布必须同比放大，否则 zoom=2 会裁掉树冠/屋顶
    const size = 48 * z;
    const off = this.offscreen(size, size);
    if (!off) return null;
    if (this.sprites.size >= 512) this.sprites.delete(this.sprites.keys().next().value); // 简单 LRU 淘汰
    this.rawDrawSprite(off.ctx, size / 2, size * 0.78, kind, variant, overlay, flip, z, id);
    b = { canvas: off.canvas, size, ox: size / 2, oy: size * 0.78, key };
    this.sprites.set(key, b);
    return b;
  }

  drawSprite(ctx, sx, sy, kind, variant, overlay, flip, z, id) {
    const b = this.bakedSprite(kind, variant, overlay, flip, z, id);
    if (b) {
      this.sprites.delete(b.key);     // 命中移到队尾，维持 LRU 顺序
      this.sprites.set(b.key, b);
      ctx.drawImage(b.canvas, sx - b.ox, sy - b.oy, b.size, b.size);
      return;
    }
    this.rawDrawSprite(ctx, sx, sy, kind, variant, overlay, flip, z, id);
  }

  rawDrawSprite(ctx, sx, sy, kind, variant, overlay, flip, z, id) {
    const S = SPR[kind] || SPR[8];
    ctx.save();
    if (flip & SPR_FLIP_MASK) { ctx.translate(sx, 0); ctx.scale(-1, 1); ctx.translate(-sx, 0); }
    ctx.imageSmoothingEnabled = false;
    const px = (x, y, w, h, color) => { ctx.fillStyle = color; ctx.fillRect(Math.round(sx + x * z), Math.round(sy + y * z), Math.ceil(w * z), Math.ceil(h * z)); };
    switch (kind) {
      case 0: case 1: { // 树
        px(-2, -9, 4, 9, '#6b4a2f');
        px(-3, -2, 6, 2, 'rgba(20,40,16,.35)');
        if (kind === 0) {
          px(-9, -27, 18, 19, '#2f6322');
          px(-9, -27, 18, 19, '#3f7d2a');
          px(-7, -29, 14, 4, '#4b9132');
          px(-6, -25, 5, 3, '#57a33c');
        } else {
          for (let l = 0; l < 4; l++) px(-3 - l * 2, -27 + l * 5, 6 + l * 4, 5, '#2f6b30');
          px(-8, -22, 5, 2, '#4c8b43');
        }
        break;
      }
      case 2: case 3: { // 浆果丛
        px(-8, -12, 16, 12, '#3b7130');
        px(-8, -12, 16, 12, '#4c8a36');
        px(-6, -11, 5, 3, '#63a744');
        if (kind === 2) {
          ctx.fillStyle = '#d83a3a';
          for (const [dx, dy] of [[-4,-7],[2,-8],[5,-5],[-2,-4],[3,-3],[-5,-4]])
            ctx.fillRect(Math.round(sx + dx * z), Math.round(sy + dy * z), z, z);
          ctx.fillStyle = '#ff8a7a';
          ctx.fillRect(Math.round(sx - 4 * z), Math.round(sy - 7 * z), z, z);
        }
        break;
      }
      case 4:
        px(-8, -11, 16, 11, '#6f6f78');
        px(-8, -11, 16, 11, '#8f8f96');
        px(-5, -10, 10, 4, '#c9c9cf');
        px(-6, -3, 12, 2, 'rgba(20,20,24,.25)');
        break;
      case 5: { // 小屋
        px(-11, -15, 22, 15, '#6d4b2b');
        px(-11, -15, 22, 15, '#8a6238');
        ctx.fillStyle = '#9c4a28';
        ctx.beginPath(); ctx.moveTo(sx - 14 * z, sy - 15 * z);
        ctx.lineTo(sx, sy - 26 * z); ctx.lineTo(sx + 14 * z, sy - 15 * z);
        ctx.closePath(); ctx.fill();
        ctx.fillStyle = '#b85e34';
        ctx.beginPath(); ctx.moveTo(sx - 14 * z, sy - 15 * z);
        ctx.lineTo(sx, sy - 26 * z); ctx.lineTo(sx - 2 * z, sy - 15 * z);
        ctx.closePath(); ctx.fill();
        px(-2, -9, 5, 9, '#3a2a1a'); px(-9, -12, 4, 4, '#ffd870');
        px(-8, -11, 3, 3, '#fff2b0');
        break;
      }
      case 6: case 7: { // 篝火
        px(-6, -2, 12, 2, '#6b4a2f');
        px(-5, -3, 10, 1, '#8b6540');
        const hh = kind === 7 ? 9 : 8;
        px(-3, -hh, 6, hh, '#ff8c2e'); px(-2, -hh - 2, 4, 3, '#ffd23e');
        px(-1, -hh + 1, 2, hh - 2, '#ffe680');
        break;
      }
      default: { // 居民：variant = model*6 + facing*2 + frame；flip 位0 翻转 / 位2 年长
        const model = MODELS[Math.floor(variant / 6) % 8];
        const facing = Math.floor(variant / 2) % 3;
        const fr = variant % 2;
        const elder = (flip & SPR_FLIP_ELDER) !== 0;
        const skin = elder ? shade(model.skin, 0.94) : model.skin;
        const shirt = elder ? shade(model.shirt, 0.84) : model.shirt;
        const bw = model.bodyW, bh = model.bodyH;
        const hy = -16 + model.headDy + (elder ? 1 : 0);   // 头顶（年长微驼背）
        const by = hy + 5;                                  // 躯干顶
        const ly = by + bh;                                 // 腿顶
        if (id >= 0) { ctx.fillStyle = 'rgba(0,0,0,.27)';
          ctx.beginPath(); ctx.ellipse(sx, sy - 2 * z, 7 * z, 2.5 * z, 0, 0, Math.PI * 2); ctx.fill(); }
        // 腿（两帧交替）
        px(-2, ly, 2, -ly - fr, '#34495e');
        px(0, ly + fr, 2, -ly - fr, '#2c3e50');
        // 躯干 + 肩线
        px(-bw / 2, by, bw, bh, shirt);
        px(-bw / 2, by, bw, 1, shade(shirt, 1.18));
        if (facing !== 1) { px(-bw / 2 - 1, by + 1, 1, 3, skin); px(bw / 2, by + 1, 1, 3, skin); }
        // 随体型变化的头与脸
        px(-2, hy, 4, 5, skin);
        const hair = elder ? '#e8e8ee' : (model.hair === 'curl' ? '#6b4226'
                    : model.hair === 'long' ? '#8a5a2b' : '#4a3222');
        if (model.hair === 'bald' && !elder) px(-2, hy, 4, 1, shade(skin, 1.08));
        else if (model.hair === 'long') { px(-3, hy, 1, 5, hair); px(2, hy, 1, 5, hair); px(-2, hy, 4, 1, hair); }
        else if (model.hair === 'bun') { px(-2, hy, 4, 1, hair); px(1, hy - 2, 2, 2, hair); }
        else { px(-2, hy, 4, 1, hair); if (facing === 1) px(-2, hy, 4, 3, hair); }
        if (facing === 0) { px(-1, hy + 2, 1, 1, '#222'); px(1, hy + 2, 1, 1, '#222'); }
        else if (facing === 2) px(1, hy + 2, 1, 1, '#222');
        if (elder && facing !== 1) px(-1, hy + 4, 2, 1, '#e8e8ee');   // 白胡须
        // 帽饰
        if (model.hat === 'brim') { px(-4, hy - 1, 8, 1, '#7a5a34'); px(-2, hy - 3, 4, 2, '#9a7444'); }
        else if (model.hat === 'hood') { px(-3, hy - 1, 6, 2, shade(shirt, 0.7)); px(-3, hy + 1, 1, 3, shade(shirt, 0.7)); px(2, hy + 1, 1, 3, shade(shirt, 0.7)); }
        else if (model.hat === 'cap') { px(-2, hy - 2, 4, 2, '#d8c060'); px(-3, hy, 2, 1, '#b8a048'); }
        else if (model.hat === 'scarf') px(-3, by - 1, 6, 2, '#d8d8e0');
        // 随身装备
        if (model.gear === 'pack') px(-bw / 2 - 2, by + 1, 2, 4, '#6b4a2f');
        else if (model.gear === 'apron') px(-1, by + 2, 2, bh - 2, shade(shirt, 1.25));
        else if (model.gear === 'cape') { px(-bw / 2 - 1, by + 1, 1, bh, shade(shirt, 0.65)); px(bw / 2, by + 1, 1, bh, shade(shirt, 0.65)); }
        else if (model.gear === 'satchel') px(bw / 2, by + 3, 2, 2, '#8a6238');
        else if (model.gear === 'belt') px(-bw / 2, by + bh - 2, bw, 1, shade(shirt, 0.6));
        // 年长者的拐杖
        if (elder) { px(bw / 2 + 1, by + 1, 1, -ly - 1, '#8a6238'); px(bw / 2, by, 2, 1, '#a87a4a'); }
        // 执事：青色小徽（flip bit4，与 C++ SPR_FLIP_STEWARD 对齐）
        if (flip & SPR_FLIP_STEWARD) {
          px(-bw / 2 - 2, by + 2, 2, 3, '#6fd3a0');
          px(-bw / 2 - 2, by + 2, 2, 1, '#a8f0d8');
        }
        // 据点首领：金色小冠（flip bit3，与 C++ SPR_FLIP_LEADER 对齐）
        if (flip & SPR_FLIP_LEADER) {
          px(-3, hy - 3, 6, 2, '#f0c83c');
          px(-3, hy - 5, 2, 2, '#f0c83c');
          px(-1, hy - 6, 2, 3, '#ffe07a');
          px(1, hy - 5, 2, 2, '#f0c83c');
        }
        // 商队：背上的货包 + 头顶「商」字旗标（overlay 4）
        if (overlay === 4) {
          px(bw / 2, by + 1, 4, 6, '#8a5a2b');
          px(bw / 2, by + 1, 4, 1, '#c08a48');
          px(bw / 2 + 1, by + 3, 2, 1, '#e0b060');
          ctx.fillStyle = 'rgba(255,222,130,.95)';
          ctx.fillRect(Math.round(sx + 3 * z), Math.round(sy - 27 * z), 13 * z, 9 * z);
          ctx.font = `${8 * z}px "WenQuanYi Micro Hei", sans-serif`;
          ctx.fillStyle = '#5a4020'; ctx.fillText('商', sx + 4 * z, sy - 19 * z);
        }
        // 政体仪式徽记：被任命（任）/ 首领立项（划），overlay 高位走 flip bit5
        if (overlay === 5 || overlay === 6) {
          ctx.fillStyle = overlay === 5 ? 'rgba(111,211,160,.95)' : 'rgba(240,200,60,.95)';
          ctx.fillRect(Math.round(sx + 3 * z), Math.round(sy - 27 * z), 13 * z, 9 * z);
          ctx.font = `${8 * z}px "WenQuanYi Micro Hei", sans-serif`;
          ctx.fillStyle = '#2a3040';
          ctx.fillText(overlay === 5 ? '任' : '划', sx + 4 * z, sy - 19 * z);
        }
        // 状态气泡：Zzz / 聊天 / 议事
        if (overlay === 1) { ctx.font = `${8 * z}px sans-serif`; ctx.fillStyle = '#fff'; ctx.fillText('z', sx + 3 * z, sy - 24 * z); }
        if (overlay === 2 || overlay === 3) {
          ctx.fillStyle = overlay === 3 ? 'rgba(255,236,150,.95)' : 'rgba(255,255,255,.9)';
          ctx.fillRect(sx + 3 * z, sy - 26 * z, 13 * z, 9 * z);
          ctx.fillStyle = '#5a6070';
          if (overlay === 2) ctx.fillRect(sx + 6 * z, sy - 23 * z, 6 * z, 1 * z);
          else { ctx.font = `${8 * z}px "WenQuanYi Micro Hei", sans-serif`;
                 ctx.fillStyle = '#5a4a20'; ctx.fillText('议', sx + 4 * z, sy - 18 * z); }
        }
        break;
      }
    }
    ctx.restore();
  }
}

export const CanvasFrontendPlugin = {
  name: 'canvas2d',
  description: '浏览器 Canvas 2D 等距像素渲染',
  create(canvas, ctx) { return new CanvasRenderer(canvas, ctx); }
};

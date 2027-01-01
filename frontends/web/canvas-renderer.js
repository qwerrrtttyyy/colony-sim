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
//   - 窄屏响应式 HUD / 帮助 / 日志 / 选中面板
//   - 篝火按真实精灵位置叠加 ADD 光晕
// ============================================================
import { TILE_W, TILE_H, ELEV_PX, BIOME, MINIMAP, SPR, SHIRTS, SKINS, MODELS,
         SPR_FLIP_MASK, SPR_FLIP_ELDER, decodeB64, shade } from './palette.js';
import { drawCharts } from './charts.js';

export class CanvasRenderer {
  constructor(canvas, ctx) {
    this.canvas = canvas;
    this.ctx = ctx || canvas.getContext('2d');
    this.name = 'canvas2d';
    this.dpr = 1;
    this.W = 0; this.H = 0;
    this.tileLayer = null;
    this.tileKey = '';
    this.minimapImg = null;       // 小地图位图（握手数据不变时复用）
    this.minimapSrc = null;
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

  // 小地图位图只在握手数据变化时重建；dots 与视口框仍逐帧绘制
  ensureMinimap(f) {
    if (this.minimapImg && this.minimapSrc === f.minimap) return this.minimapImg;
    const mm = decodeB64(f.minimap);
    const img = this.ctx.createImageData(128, 128);
    for (let i = 0; i < 128 * 128; i++) {
      const c = MINIMAP[mm[i]] ?? MINIMAP[7];
      img.data[i * 4] = (c >> 16) & 255;
      img.data[i * 4 + 1] = (c >> 8) & 255;
      img.data[i * 4 + 2] = c & 255;
      img.data[i * 4 + 3] = 255;
    }
    this.minimapImg = img;
    this.minimapSrc = f.minimap;
    return img;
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

    // 本帧只用到 elev 做精灵抬升；其余 4 个通道无需逐帧 base64 解码
    const elev = decodeB64(f.tiles.elev);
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
    for (let si = 0; si < f.sprites.length; si++) {
      const s = f.sprites[si];
      const [x, y] = anim ? anim.position(s, si, alpha) : [s[0], s[1]];
      const [kind, variant, overlay, flip, id] = [s[2], s[3], s[4], s[5], s[6]];
      const lx = Math.floor(x) - f.view.x0, ly = Math.floor(y) - f.view.y0;
      const e = (lx >= 0 && ly >= 0 && lx < vw && ly < vh) ? elev[ly * vw + lx] : 0;
      const [sx, sy] = this.entityScreen(f, x, y, e);
      if (sx < -60 || sy < -80 || sx > W + 60 || sy > H + 80) continue;
      this.drawSprite(ctx, sx, sy, kind, variant, overlay, flip, z, id);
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
      const prevOp = ctx.globalCompositeOperation;
      ctx.globalCompositeOperation = 'lighter';
      for (const [cx, cy] of lights) {
        // 统一相位的轻微呼吸（1±0.06），所有光源同拍，不再是各自随机闪
        const pulse = 1 + 0.06 * Math.sin(phase * Math.PI * 2);
        const r = 110 * z * pulse;
        const g = ctx.createRadialGradient(cx, cy, 0, cx, cy, r);
        g.addColorStop(0, `rgba(255,170,60,${(f.meta.night * 0.38 * pulse).toFixed(3)})`);
        g.addColorStop(1, 'rgba(255,170,60,0)');
        ctx.fillStyle = g;
        ctx.fillRect(cx - r, cy - r, r * 2, r * 2);
      }
      ctx.globalCompositeOperation = prevOp || 'source-over';
    }
    this.drawClimateLayer(ctx, f, W, H, z, phase);

    // 5) 小地图（窄屏也不越界）
    const mmX = Math.max(8, W - 140), mmY = 44;
    ctx.putImageData(this.ensureMinimap(f), mmX, mmY);
    ctx.strokeStyle = 'rgba(200,200,210,.7)';
    ctx.strokeRect(mmX, mmY, 128, 128);
    ctx.fillStyle = 'rgba(255,240,120,.85)';
    for (const [ax, ay] of f.dots) ctx.fillRect(mmX + Math.floor(ax / 2), mmY + Math.floor(ay / 2), 1, 1);
    ctx.strokeStyle = 'rgba(255,255,255,.8)';
    ctx.strokeRect(mmX + f.view.x0 / 2, mmY + f.view.y0 / 2,
      Math.max(2, (f.view.x1 - f.view.x0) / 2), Math.max(2, (f.view.y1 - f.view.y0) / 2));
    // 全局大陆上的殖民据点：旗帜色方块 + 当前据点的白色外环
    const cols = f.colonies && f.colonies.list;
    if (cols) for (const c of cols) {
      const px = mmX + Math.floor(c.x / 2), py = mmY + Math.floor(c.y / 2);
      ctx.fillStyle = `#${(c.tint >>> 0 & 0xffffff).toString(16).padStart(6, '0')}`;
      ctx.fillRect(px - 2, py - 2, 5, 5);
      if (c.id === (f.colonies.active ?? -1)) {
        ctx.strokeStyle = 'rgba(255,255,255,.95)';
        ctx.strokeRect(px - 4, py - 4, 9, 9);
      }
    }

    // 6) HUD（窄屏两行，避免文字挤成一团）
    ctx.fillStyle = 'rgba(14,16,22,.85)';
    ctx.fillRect(0, 0, W, W < 560 ? 44 : 32);
    const m = f.meta;
    const font = (px) => `${px}px "WenQuanYi Micro Hei", "Microsoft YaHei", sans-serif`;
    ctx.font = font(W < 560 ? 12 : 14);
    ctx.fillStyle = '#ebebf0';
    if (W < 560) {
      ctx.fillText(`人口 ${m.pop} · 第${m.day}天 ${m.clock} · 幸福 ${m.happy.toFixed(0)}%${m.paused ? ' · 暂停' : ''}`, 10, 17);
      ctx.font = font(11);
      ctx.fillStyle = '#a0a5b4';
      ctx.fillText(`食物 ${m.food}  木材 ${m.wood}  石料 ${m.stone} · ×${m.speed}`, 10, 35);
    } else {
      ctx.fillText(`人口 ${m.pop} · 第${m.day}天 ${m.clock} · 食物 ${m.food}  木材 ${m.wood}  石料 ${m.stone} · 幸福 ${m.happy.toFixed(0)}% · 速度 ×${m.speed}${m.paused ? ' · 已暂停' : ''}`, 12, 21);
      ctx.font = font(12);
      ctx.fillStyle = '#a0a5b4';
      ctx.fillText('H 帮助 · F3 调试 · G 统计图', W - 210, 20);
    }

    // 选中面板（窄屏自适应宽度）
    const pw = Math.min(252, W - 24), barW = pw - 28;
    const panelY = H - (W < 560 ? 172 : 196), panelH = (W < 560 ? 160 : 184);
    if (f.sel) {
      ctx.fillStyle = 'rgba(14,16,22,.9)';
      ctx.fillRect(12, panelY, pw, panelH);
      ctx.strokeStyle = '#5a5f6e';
      ctx.strokeRect(12, panelY, pw, panelH);
      ctx.font = font(14);
      ctx.fillStyle = '#ffe678';
      ctx.fillText(f.sel.title, 24, panelY + 22);
      ctx.font = font(12);
      ctx.fillStyle = '#aaafbe';
      ctx.fillText(f.sel.sub, 24, panelY + 44);
      const names = ['饥饿', '口渴', '疲劳', '健康', '幸福'];
      const colors = ['#e69632', '#4696e6', '#a078dc', '#5ac85a', '#f0c83c'];
      for (let k = 0; k < 5; k++) {
        const y = panelY + 62 + k * 22;
        ctx.fillStyle = '#1e2028'; ctx.fillRect(24, y, barW, 11);
        ctx.fillStyle = colors[k]; ctx.fillRect(24, y, barW * Math.max(0, Math.min(1, f.sel.bars[k])), 11);
        ctx.fillStyle = '#ebebeb'; ctx.font = font(11);
        ctx.fillText(`${names[k]} ${(f.sel.bars[k] * 100).toFixed(0)}`, 28, y + 10);
      }
      ctx.fillStyle = '#8c91a0';
      ctx.fillText('F 跟随 · Esc 取消', 24, panelY + panelH - 12);
    }

    // 事件日志（宽屏固定右侧；窄屏有选中面板时让位）
    if (!f.sel || W >= 560) {
      const logX = Math.max(8, W - Math.min(372, W - 16));
      let ly2 = H - 14, shown = 0;
      ctx.font = font(W < 560 ? 11 : 12);
      const maxLines = W < 560 ? 2 : 6;
      for (let i = f.log.length - 1; i >= 0 && shown < maxLines; i--, shown++) {
        ctx.fillStyle = '#d2d4dc';
        ctx.fillText(f.log[i], logX, ly2);
        ly2 -= 18;
      }
    }

    // 时间天数卡：第几天 / 时刻 / 昼夜阶段与进度 / 累计运行天数
    const tx = W < 560 ? 8 : 12, ty = W < 560 ? 62 : 58;
    const tw = W < 560 ? 172 : 196, th = W < 560 ? 58 : 64;
    ctx.fillStyle = 'rgba(14,16,22,.88)';
    ctx.fillRect(tx, ty, tw, th);
    ctx.strokeStyle = '#3a4154';
    ctx.strokeRect(tx, ty, tw, th);
    ctx.font = font(W < 560 ? 15 : 17);
    ctx.fillStyle = '#ffe678';
    ctx.fillText(`第 ${m.day ?? 1} 天`, tx + 9, ty + 22);
    ctx.font = font(W < 560 ? 13 : 15);
    ctx.fillStyle = '#e7e9f0';
    ctx.fillText(m.clock || '00:00', tx + tw - (W < 560 ? 56 : 62), ty + 22);
    ctx.font = font(11);
    ctx.fillStyle = '#9ad6c8';
    ctx.fillText(`${m.phaseName || '白天'} · 已运行 ${(m.elapsedDays ?? 0).toFixed(1)} 天 · ×${m.speed ?? 1}`,
                 tx + 9, ty + 38);
    const dayBarW = tw - 18;
    ctx.fillStyle = '#232a3c';
    ctx.fillRect(tx + 9, ty + th - 14, dayBarW, 5);
    // 昼段用暖色、夜段用冷色，进度游标为当前时刻
    ctx.fillStyle = '#e8b45c';
    ctx.fillRect(tx + 9, ty + th - 14, dayBarW * 0.72, 5);
    ctx.fillStyle = '#3c4b80';
    ctx.fillRect(tx + 9 + dayBarW * 0.72, ty + th - 14, dayBarW * 0.28, 5);
    const cur = Math.max(0, Math.min(1, m.dayFrac ?? 0));
    ctx.fillStyle = '#ffffff';
    ctx.fillRect(tx + 9 + dayBarW * cur - 1, ty + th - 16, 2, 9);

    // 议事状态行：商量出的共识、剩余时间与长者统计
    const decreeNames = ['无决议', '优先采石', '优先伐木', '优先捕鱼', '扩建房屋', '休养生息'];
    const dName = decreeNames[m.decree ?? 0] || '无决议';
    ctx.font = font(W < 560 ? 10 : 12);
    ctx.fillStyle = '#9ad6c8';
    const council = `议事 ${dName}${m.decree ? ` · 剩 ${Math.max(0, m.decreeRemain ?? 0).toFixed(0)}s` : ''}`
      + ` · 长者 ${m.elders ?? 0} · 开会 ${m.meetings ?? 0} 次`;
    // 宽屏放在时间卡右侧同一水平线；窄屏放在 HUD 条与时间卡之间
    const cx0 = W < 560 ? 8 : tx + tw + 12, cy0 = W < 560 ? 54 : ty + 18;
    ctx.fillStyle = 'rgba(14,16,22,.82)';
    ctx.fillRect(cx0 - 5, cy0 - 13, W < 560 ? W - 16 : 430, 19);
    ctx.fillStyle = '#9ad6c8';
    ctx.fillText(council, cx0, cy0);

    // 全局大陆 + 据点：当前聚焦的殖民地、数量与活动半径
    const cl = f.colonies && f.colonies.list;
    const colCur = cl && cl.find(c => c.id === (f.colonies.active ?? 0));
    if (cl) {
      const colY = W < 560 ? 130 : ty + th + 16;
      const colX = W < 560 ? 8 : tx;
      ctx.font = font(W < 560 ? 10 : 12);
      ctx.fillStyle = 'rgba(14,16,22,.82)';
      ctx.fillRect(colX - 5, colY - 13, W < 560 ? W - 16 : tw + 4, 19);
      ctx.fillStyle = '#ffe678';
      ctx.fillText(`殖民地 ${colCur ? colCur.name : '—'} · ${cl.length}/${f.colonies.max}`
                   + (colCur ? ` · 人口 ${colCur.pop}` : '') + ` · 半径 ${f.colonies.radius}`, colX, colY);
    }
    // 季节 / 年份 / 天气 / 商队：与气候粒子同源的 meta 字段
    {
      const wY = W < 560 ? 148 : ty + th + 38, wX = W < 560 ? 8 : tx;
      ctx.font = font(W < 560 ? 10 : 12);
      ctx.fillStyle = 'rgba(14,16,22,.82)';
      ctx.fillRect(wX - 5, wY - 13, W < 560 ? W - 16 : tw + 130, 19);
      ctx.fillStyle = '#9ad6c8';
      ctx.fillText(`第${m.year ?? 1}年 ${m.seasonName ?? '春'}季 · ${m.weatherName ?? '晴'}`
        + ` · 在途商队 ${m.caravans ?? 0} · 成交 ${m.tradeDeals ?? 0}`, wX, wY);
    }

    const dbgY = W < 560 ? 178 : 196;
    if (m.showDebug) {
      ctx.fillStyle = 'rgba(10,12,20,.85)';
      ctx.fillRect(8, dbgY - 15, W < 560 ? W - 16 : 440, 68);
      ctx.font = '12px monospace';
      ctx.fillStyle = '#8ce68c';
      ctx.fillText(`FPS ${m.fps.toFixed(0)} · 帧 ${m.frameMs.toFixed(2)}ms · 模拟 ${m.tickMs.toFixed(2)}ms/tick`, 12, dbgY);
      ctx.fillText(`人口 ${m.pop} · AI评估 ${m.evals}/tick · 寻路队列 ${m.queue} · 扩展 ${m.exp}`, 12, dbgY + 16);
      ctx.fillText(`相机 (${f.view.camX.toFixed(0)},${f.view.camY.toFixed(0)}) ×${z} · 修复 ${m.repairs ?? 0}`, 12, dbgY + 32);
      if (anim) {
        const st = anim.stats();
        ctx.fillText(`动画 ${st.fps.toFixed(0)}fps · 绘制 ${st.rendered} · 跳过 ${st.skipped} · 插值 ${st.tracked}`, 12, dbgY + 48);
      }
    }
    if (m.paused) {
      ctx.font = font(14);
      ctx.fillStyle = '#ffe678';
      ctx.fillText('‖ 已暂停 —— 空格继续', Math.max(8, W / 2 - 90), dbgY - 6);
    }
    if (m.showCharts) drawCharts(ctx, f, W, H);
    if (m.showHelp) this.help(W, H);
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

  help(W, H) {
    const ctx = this.ctx;
    const pw = Math.min(560, W - 24), ph = Math.min(420, H - 24);
    const x0 = (W - pw) / 2, y0 = (H - ph) / 2;
    const small = W < 560;
    const font = (p) => `${p}px "WenQuanYi Micro Hei", sans-serif`;
    ctx.fillStyle = 'rgba(10,12,18,.92)';
    ctx.fillRect(x0, y0, pw, ph);
    ctx.strokeStyle = '#787d8c';
    ctx.strokeRect(x0, y0, pw, ph);
    ctx.font = font(small ? 13 : 14);
    ctx.fillStyle = '#ffe678';
    ctx.fillText('操作说明', x0 + (small ? 14 : pw / 2 - 36), y0 + 28);
    const lines = [
      'WASD / 方向键 —— 平移        拖拽 —— 平移',
      '+ / - / 滚轮 / 双指捏合 —— 缩放',
      '点按 —— 选择居民    F —— 跟随',
      '空格 —— 暂停 / 继续    1/2/3 —— 速度',
      'F5 保存 · F9 载入 · N 新世界',
      'F3 调试 · G / F2 统计图 · F12 截图 · H 关闭帮助',
      '', '居民有饥饿 / 口渴 / 疲劳 / 健康 / 幸福五项需求，',
      '由效用 AI 驱动 14 种行为：采果、饮水、睡眠、',
      '社交、伐木、采石、建屋、钓鱼、闲逛、议事……',
      '', '8 种外观模型，居民会衰老、变为长者直至寿终；',
      '多人聚在一起商量后形成短期决议，影响全员劳动倾向。',
      'G / F2 看统计图：人口、库存、幸福与行为分布；',
      '世界是一整片大陆，殖民地只是半径有限的据点。',
      '「建据点」后点地图选址，「切据点」轮换聚焦；',
      '小地图彩色方块标出各据点，白框是当前焦点。',
      '16 天为一年，春夏秋冬各 4 天；天气每日变化，',
      '雨雪风暴拖慢行程、影响心情与浆果树木生长。',
      '多个据点间会派出商队，以粮换回木石；',
      '背货包的「商」字小人就是在途商队。',
      '后端开放 /api/* 只读查询接口，/api/openapi.json 列出清单。'
    ];
    const gap = Math.min(26, (ph - 46) / lines.length);
    ctx.font = font(small ? 10 : 12);
    ctx.fillStyle = '#dcdee6';
    for (let i = 0; i < lines.length; i++)
      ctx.fillText(lines[i], x0 + (small ? 14 : 24), y0 + 52 + i * gap);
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

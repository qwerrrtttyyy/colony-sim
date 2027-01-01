// ============================================================
// charts.js —— 统计图（Canvas 2D 自绘，无第三方图表库）
//
// 数据源为帧里的 history 通道：核心侧按 HISTORY_SAMPLE_TICKS 采样，
// 离线快照、HTTP 轮询、WebSocket 差分帧走同一份实现。
// 画布背景与标题由 DOM 抽屉提供，这里只画卡片式子图。
// ============================================================

const FONT = (p, w = 400) => `${w} ${p}px "HarmonyOS Sans SC", "PingFang SC", "Microsoft YaHei", "WenQuanYi Micro Hei", sans-serif`;
const C = {
  grid: 'rgba(160,178,214,.10)', axis: '#7c8aa6', text: '#e4ebfa', dim: '#8d9cba',
  title: '#ffc861', card: 'rgba(255,255,255,.028)', edge: 'rgba(148,178,226,.13)',
  pop: '#6ee0c0', elder: '#e8c46a', hut: '#8fa8e8',
  food: '#ffc861', wood: '#7fdca0', stone: '#a9b8d8',
  happy: '#b9a4ff', bar: '#6aa8e0'
};
const BEH_NAMES = ['发呆', '闲逛', '采果', '吃粮', '饮水', '露宿', '回屋', '社交',
                   '伐木', '采石', '建屋', '钓鱼', '养伤', '议事', '生育'];

// 全部绘图 API 都提供无头 mock ctx 的降级路径：离线回归仍能覆盖绘制分支
function roundRect(ctx, x, y, w, h, r) {
  ctx.beginPath();
  if (ctx.roundRect) { ctx.roundRect(x, y, w, h, r); return; }
  if (ctx.rect) { ctx.rect(x, y, w, h); return; }
  ctx.moveTo(x + r, y); ctx.lineTo(x + w - r, y);
  ctx.lineTo(x + w, y + r); ctx.lineTo(x + w, y + h - r);
  ctx.lineTo(x + w - r, y + h); ctx.lineTo(x + r, y + h);
  ctx.lineTo(x, y + h - r); ctx.lineTo(x, y + r);
  ctx.closePath();
}
function areaFill(ctx, y0, y1, color) {
  if (!ctx.createLinearGradient) return color + '22';
  const g = ctx.createLinearGradient(0, y0, 0, y1);
  g.addColorStop(0, color + '38'); g.addColorStop(1, color + '00');
  return g;
}
function dot(ctx, x, y, r, color) {
  ctx.fillStyle = color;
  if (ctx.arc) { ctx.beginPath(); ctx.arc(x, y, r, 0, Math.PI * 2); ctx.fill(); }
  else if (ctx.fillRect) ctx.fillRect(x - r, y - r, r * 2, r * 2);
}
function card(ctx, x, y, w, h, title) {
  roundRect(ctx, x, y, w, h, 11);
  ctx.fillStyle = C.card; ctx.fill();
  ctx.strokeStyle = C.edge; ctx.lineWidth = 1; ctx.stroke();
  ctx.font = FONT(11, 600);
  ctx.fillStyle = C.title;
  ctx.fillText(title, x + 13, y + 20);
}

function series(ctx, x, y, w, h, samples, defs, title, opt = {}) {
  card(ctx, x, y, w, h, title);
  const px = x + 38, py = y + 32, pw = w - 52, ph = h - 62;
  ctx.strokeStyle = C.grid; ctx.lineWidth = 1;
  for (let k = 0; k <= 4; k++) {
    const gy = py + ph * k / 4;
    ctx.beginPath(); ctx.moveTo(px, gy); ctx.lineTo(px + pw, gy); ctx.stroke();
  }
  ctx.font = FONT(9); ctx.fillStyle = C.axis;
  let max = opt.max ?? 1;
  if (!opt.max) {
    for (const s of samples) for (const d of defs) max = Math.max(max, s[d.i]);
    max = Math.ceil(max * 1.12) || 1;
  }
  ctx.fillText(String(max), x + 8, py + 4);
  ctx.fillText('0', x + 8, py + ph + 3);
  if (!samples.length) {
    ctx.font = FONT(11); ctx.fillStyle = C.dim;
    ctx.fillText('等待采样数据…', px + 10, py + ph / 2);
    return;
  }
  const X = (i) => px + (samples.length === 1 ? pw : pw * i / (samples.length - 1));
  const Y = (v) => py + ph - ph * Math.max(0, Math.min(1, v / max));
  for (const d of defs) {
    // 面积渐变：让折线更像游戏内的数据面板，而不是裸线条
    const g = areaFill(ctx, py, py + ph, d.c);
    ctx.beginPath();
    ctx.moveTo(X(0), py + ph);
    for (let i = 0; i < samples.length; i++) ctx.lineTo(X(i), Y(samples[i][d.i]));
    ctx.lineTo(X(samples.length - 1), py + ph);
    ctx.closePath(); ctx.fillStyle = g; ctx.fill();
    ctx.beginPath();
    for (let i = 0; i < samples.length; i++) {
      const xx = X(i), yy = Y(samples[i][d.i]);
      if (i === 0) ctx.moveTo(xx, yy); else ctx.lineTo(xx, yy);
    }
    ctx.strokeStyle = d.c; ctx.lineWidth = 2; ctx.lineJoin = 'round'; ctx.stroke();
    const last = samples[samples.length - 1];
    dot(ctx, X(samples.length - 1), Y(last[d.i]), 2.6, d.c);
  }
  // 图例
  ctx.font = FONT(9);
  let lx = px;
  for (const d of defs) {
    roundRect(ctx, lx, y + h - 13, 7, 7, 2);
    ctx.fillStyle = d.c; ctx.fill();
    ctx.fillStyle = C.text; ctx.fillText(d.n, lx + 11, y + h - 6);
    lx += 20 + d.n.length * 10;
  }
}

function bars(ctx, x, y, w, h, values, names) {
  card(ctx, x, y, w, h, '当前行为分布');
  const px = x + 14, py = y + 32, pw = w - 28, ph = h - 66;
  const n = values.length || 1;
  let max = 1;
  for (const v of values) max = Math.max(max, v);
  const bw = pw / n;
  ctx.strokeStyle = C.grid;
  ctx.beginPath(); ctx.moveTo(px, py + ph); ctx.lineTo(px + pw, py + ph); ctx.stroke();
  for (let i = 0; i < n; i++) {
    const bh = ph * values[i] / max;
    const bx = px + i * bw + 2, by = py + ph - bh;
    const g = areaFill(ctx, by, py + ph, '#8ec8ff');
    ctx.fillStyle = g;
    roundRect(ctx, bx, by, Math.max(1, bw - 4), Math.max(1, bh), 3);
    ctx.fill();
    // 隔一个显示单字标签，14 类行为不再挤成一团
    if (i % 2 === 0 && names[i]) {
      ctx.font = FONT(9); ctx.fillStyle = C.dim;
      ctx.fillText(names[i][0], bx, py + ph + 14);
    }
  }
}

// 主入口：由 ui.js 在抽屉 canvas 上调用；history 为 null 时显示空态
export function drawCharts(ctx, f, W, H) {
  const h = f.history;
  const samples = (h && h.samples) || [];
  const m = f.meta || {};
  const small = W < 560;
  if (ctx.clearRect) ctx.clearRect(0, 0, W, H);
  ctx.font = FONT(10); ctx.fillStyle = C.dim;
  ctx.fillText(`采样 ${samples.length} 点 · 间隔 ${h ? h.interval.toFixed(1) : '-'}s · G / F2 关闭`, 4, 14);
  const top = 26;
  if (small) {
    const ch = (H - top - 26) / 3;
    series(ctx, 0, top, W, ch - 6, samples,
      [{ i: 2, n: '人口', c: C.pop }, { i: 3, n: '长者', c: C.elder }], '人口 / 长者');
    series(ctx, 0, top + ch, W, ch - 6, samples,
      [{ i: 5, n: '食物', c: C.food }, { i: 6, n: '木材', c: C.wood },
       { i: 7, n: '石料', c: C.stone }], '库存趋势');
    series(ctx, 0, top + ch * 2, W, ch - 6, samples,
      [{ i: 8, n: '幸福', c: C.happy }], '幸福度（0-100）', { max: 100 });
  } else {
    const gap = 12, cw = (W - gap) / 2, ch = (H - top - 30 - gap) / 2;
    const A = [0, top], B = [cw + gap, top];
    const Cc = [0, top + ch + gap], D = [cw + gap, top + ch + gap];
    series(ctx, ...A, cw, ch, samples,
      [{ i: 2, n: '人口', c: C.pop }, { i: 3, n: '长者', c: C.elder },
       { i: 4, n: '房屋', c: C.hut }], '人口 / 长者 / 房屋');
    series(ctx, ...B, cw, ch, samples,
      [{ i: 5, n: '食物', c: C.food }, { i: 6, n: '木材', c: C.wood },
       { i: 7, n: '石料', c: C.stone }], '库存趋势');
    series(ctx, ...Cc, cw, ch, samples,
      [{ i: 8, n: '幸福', c: C.happy }], '幸福度（0-100）', { max: 100 });
    bars(ctx, ...D, cw, ch, samples.length ? samples[samples.length - 1][15] : [], BEH_NAMES);
  }
  // 底部摘要
  ctx.font = FONT(10); ctx.fillStyle = '#a8e0d0';
  ctx.fillText(`${m.dateLabel || '第 1 天'} · ${m.phaseName || '白天'} · ` +
    `${m.seasonName ?? '春'}季 · ${m.weatherName ?? '晴'} · 殖民地 ${f.colonies?.count ?? 1}/${f.colonies?.max ?? 24} · ` +
    `商队成交 ${m.tradeDeals ?? 0} · 累计议事 ${m.meetings ?? 0} 次 · 死亡 ${m.deaths ?? 0} · 决议 ${m.decree ? '生效中' : '无'}`,
    4, H - 6);
}

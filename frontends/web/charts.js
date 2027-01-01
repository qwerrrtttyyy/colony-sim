// ============================================================
// charts.js —— 统计图（Canvas 2D 自绘，无第三方图表库）
//
// 数据源为帧里的 history 通道：核心侧按 HISTORY_SAMPLE_TICKS 采样，
// 离线快照、HTTP 轮询、WebSocket 差分帧走同一份实现。
// ============================================================

const FONT = (p) => `${p}px "WenQuanYi Micro Hei", "Microsoft YaHei", sans-serif`;
const COLORS = {
  grid: 'rgba(160,170,195,.16)', axis: '#8c93a8', text: '#d8dce8', dim: '#9aa1b5',
  pop: '#6fd3a0', elder: '#e8c46a', hut: '#8fa8e8',
  food: '#e69632', wood: '#5ac85a', stone: '#a0a8c0',
  happy: '#f0c83c', bar: '#6aa8e0'
};
const BEH_NAMES = ['发呆', '闲逛', '采果', '吃粮', '饮水', '露宿', '回屋', '社交',
                   '伐木', '采石', '建屋', '钓鱼', '养伤', '议事'];

function panel(ctx, x, y, w, h, title) {
  ctx.fillStyle = 'rgba(18,22,34,.92)';
  ctx.fillRect(x, y, w, h);
  ctx.strokeStyle = '#3a4154';
  ctx.strokeRect(x, y, w, h);
  ctx.font = FONT(11);
  ctx.fillStyle = '#ffe678';
  ctx.fillText(title, x + 10, y + 16);
}

function series(ctx, x, y, w, h, samples, defs, opt = {}) {
  const px = x + 34, py = y + 22, pw = w - 46, ph = h - 40;
  if (opt.title) {
    ctx.font = FONT(11);
    ctx.fillStyle = '#ffe678';
    ctx.fillText(opt.title, px, y + 16);
  }
  ctx.strokeStyle = COLORS.grid;
  ctx.lineWidth = 1;
  for (let k = 0; k <= 4; k++) {
    const gy = py + ph * k / 4;
    ctx.beginPath(); ctx.moveTo(px, gy); ctx.lineTo(px + pw, gy); ctx.stroke();
  }
  if (!samples.length) {
    ctx.font = FONT(11); ctx.fillStyle = COLORS.dim;
    ctx.fillText('等待采样数据…', px + 8, py + ph / 2);
    return;
  }
  let max = opt.max ?? (opt.min ?? 1);
  if (!opt.max) {
    for (const s of samples)
      for (const d of defs) max = Math.max(max, s[d.i]);
    max = Math.ceil(max * 1.12) || 1;
  }
  const base = opt.zeroBased === false ? 0 : 0;
  const X = (i) => px + (samples.length === 1 ? pw : pw * i / (samples.length - 1));
  const Y = (v) => py + ph - ph * (v - base) / (max - base);
  ctx.font = FONT(9);
  ctx.fillStyle = COLORS.axis;
  ctx.fillText(String(max), x + 4, py + 4);
  ctx.fillText('0', x + 4, py + ph + 3);
  for (const d of defs) {
    ctx.strokeStyle = d.c; ctx.lineWidth = 2;
    ctx.beginPath();
    for (let i = 0; i < samples.length; i++) {
      const xx = X(i), yy = Y(samples[i][d.i]);
      if (i === 0) ctx.moveTo(xx, yy); else ctx.lineTo(xx, yy);
    }
    ctx.stroke();
    // 末点标记
    const last = samples[samples.length - 1];
    ctx.fillStyle = d.c;
    ctx.fillRect(X(samples.length - 1) - 2, Y(last[d.i]) - 2, 4, 4);
  }
  let lx = px + 2;
  for (const d of defs) {
    ctx.fillStyle = d.c; ctx.fillRect(lx, y + h - 11, 8, 3);
    ctx.fillStyle = COLORS.text;
    ctx.fillText(d.n, lx + 11, y + h - 6);
    lx += 14 + d.n.length * 11;
  }
}

function bars(ctx, x, y, w, h, values, names, color) {
  const px = x + 12, py = y + 24, pw = w - 24, ph = h - 42;
  const n = values.length || 1;
  let max = 1;
  for (const v of values) max = Math.max(max, v);
  const bw = pw / n;
  ctx.font = FONT(8);
  for (let i = 0; i < n; i++) {
    const bh = ph * values[i] / max;
    ctx.fillStyle = color;
    ctx.fillRect(px + i * bw + 1, py + ph - bh, Math.max(1, bw - 2), bh);
    if (n <= 16) {
      ctx.fillStyle = COLORS.dim;
      const label = names[i] || String(i);
      ctx.fillText(label.slice(0, 2), px + i * bw + 1, py + ph + 11);
    }
  }
  ctx.strokeStyle = COLORS.grid;
  ctx.beginPath(); ctx.moveTo(px, py + ph); ctx.lineTo(px + pw, py + ph); ctx.stroke();
}

// 主入口：在 render() 末尾调用；history 为 null 时显示空态提示
export function drawCharts(ctx, f, W, H) {
  const small = W < 560;
  const pw = Math.min(small ? W - 16 : 760, W - 16);
  const ph = Math.min(small ? H - 100 : 520, H - 60);
  const x0 = (W - pw) / 2, y0 = (H - ph) / 2;
  const h = f.history;
  ctx.save();
  ctx.fillStyle = 'rgba(6,8,14,.72)';
  ctx.fillRect(0, 0, W, H);
  ctx.fillStyle = '#121622';
  ctx.fillRect(x0, y0, pw, ph);
  ctx.strokeStyle = '#5a6070';
  ctx.strokeRect(x0, y0, pw, ph);
  ctx.font = FONT(small ? 13 : 15);
  ctx.fillStyle = '#ffe678';
  ctx.fillText('殖民地统计图', x0 + 14, y0 + 24);
  ctx.font = FONT(small ? 10 : 11);
  ctx.fillStyle = '#9aa1b5';
  ctx.fillText(`采样 ${h ? h.count : 0} 点 · 间隔 ${h ? h.interval.toFixed(1) : '-'}s · G / F2 关闭`,
               x0 + 118, y0 + 24);

  const samples = (h && h.samples) || [];
  const m = f.meta || {};
  const inner = pw - 28;
  if (small) {
    const ch = (ph - 70) / 3;
    series(ctx, x0 + 14, y0 + 34, inner, ch, samples,
      [{ i: 2, n: '人口', c: COLORS.pop }, { i: 3, n: '长者', c: COLORS.elder }],
      { title: '人口 / 长者' });
    series(ctx, x0 + 14, y0 + 40 + ch, inner, ch, samples,
      [{ i: 5, n: '食物', c: COLORS.food }, { i: 6, n: '木材', c: COLORS.wood },
       { i: 7, n: '石料', c: COLORS.stone }], { title: '库存趋势' });
    series(ctx, x0 + 14, y0 + 46 + ch * 2, inner, ch, samples,
      [{ i: 8, n: '幸福', c: COLORS.happy }], { max: 100, title: '幸福度（0-100）' });
  } else {
    const cw = inner / 2 - 8, ch = (ph - 88) / 2;
    const A = [x0 + 14, y0 + 34], B = [x0 + 22 + cw, y0 + 34];
    const C = [x0 + 14, y0 + 42 + ch], D = [x0 + 22 + cw, y0 + 42 + ch];
    panel(ctx, A[0], A[1], cw, ch, '人口 / 长者 / 房屋');
    series(ctx, A[0], A[1], cw, ch, samples,
      [{ i: 2, n: '人口', c: COLORS.pop }, { i: 3, n: '长者', c: COLORS.elder },
       { i: 4, n: '房屋', c: COLORS.hut }]);
    panel(ctx, B[0], B[1], cw, ch, '库存趋势');
    series(ctx, B[0], B[1], cw, ch, samples,
      [{ i: 5, n: '食物', c: COLORS.food }, { i: 6, n: '木材', c: COLORS.wood },
       { i: 7, n: '石料', c: COLORS.stone }]);
    panel(ctx, C[0], C[1], cw, ch, '幸福度（0-100）');
    series(ctx, C[0], C[1], cw, ch, samples,
      [{ i: 8, n: '幸福', c: COLORS.happy }], { max: 100 });
    panel(ctx, D[0], D[1], cw, ch, '当前行为分布');
    const last = samples.length ? samples[samples.length - 1][15] : [];
    bars(ctx, D[0], D[1], cw, ch, last, BEH_NAMES, COLORS.bar);
    // 底部摘要条
    ctx.font = FONT(11);
    ctx.fillStyle = '#a8e0d0';
    ctx.fillText(`${m.dateLabel || '第 1 天'} · ${m.phaseName || '白天'} · ` +
      `${m.seasonName ?? '春'}季 · ${m.weatherName ?? '晴'} · 殖民地 ${f.colonies?.count ?? (samples.length ? samples[samples.length-1][12] : 1)}/${f.colonies?.max ?? 24} · ` +
      `商队成交 ${m.tradeDeals ?? 0} · ` +
      `累计议事 ${m.meetings ?? 0} 次 · 死亡 ${m.deaths ?? 0} · 决议 ${m.decree ? '生效中' : '无'}`,
      x0 + 16, y0 + ph - 14);
  }
  ctx.restore();
}

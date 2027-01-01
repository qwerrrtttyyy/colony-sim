// ============================================================
// perfbench.mjs —— 浏览器前端 JS 侧帧成本基准
//
// 用 mock Canvas 跑真实 render()/AnimationDirector 路径，统计每帧 JS 耗时。
// 用途：验证「100fps 帧预算（10ms）」在 JS 侧的余量，以及优化前后对比。
// 注意：mock ctx 不含真实光栅化成本，不能等同于真机帧率。
// 用法: node tools/perfbench.mjs [frame.json] [帧数]
// ============================================================
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { performance } from 'node:perf_hooks';
import { CanvasFrontendPlugin } from '../frontends/web/canvas-renderer.js';
import { AnimationDirector } from '../frontends/web/animation.js';

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, '..');
const path = process.argv[2] || join(root, 'frontends/web/frame.json');
const N = Number(process.argv[3]) || 600;

function mockCtx(withDrawImage = true) {
  const noop = () => {};
  return {
    imageSmoothingEnabled: false, fillStyle: '', strokeStyle: '', lineWidth: 1, font: '',
    globalAlpha: 1, globalCompositeOperation: 'source-over',
    fillRect: noop, strokeRect: noop, beginPath: noop, moveTo: noop, lineTo: noop,
    closePath: noop, ellipse: noop, fill: noop, stroke: noop, fillText: noop,
    translate: noop, scale: noop, save: noop, restore: noop,
    createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: noop,
    createRadialGradient: () => ({ addColorStop: noop }),
    drawImage: noop, setTransform: noop
  };
}

const frame = JSON.parse(readFileSync(path, 'utf8'));
const ctx = mockCtx();
const canvas = { width: 0, height: 0, getContext: () => ctx };
const r = CanvasFrontendPlugin.create(canvas, ctx);
r.resize(1280, 760);
const anim = new AnimationDirector({ fps: 100 });
anim.setContinuous(true);
anim.accept(frame.sprites);

// 预热，排除 JIT / 瓦片层烘焙 / 精灵图集烘焙的一次性成本
for (let i = 0; i < 30; i++) r.render(frame, { alpha: 0.5, phase: 0.3, changed: true, fps: 100,
                                               position: (s) => [s[0], s[1]], stats: () => ({}) });

const samples = new Float64Array(N);
for (let i = 0; i < N; i++) {
  const phase = (i / 60) % 1;
  const st = { alpha: 0.5, phase, changed: true, fps: 100,
               position: (s) => [s[0], s[1]], stats: () => ({}) };
  const t0 = performance.now();
  r.render(frame, st);
  samples[i] = performance.now() - t0;
}
samples.sort();
const q = (p) => samples[Math.floor((samples.length - 1) * p)];
const mean = samples.reduce((a, b) => a + b, 0) / N;
console.log(`帧样本 ${N} · 精灵 ${frame.sprites.length} · 视口 ${frame.view.w}×${frame.view.h}`);
console.log(`render(): mean ${mean.toFixed(3)}ms · P50 ${q(0.5).toFixed(3)}ms · `
          + `P95 ${q(0.95).toFixed(3)}ms · P99 ${q(0.99).toFixed(3)}ms`);
console.log(`100fps 预算 10.000ms → JS 侧余量 ${(10 - q(0.95)).toFixed(3)}ms（P95）`);
console.log(`理论上限 ${(1000 / Math.max(0.001, q(0.95))).toFixed(0)} fps（仅 JS，不含光栅化）`);

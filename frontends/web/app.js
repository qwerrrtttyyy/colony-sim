// ============================================================
// app.js —— 浏览器前端装配层（前后端结构）
//  帧源插件 × 渲染插件 × 输入命令，三者互不感知具体实现
//
// v0.0.1.alpha.1：设备像素比、pointer/触摸与捏合、诚实的交互状态、
//  首帧视口推送、滚轮限流保护、服务端错误提示。
// ============================================================
import { CMD } from './palette.js';
import { FrameSourceRegistry, WebSocketFrameSource, RemoteFrameSource, JsonFileFrameSource } from './frame-source.js';
import { CanvasFrontendPlugin } from './canvas-renderer.js';
import { AnimationDirector } from './animation.js';

const canvas = document.getElementById('view');
const renderer = CanvasFrontendPlugin.create(canvas);
const anim = new AnimationDirector({ fps: 60 });
const sources = new FrameSourceRegistry();
sources.add('ws', 'WebSocket 单连接双向（服务端主动推帧 · 主路径）', WebSocketFrameSource.create);
sources.add('remote', 'HTTP 轮询后端（回退 / 对比路径）', RemoteFrameSource.create);
sources.add('json', '离线快照 frame.json（回放 / 渲染回归夹具）', JsonFileFrameSource.create);

const els = {
  source: document.getElementById('source'),
  status: document.getElementById('status'),
  pause: document.getElementById('pause'),
  zoomIn: document.getElementById('zoomIn'),
  zoomOut: document.getElementById('zoomOut'),
  help: document.getElementById('help'),
  debug: document.getElementById('debug'),
  charts: document.getElementById('charts'),
  found: document.getElementById('found'),
  focus: document.getElementById('focus'),
  ver: document.getElementById('ver')
};
for (const n of sources.names()) {
  const o = document.createElement('option');
  o.value = n; o.textContent = `${n} — ${sources.describe(n)}`;
  els.source.appendChild(o);
}

let src = null, frame = null, last = performance.now(), fps = 60, frameMs = 0;
// 便于回归/分享链接直接指定初始视图（不影响正常游玩）
const viewQ = new URLSearchParams(location.search);
let showHelp = viewQ.get('help') === '1', showDebug = viewQ.get('debug') === '1',
    showCharts = viewQ.get('charts') === '1', statusAt = 0, viewportPushed = false,
    placingColony = false;
function emit(c) { if (src) src.command(c); }
function resize() {
  const r = canvas.getBoundingClientRect();
  const dpr = (typeof devicePixelRatio !== 'undefined') ? devicePixelRatio : 1;
  renderer.resize(Math.max(320, Math.floor(r.width)), Math.max(240, Math.floor(r.height)), dpr);
  // 在线帧源：等下一帧（其 view 已按新画布算好），避免用旧 frame 与新中心错位闪一下
  if (frame && !(src && src.live)) draw();
}

async function switchSource(name) {
  try {
    if (src && src.close) src.close();
    src = await sources.create(name, { url: 'frame.json' });
    frame = src.frame();
    viewportPushed = false;
    if (frame && frame.sprites) anim.accept(frame.sprites);
    anim.setContinuous(!!src.live);
    updateStatus();
  } catch (e) {
    els.status.textContent = `帧源加载失败：${e.message}`;
    console.error(e);
  }
}
function updateStatus() {
  if (!src) return;
  const extra = src.live ? ` · ${src.desc}` : '';
  els.status.textContent = `帧源 ${els.source.value} · 渲染 ${renderer.name}${extra}`
    + (placingColony ? ' · 选址中：点地图选定新殖民地位置' : '');
}

function draw(animState = null) {
  if (!frame) return;
  const t0 = performance.now();
  frame.meta.fps = fps;
  frame.meta.frameMs = frameMs;
  frame.meta.showHelp = showHelp;
  frame.meta.showDebug = showDebug;
  frame.meta.showCharts = showCharts;
  renderer.render(frame, animState);
  const t1 = performance.now();
  frameMs = t1 - t0;
  fps = fps * 0.9 + (1000 / Math.max(1, t1 - last)) * 0.1;
  last = t1;
  // 按钮文本跟着服务端真实状态走，不再本地假装
  if (els.pause) els.pause.textContent = frame.meta.paused ? '继续' : '暂停';
}

function loop() {
  // 模拟节奏由后端时钟决定；WS 帧源 tick() 为空操作（服务端主动推帧），
  // HTTP 轮询帧源 tick() 内部节流到 ~30Hz，客户端都不推进 tick。
  if (src && src.live) src.tick();
  const cur = src && src.frame();
  if (cur && cur !== frame) {
    frame = cur;
    anim.accept(cur.sprites || []);   // 统一动画时钟接管帧间插值
    anim.markDirty();
  }
  // 动画调度器是唯一绘制节拍：新帧、交互、相位变化都会触发重绘，其余跳过
  const st = anim.tick();
  if (st) draw(st);
  // 首帧到达后再推非对称视口（此前 frame 为 null 会被静默跳过）
  if (!viewportPushed && frame && src && src.live) { viewportPushed = true; pushViewport(); }
  if (src && src.live && performance.now() - statusAt > 1000) { statusAt = performance.now(); updateStatus(); }
  requestAnimationFrame(loop);
}

// ---------- 键盘 → Command（与 SDL 前端同一枚举） ----------
document.addEventListener('keydown', (e) => {
  const k = e.key.toLowerCase();
  const map = {
    ' ': CMD.Pause, '1': CMD.Speed1, '2': CMD.Speed2, '3': CMD.Speed4,
    'f5': CMD.Save, 'f9': CMD.Load, 'n': CMD.NewWorld,
    'h': CMD.ToggleHelp, 'f1': CMD.ToggleHelp, 'f3': CMD.ToggleDebug,
    'f': CMD.Follow, 'escape': CMD.Escape,
    '+': CMD.ZoomIn, '=': CMD.ZoomIn, '-': CMD.ZoomOut
  };
  if (k === 'g' || k === 'f2') {    // 统计图是纯前端本地视图，不走服务端命令
    e.preventDefault();
    toggleCharts();
    return;
  }
  if (k === 'f12') {                 // 截图是纯前端本地副作用，不走服务端命令
    e.preventDefault();
    try {
      const a = document.createElement('a');
      a.download = `colony-${Date.now()}.png`;
      a.href = canvas.toDataURL('image/png');
      a.click();
    } catch (err) { console.warn('截图失败', err); }
    return;
  }
  const t = map[k];
  if (t === undefined) return;
  e.preventDefault();
  if (t === CMD.ToggleHelp) showHelp = !showHelp;
  if (t === CMD.ToggleDebug) showDebug = !showDebug;
  emit({ type: t });
  if (!src?.live) draw();
});

const keys = new Set();
document.addEventListener('keydown', e => keys.add(e.key.toLowerCase()));
document.addEventListener('keyup', e => keys.delete(e.key.toLowerCase()));
setInterval(() => {
  if (!src) return;
  const step = 0.6;
  let dx = 0, dy = 0;
  if (keys.has('w') || keys.has('arrowup')) dy -= step;
  if (keys.has('s') || keys.has('arrowdown')) dy += step;
  if (keys.has('a') || keys.has('arrowleft')) dx -= step;
  if (keys.has('d') || keys.has('arrowright')) dx += step;
  if (!dx && !dy) return;
  emit({ type: CMD.Pan, a: (dx / 32 + dy / 16) * 16, b: (dy / 16 - dx / 32) * 8 });
  if (!src.live) draw();
}, 50);

// ---------- Pointer：鼠标 / 触摸 / 笔统一 ----------
const pointers = new Map();
let drag = null, pinchDist = 0, lastPinch = 0;
function pick(e, r) {
  if (!frame) return;
  const [tx, ty] = renderer.screenToTile(frame, e.clientX - r.left, e.clientY - r.top);
  if (placingColony) {
    emit({ type: CMD.FoundColony, a: Math.floor(tx), b: Math.floor(ty) });
    placingColony = false;
    if (els.found) els.found.textContent = '建据点';
    updateStatus();
  } else emit({ type: CMD.Select, a: tx, b: ty });
  if (!src?.live) draw();
}
canvas.addEventListener('pointerdown', (e) => {
  e.preventDefault();
  if (canvas.setPointerCapture) canvas.setPointerCapture(e.pointerId);
  pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
  if (pointers.size === 1) drag = { x: e.clientX, y: e.clientY, moved: false,
                                     button: e.button, ax: 0, ay: 0 };
  else if (pointers.size === 2) {
    const [a, b] = [...pointers.values()];
    pinchDist = Math.hypot(a.x - b.x, a.y - b.y);
    drag = null;
  }
});
canvas.addEventListener('pointermove', (e) => {
  const p = pointers.get(e.pointerId);
  if (!p) return;
  const dx = e.clientX - p.x, dy = e.clientY - p.y;
  p.x = e.clientX; p.y = e.clientY;
  if (pointers.size >= 2) {
    const [a, b] = [...pointers.values()];
    const d = Math.hypot(a.x - b.x, a.y - b.y);
    const now = performance.now();
    if (Math.abs(d - pinchDist) > 40 && now - lastPinch > 120) {
      emit({ type: d > pinchDist ? CMD.ZoomIn : CMD.ZoomOut });
      pinchDist = d; lastPinch = now;
    }
    return;
  }
  if (!drag) return;
  drag.ax += dx; drag.ay += dy;   // 阈值内的位移先攒着，跨过时一并补发，避免起步跳变
  if (Math.hypot(drag.ax, drag.ay) > 6) drag.moved = true;
  if (drag.moved) {
    emit({ type: CMD.PanPixels, a: -drag.ax, b: -drag.ay, i: frame ? frame.view.zoom : 2 });
    drag.ax = 0; drag.ay = 0;
  }
});
function endPointer(e) {
  const single = pointers.size === 1;
  pointers.delete(e.pointerId);
  if (drag && single && !drag.moved && drag.button === 0) pick(e, canvas.getBoundingClientRect());
  drag = null;
  if (pointers.size < 2) pinchDist = 0;
  if (!src?.live) draw();
}
canvas.addEventListener('pointerup', endPointer);
canvas.addEventListener('pointercancel', endPointer);

let lastWheel = 0;
canvas.addEventListener('wheel', (e) => {
  e.preventDefault();
  const now = performance.now();
  if (now - lastWheel < 80) return;   // 避免连续滚动撞上 60/s 命令限流
  lastWheel = now;
  emit({ type: e.deltaY > 0 ? CMD.ZoomOut : CMD.ZoomIn });
  if (!src?.live) draw();
}, { passive: false });

els.source.addEventListener('change', () => switchSource(els.source.value));
els.pause.addEventListener('click', () => emit({ type: CMD.Pause }));
els.zoomIn.addEventListener('click', () => { emit({ type: CMD.ZoomIn }); if (!src?.live) draw(); });
els.zoomOut.addEventListener('click', () => { emit({ type: CMD.ZoomOut }); if (!src?.live) draw(); });
els.help.addEventListener('click', () => { showHelp = !showHelp; emit({ type: CMD.ToggleHelp }); if (!src?.live) draw(); });
els.debug.addEventListener('click', () => { showDebug = !showDebug; emit({ type: CMD.ToggleDebug }); if (!src?.live) draw(); });
function toggleCharts() { showCharts = !showCharts; anim.markDirty(); if (!src?.live) draw(); }
if (els.charts) els.charts.addEventListener('click', toggleCharts);
if (els.found) els.found.addEventListener('click', () => {
  placingColony = !placingColony;
  els.found.textContent = placingColony ? '取消选址' : '建据点';
  updateStatus();
});
if (els.focus) els.focus.addEventListener('click', () => {
  const list = frame && frame.colonies && frame.colonies.list;
  if (!list || !list.length) return;
  const at = list.findIndex(c => c.id === frame.colonies.active);
  const next = list[(at + 1 + list.length) % list.length];
  emit({ type: CMD.FocusColony, i: next.id });
  if (!src?.live) draw();
});
window.addEventListener('resize', () => { resize(); pushViewport(); });

// 窗口尺寸 → 非对称视口半径（宽屏不再被强制成正方形）
function pushViewport() {
  if (!src || !src.live || !frame) return;
  const r = canvas.getBoundingClientRect();
  const hx = Math.max(4, Math.min(64, Math.round(r.width / 32 / 2 / frame.view.zoom) + 8));
  const hy = Math.max(4, Math.min(64, Math.round(r.height / 16 / 2 / frame.view.zoom) + 8));
  emit({ type: CMD.SetViewport, a: frame.view.camX, b: frame.view.camY,
         i: frame.view.zoom, j: hx, k: hy });
}

// 页脚版本号：优先取服务端 /api/health（单一版本源）
if (els.ver) {
  fetch('/api/health').then(r => r.json()).then(h => {
    if (h.version) els.ver.textContent = `v${h.version}`;
  }).catch(() => {});
}

resize();
await switchSource(sources.names()[0]);
loop();

// ============================================================
// app.js —— 浏览器前端装配层（前后端结构）
//  帧源插件 × 渲染插件 × DOM HUD × 输入命令，四者互不感知具体实现
//
//  画布只负责画等距世界；所有 HUD / 面板 / 抽屉 / 小地图 / 统计图
//  由 ui.js 按帧快照节流更新。帧协议与命令枚举保持零改动。
// ============================================================
import { CMD } from './palette.js';
import { FrameSourceRegistry, WebSocketFrameSource, RemoteFrameSource, JsonFileFrameSource } from './frame-source.js';
import { CanvasFrontendPlugin } from './canvas-renderer.js';
import { AnimationDirector } from './animation.js';
import { GameUI } from './ui.js';

const canvas = document.getElementById('view');
const renderer = CanvasFrontendPlugin.create(canvas);
// 目标帧率：URL ?fps=N 可覆盖（60..120），默认 100。
const viewQEarly = new URLSearchParams(location.search);
const TARGET_FPS = Math.max(60, Math.min(120, Number(viewQEarly.get('fps')) || 100));
const anim = new AnimationDirector({ fps: TARGET_FPS });
const sources = new FrameSourceRegistry();
sources.add('ws', 'WebSocket 单连接 · 服务端主动推帧', WebSocketFrameSource.create);
sources.add('remote', 'HTTP 轮询后端 · 回退 / 对比路径', RemoteFrameSource.create);
sources.add('json', '离线快照 frame.json · 渲染回放夹具', JsonFileFrameSource.create);

let src = null, frame = null, last = performance.now(), fps = 60, frameMs = 0;
// 帧耗时环形窗口：100fps 预算 10ms，用 P95 判断是否达标（比瞬时值抗抖动）
const FRAME_SAMPLES = 120;
const frameSamples = new Float32Array(FRAME_SAMPLES);
let frameSampleN = 0, frameSampleIdx = 0, frameP95 = 0;
function pushFrameSample(ms) {
  frameSamples[frameSampleIdx] = ms;
  frameSampleIdx = (frameSampleIdx + 1) % FRAME_SAMPLES;
  if (frameSampleN < FRAME_SAMPLES) frameSampleN++;
  if (frameSampleN >= 30 && frameSampleIdx % 12 === 0) {   // 每 12 帧算一次，避免每帧排序
    const a = Array.from(frameSamples.subarray(0, frameSampleN)).sort((x, y) => x - y);
    frameP95 = a[Math.floor((a.length - 1) * 0.95)];
  }
}
const viewQ = viewQEarly;
let showHelp = viewQ.get('help') === '1', showDebug = viewQ.get('debug') === '1',
    showCharts = viewQ.get('charts') === '1', viewportPushed = false,
    placingColony = false, connText = '连接中', srcName = sources.names()[0], statusAt = 0;

// ---------- UI 回调：命令与帧源 ----------
function emit(c) { if (src) src.command(c); }
function afterCommand() { if (!src?.live) draw(); }

function handleAction(action, arg) {
  switch (action) {
    case 'pause': emit({ type: CMD.Pause }); break;
    case 'zoomIn': emit({ type: CMD.ZoomIn }); break;
    case 'zoomOut': emit({ type: CMD.ZoomOut }); break;
    case 'follow': emit({ type: CMD.Follow }); break;
    case 'save': emit({ type: CMD.Save }); ui.toast('已保存世界'); break;
    case 'load': emit({ type: CMD.Load }); ui.toast('已载入世界'); break;
    case 'new': emit({ type: CMD.NewWorld }); ui.toast('新世界已生成'); break;
    case 'speed': {
      const t = arg === 4 ? CMD.Speed4 : arg === 2 ? CMD.Speed2 : CMD.Speed1;
      emit({ type: t }); break;
    }
    case 'found':
      placingColony = !placingColony;
      ui.toast(placingColony ? '点击地图选择新据点位置' : '已取消选址');
      break;
    case 'focus': {
      const list = frame && frame.colonies && frame.colonies.list;
      if (!list || !list.length) break;
      const at = list.findIndex(c => c.id === frame.colonies.active);
      emit({ type: CMD.FocusColony, i: list[(at + 1 + list.length) % list.length].id });
      break;
    }
    case 'focusColony': emit({ type: CMD.FocusColony, i: arg }); break;
    case 'regime': {
      if (!(src && src.live)) { ui.toast('需在线帧源才能切换制度'); break; }
      const gl = (frame && frame.gov && frame.gov.list) || [];
      const g = gl.find(c => c.id === (frame.gov.active ?? 0)) || gl[0];
      const next = (g && g.regime === 0) ? 1 : 0;
      fetch('/api/regime', { method: 'POST', headers: { 'Content-Type': 'application/json' },
                             body: JSON.stringify({ value: next }) })
        .then(r => r.json()).then(d => ui.toast(d.ok ? `制度已切换：${d.name}` : '切换失败'))
        .catch(() => ui.toast('切换失败'));
      break;
    }
    case 'style': {
      if (!(src && src.live)) { ui.toast('需在线帧源才能切换名册风格'); break; }
      const cur = frame && frame.gov && frame.gov.style;
      const next = cur === '西式名+代号' ? 0 : 1;
      fetch('/api/names', { method: 'POST', headers: { 'Content-Type': 'application/json' },
                            body: JSON.stringify({ style: next }) })
        .then(r => r.json()).then(d => ui.toast(d.ok ? `名册风格：${d.name}` : '切换失败'))
        .catch(() => ui.toast('切换失败'));
      break;
    }
    case 'help': showHelp = !showHelp; showDebug = showCharts = false; emit({ type: CMD.ToggleHelp }); break;
    case 'debug': showDebug = !showDebug; showHelp = showCharts = false; emit({ type: CMD.ToggleDebug }); break;
    case 'charts': showCharts = !showCharts; showHelp = showDebug = false; anim.markDirty(); break;
    case 'closeDrawer': showHelp = showDebug = showCharts = false; break;
    default: return;
  }
  ui.update(frame, uiState, true);   // 交互后立即同步 HUD 状态（绕过节流）
  afterCommand();
}

const ui = new GameUI({
  onAction: handleAction,
  onSource: (name) => switchSource(name)
});
ui.setSources(sources.names(), (n) => sources.describe(n), sources.names()[0]);

function uiState() {
  return {
    live: !!(src && src.live),
    connText,
    srcName,
    rendererName: renderer.name,
    placingColony, showHelp, showDebug, showCharts,
    paused: !!(frame && frame.meta && frame.meta.paused)
  };
}

function resize() {
  const r = canvas.getBoundingClientRect();
  const dpr = (typeof devicePixelRatio !== 'undefined') ? devicePixelRatio : 1;
  renderer.resize(Math.max(320, Math.floor(r.width)), Math.max(240, Math.floor(r.height)), dpr);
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
    ui.setSource(name);
    srcName = name;
    connText = `帧源 ${name}${src.live ? ' · ' + src.desc : ' · 离线'}`;
    ui.update(frame, uiState, true);
  } catch (e) {
    connText = `帧源加载失败：${e.message}`;
    ui.toast(connText);
    console.error(e);
  }
}

function draw(animState = null) {
  if (!frame) return;
  const t0 = performance.now();
  frame.meta.fps = fps;
  frame.meta.frameMs = frameMs;
  frame.meta.frameP95 = frameP95;
  frame.meta.targetFps = TARGET_FPS;
  frame.meta.frameBudgetOk = frameP95 > 0 && frameP95 <= (1000 / TARGET_FPS);
  renderer.render(frame, animState);
  const t1 = performance.now();
  frameMs = t1 - t0;
  pushFrameSample(frameMs);
  fps = fps * 0.9 + (1000 / Math.max(1, t1 - last)) * 0.1;
  last = t1;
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
  // HUD 由帧快照驱动，内部节流到 ~11Hz；世界画布仍保持 100fps
  // 传 getter：节流未命中时不构造状态快照，100fps 主循环零额外分配
  ui.update(frame, uiState);
  // 首帧到达后再推非对称视口（此前 frame 为 null 会被静默跳过）
  if (!viewportPushed && frame && src && src.live) { viewportPushed = true; pushViewport(); }
  if (src && src.live && performance.now() - statusAt > 1000) {
    statusAt = performance.now();
    connText = `${srcName} · ${src.desc || '在线'}`;
  }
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
    handleAction('charts');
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
  if (t === CMD.ToggleHelp) { showHelp = !showHelp; showDebug = showCharts = false; }
  if (t === CMD.ToggleDebug) { showDebug = !showDebug; showHelp = showCharts = false; }
  emit({ type: t });
  ui.update(frame, uiState, true);
  afterCommand();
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
  afterCommand();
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
    ui.toast('已提交选址');
    ui.update(frame, uiState, true);
  } else emit({ type: CMD.Select, a: tx, b: ty });
  afterCommand();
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
  afterCommand();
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
  afterCommand();
}, { passive: false });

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
fetch('/api/health').then(r => r.json()).then(h => {
  const el = document.getElementById('ver');
  if (h.version && el) el.textContent = `v${h.version}`;
}).catch(() => {});

resize();
await switchSource(sources.names()[0]);
loop();

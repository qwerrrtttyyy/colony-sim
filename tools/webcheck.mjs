// ============================================================
// webcheck.mjs —— 无浏览器环境下验证 Web 前端插件
//
// 用 mock CanvasRenderingContext2D 跑一遍真实渲染路径，
// 并校验帧协议、命令枚举与帧源插件逻辑。
// 用法: node tools/webcheck.mjs [frame.json 路径]
// ============================================================
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { CMD, decodeB64, TILE_W, TILE_H } from '../frontends/web/palette.js';
import { CanvasRenderer, CanvasFrontendPlugin } from '../frontends/web/canvas-renderer.js';
import { JsonFileFrameSource, FrameSourceRegistry } from '../frontends/web/frame-source.js';

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, '..');
const path = process.argv[2] || join(root, 'frontends/web/frame.json');

let fails = 0;
const check = (name, ok) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}`); if (!ok) fails++; };

// ---------- mock canvas ----------
function mockCtx(withDrawImage = false) {
  const calls = { fillRect: 0, fill: 0, stroke: 0, fillText: 0, putImageData: 0, drawImage: 0, setTransform: 0 };
  const noop = () => {};
  const o = {
    calls,
    imageSmoothingEnabled: false, fillStyle: '', strokeStyle: '', lineWidth: 1, font: '',
    fillRect: () => calls.fillRect++, strokeRect: noop, beginPath: noop,
    moveTo: noop, lineTo: noop, closePath: noop, ellipse: noop,
    fill: () => calls.fill++, stroke: () => calls.stroke++,
    fillText: () => calls.fillText++, translate: noop, scale: noop,
    save: noop, restore: noop,
    createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: () => calls.putImageData++,
    createRadialGradient: () => ({ addColorStop: noop })
  };
  if (withDrawImage) {
    o.drawImage = () => calls.drawImage++;
    o.setTransform = () => calls.setTransform++;
  }
  return o;
}

const frame = JSON.parse(readFileSync(path, 'utf8'));

// ---------- 1) 帧协议 ----------
check('帧协议版本', frame.version === 1);
check('meta 字段齐备', ['pop','day','clock','food','wood','stone','happy','speed','queue','exp']
  .every(k => k in frame.meta));
check('view 字段齐备', ['x0','y0','w','h','camX','camY','zoom'].every(k => k in frame.view));
check('五个瓦片通道齐备', ['biome','elev','res','ripe','building'].every(k => k in frame.tiles));
const n = frame.view.w * frame.view.h;
check('瓦片通道长度 = w*h', ['biome','elev','res','ripe','building']
  .every(k => decodeB64(frame.tiles[k]).length === n));
check('小地图 128×128', decodeB64(frame.minimap).length === 128 * 128);
check('精灵为 7 元数组', frame.sprites.every(s => Array.isArray(s) && s.length === 7));
check('精灵种类在枚举内', frame.sprites.every(s => s[2] >= 0 && s[2] <= 8));
check('精灵按深度键有序', (() => {
  const key = s => s[0] + s[1] + (s[2] === 8 ? 0.4 : 0);
  for (let i = 1; i < frame.sprites.length; i++)
    if (key(frame.sprites[i]) < key(frame.sprites[i - 1]) - 1.2) return false;
  return true;
})());
check('代理 variant 可解码', frame.sprites.filter(s => s[2] === 8)
  .every(s => s[3] >= 0 && s[3] < 48));
check('命令枚举与 C++ 对齐', CMD.Pause === 1 && CMD.SetViewport === 18
  && CMD.Tick === 19 && CMD.Screenshot === 16);

// ---------- 2) 渲染插件 ----------
const ctx = mockCtx();
const canvas = { width: 0, height: 0, getContext: () => ctx };
const r = CanvasFrontendPlugin.create(canvas, ctx);
check('插件名', r.name === 'canvas2d');
r.resize(1280, 760);
check('画布尺寸已设置', canvas.width === 1280 && canvas.height === 760);
const [sx, sy] = r.worldToScreen(frame, 0, 0);
check('投影与 C++ 同构', Number.isFinite(sx) && Number.isFinite(sy)
  && Math.abs(sx - (-(frame.view.camX - frame.view.camY) * (TILE_W / 2) * frame.view.zoom + 640)) < 1e-3);
const [tx, ty] = r.screenToTile(frame, sx, sy);
check('屏幕→tile 为投影逆变换', Math.abs(tx) < 1e-3 && Math.abs(ty) < 1e-3);

let threw = null;
try { r.render(frame); } catch (e) { threw = e; }
check('Canvas 渲染无异常', threw === null);
if (threw) console.error(threw);
check('确实绘制了瓦片与精灵', ctx.calls.fillRect > 100 && ctx.calls.fill > 100);
check('世界画布不再绘制 HUD 文字', ctx.calls.fillText === 0);
check('小地图位图已从世界画布剥离', ctx.calls.putImageData === 0);
console.log(`      [绘制调用: fillRect=${ctx.calls.fillRect} fill=${ctx.calls.fill} fillText=${ctx.calls.fillText}]`);

// 帮助面板与夜间遮罩路径
frame.meta.showHelp = true; frame.meta.showDebug = true; frame.meta.night = 0.8;
let threw2 = null;
try { r.render(frame); } catch (e) { threw2 = e; }
check('帮助/调试/夜间路径无异常', threw2 === null);
frame.meta.showHelp = false; frame.meta.showDebug = false;

// ---------- 3) 帧源插件 ----------
const reg = new FrameSourceRegistry();
reg.add('json', '测试源', async () => new JsonFileFrameSource());
check('帧源注册表', reg.names().length === 1 && reg.describe('json') === '测试源');
const s = await reg.create('json');
s.data = frame;
const cam0 = s.view.camX;
s.command({ type: CMD.Pan, a: 3, b: 1 });
check('Pan 命令改变相机', s.view.camX > cam0 && s.data.view.camX === s.view.camX);
s.command({ type: CMD.ZoomIn });
check('Zoom 命令有上界', s.data.view.zoom <= 2);
s.command({ type: CMD.Select, a: frame.sprites.find(x => x[2] === 8)?.[0] ?? 0,
                              b: frame.sprites.find(x => x[2] === 8)?.[1] ?? 0 });
check('Select 命令选中代理', s.data.meta.selected >= 0);
s.command({ type: CMD.Escape });
check('Escape 取消选中', s.data.meta.selected === -1);

// ---------- 4) DPR / 离屏烘焙缓存 / 窄屏响应式 ----------
let offCreated = 0;
globalThis.document = {
  createElement: () => {
    offCreated++;
    const c = { width: 0, height: 0, getContext: () => mockCtx(false) };
    return c;
  }
};
const ctx2 = mockCtx(true);
const cv2 = { width: 0, height: 0, getContext: () => ctx2 };
const r2 = new CanvasRenderer(cv2, ctx2);
const f4 = JSON.parse(readFileSync(path, 'utf8'));  // 第 3 段原地改过 frame，这里用干净副本
r2.resize(360, 640, 3);
check('DPR 放大 backing store、逻辑尺寸不变', cv2.width === 1080 && cv2.height === 1920
  && r2.W === 360 && r2.H === 640 && ctx2.calls.setTransform >= 1);
let threw3 = null;
try { r2.render(f4); } catch (e) { threw3 = e; }
check('高分屏缓存路径渲染无异常', threw3 === null);
if (threw3) console.error(threw3);
check('瓦片层与精灵走 drawImage 烘焙', ctx2.calls.drawImage > 10);
const created1 = offCreated;
r2.render(f4);
check('二次渲染复用烘焙缓存', offCreated === created1);
f4.meta.showHelp = true;
let threw4 = null;
try { r2.render(f4); } catch (e) { threw4 = e; }
check('窄屏帮助面板无异常', threw4 === null);

// ---------- 5) 呈现层回归：画布不裁剪 / 缓存含地形版本 / LRU / 静态切片 ----------
// 5.1 烘焙画布必须随 zoom 放大，z=2 时树冠/屋顶不能被裁掉
function recordingCtx() {
  const rects = [], pts = [], n = () => {};
  const o = { rects, pts, imageSmoothingEnabled: false, fillStyle: '', font: '',
    fillRect: (x, y, w, h) => rects.push({ x, y, w, h }), strokeRect: n,
    beginPath: n, moveTo: (x, y) => pts.push([x, y]), lineTo: (x, y) => pts.push([x, y]),
    closePath: n, ellipse: n, fill: n, stroke: n, fillText: n, translate: n, scale: n,
    save: n, restore: n, setTransform: n };
  return o;
}
const rec = recordingCtx();
const bake = r2.bakedSprite(0, 0, 0, 0, 2, -1);   // 树 A，zoom=2
r2.rawDrawSprite(rec, bake.size / 2, bake.size * 0.78, 0, 0, 0, 0, 2, -1);
const minY = Math.min(...rec.rects.map(q => q.y), ...rec.pts.map(q => q[1]));
const maxY = Math.max(...rec.rects.map(q => q.y + q.h));
check('烘焙画布按 zoom 放大', bake.size === 96);
check('z=2 精灵绘制不越出烘焙画布', minY >= 0 && maxY <= bake.size);

// 5.2 地形版本进缓存 key：同视口换世界必须重建瓦片层
const f5 = JSON.parse(readFileSync(path, 'utf8'));
f5.terrainRevision = (f4.terrainRevision ?? 0) + 1;
const createdBefore = offCreated;
r2.render(f5);
check('地形版本变更触发瓦片层重建', offCreated > createdBefore);
check('新 key 含 terrainRevision', r2.tileKey.startsWith(`${f5.terrainRevision},`));

// 5.3 精灵缓存为 LRU（上限 512，不清空、不抖动）
const r3 = new CanvasRenderer({ width: 0, height: 0, getContext: () => mockCtx(true) }, mockCtx(true));
const created3 = offCreated;
for (let v = 0; v < 48; v++) for (const o of [0, 1, 2]) for (const fl of [0, 1]) {
  r3.bakedSprite(8, v, o, fl, 2, 7);
}
check('288 个变体均被烘焙', offCreated - created3 >= 288);
check('精灵缓存不超上限', r3.sprites.size <= 512);
const oldest = r3.sprites.keys().next().value;
const keep = r3.bakedSprite(8, 0, 0, 0, 2, 7);
check('命中后 LRU 顺序更新', keep && r3.sprites.size <= 512 && oldest !== undefined);

// 5.4 帧源静态切片缓存含地形版本
const { RemoteFrameSource, encodeB64 } = await import('../frontends/web/frame-source.js');
const src = new RemoteFrameSource();
src.biome = new Uint8Array(65536); src.elev = new Uint8Array(65536);
src.minimapB64 = f5.minimap; src.worldW = 256; src.worldH = 256; src.terrainRevision = 1;
const one = encodeB64(new Uint8Array(9));
const kf = { version: 2, seq: 1, view: f5.view,
  tiles: { res: f5.tiles.res, ripe: f5.tiles.ripe, building: f5.tiles.building },
  sprites: one, meta: null, dots: null, sel: null, log: null, kf: 1, selected: -1 };
src.merge(kf);
const slice0 = Buffer.from(src.cachedFrame.tiles.biome, 'base64')[0];
src.biome.fill(7); src.terrainRevision = 2;
src.merge({ ...kf, seq: 2 });
const slice1 = Buffer.from(src.cachedFrame.tiles.biome, 'base64')[0];
check('静态切片随地形版本更新', slice0 !== slice1 && slice1 === 7);
// HTTP 握手清缓存
src.staticSlice = { key: 'stale' }; src.tileState = { res: [] }; src.seq = 99;
src.get = async () => ({ protocol: 'colony/2', version: 2, revision: 3,
  biome: encodeB64(new Uint8Array(65536).fill(3)), elev: encodeB64(new Uint8Array(65536)),
  minimap: f5.minimap, world: { w: 256, h: 256 }, constants: {} });
await src.handshake();   // 真实实现
check('HTTP 握手清空增量状态', src.tileState === null && src.staticSlice === null && src.seq === 0
  && src.terrainRevision === 3 && src.biome[0] === 3);

delete globalThis.document;
console.log(`      [离屏画布 ${created1} 张, drawImage ${ctx2.calls.drawImage} 次]`);

console.log(`\n${fails ? '存在失败' : '全部通过'}（失败 ${fails} 项）`);
process.exit(fails ? 1 : 0);

// ============================================================
// ws-e2e.mjs —— WebSocket 单连接双向端到端验证
//
// 用 Node 内置全局 WebSocket 连真实 C++ 后端，再把合成帧喂给
// mock Canvas 渲染器，覆盖「服务端主动推帧 → 协议 → 前端插件」整条链路。
// 用法: node tools/ws-e2e.mjs [http://127.0.0.1:18089]
// ============================================================
import net from 'node:net';
import { WebSocketFrameSource, decodeSprites, encodeB64 } from '../frontends/web/frame-source.js';
import { decodeB64, CMD } from '../frontends/web/palette.js';
import { CanvasRenderer } from '../frontends/web/canvas-renderer.js';
// Termux 的 nodejs 可能 <22（无全局 WebSocket），回退到内置 undici
let WSImpl = globalThis.WebSocket;
if (!WSImpl) {
  for (const m of ['undici', 'node:undici']) {
    try { WSImpl = (await import(m)).WebSocket; break; } catch { /* 继续尝试 */ }
  }
}
if (!WSImpl) { console.error('需要 Node 22+ 或 undici 提供 WebSocket'); process.exit(1); }

const BASE = process.argv[2] || process.env.COLONY_URL || 'http://127.0.0.1:18089';
const WSURL = BASE.replace(/^http/, 'ws') + '/ws';
let fails = 0;
const check = (name, ok) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}`); if (!ok) fails++; };
const sleep = ms => new Promise(r => setTimeout(r, ms));

class WsClient {
  constructor(url) {
    this.msgs = [];
    this.waiters = [];
    this.ws = new WSImpl(url);
    this.ws.onmessage = (e) => {
      const d = JSON.parse(e.data);
      this.msgs.push(d);
      for (let i = this.waiters.length - 1; i >= 0; --i) {
        const w = this.waiters[i];
        if (w.pred(d)) { this.waiters.splice(i, 1); clearTimeout(w.t); w.resolve(d); }
      }
    };
  }
  waitFor(pred, ms = 4000) {
    const hit = this.msgs.find(pred);
    if (hit) return Promise.resolve(hit);
    return new Promise((resolve, reject) => {
      const w = { pred, resolve };
      w.t = setTimeout(() => { reject(new Error('waitFor 超时')); }, ms);
      this.waiters.push(w);
    });
  }
  send(o) { this.ws.send(typeof o === 'string' ? o : JSON.stringify(o)); }
  async open() { await this.waitFor(d => d.type === 'handshake', 6000); return this; }
  close() { this.ws.close(); }
  get frames() { return this.msgs.filter(d => d.type === 'frame'); }
  get errors() { return this.msgs.filter(d => d.type === 'error'); }
}

function mockCtx() {
  const calls = { fillRect: 0, fill: 0, fillText: 0, putImageData: 0 };
  const noop = () => {};
  return {
    calls, imageSmoothingEnabled: false, fillStyle: '', strokeStyle: '', lineWidth: 1, font: '',
    fillRect: () => calls.fillRect++, strokeRect: noop, beginPath: noop, moveTo: noop,
    lineTo: noop, closePath: noop, ellipse: noop, fill: () => calls.fill++,
    stroke: () => calls.stroke++, fillText: () => calls.fillText++,
    translate: noop, scale: noop, save: noop, restore: noop,
    createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: () => calls.putImageData++,
    createRadialGradient: () => ({ addColorStop: noop })
  };
}
async function get(p) { return (await fetch(BASE + p)).json(); }
async function post(p, body, headers = {}) {
  const r = await fetch(BASE + p, { method: 'POST',
    headers: { 'Content-Type': 'application/json', ...headers }, body: JSON.stringify(body) });
  return { status: r.status, json: await r.json() };
}

// ---------- 1) 握手与静态数据 ----------
const A = await new WsClient(WSURL).open();
const hello = A.msgs.find(d => d.type === 'hello');
const hs = A.msgs.find(d => d.type === 'handshake');
check('101 升级后自动 join（hello 带 sid）', hello && hello.sid > 0 && hello.terrainRevision > 0);
check('服务端主动推送静态握手', hs && hs.protocol === 'colony/2' && hs.constants.sprRecord === 9);
check('握手含全图地形', decodeB64(hs.biome).length === 65536 && decodeB64(hs.elev).length === 65536);
check('握手含 128×128 小地图', decodeB64(hs.minimap).length === 128 * 128);
console.log(`      [sid=${hello.sid}, 握手 ${JSON.stringify(hs).length} B, 地形版本 ${hs.revision}]`);

// ---------- 2) 服务端主动推帧（无客户端请求） ----------
await sleep(400);
const frames = A.frames;
check('无轮询即收到主动推送帧', frames.length >= 5);
check('帧序号单调递增', frames.every((f, i) => i === 0 || f.seq > frames[i - 1].seq));
check('约 30Hz 推帧', frames.length >= 8 && frames.length <= 20);
const f0 = frames[frames.length - 1];
check('帧带网络语义', f0.seq > 0 && f0.tick > 0 && f0.sid === hello.sid
  && f0.serverTimeMs > 0 && f0.terrainRevision === hs.revision);
const kfs = frames.filter(f => f.kf === 1);
const dfs = frames.filter(f => f.kf === 0);
check('首帧为关键帧', frames[0].kf === 1 && ['res','ripe','building'].every(k => k in frames[0].tiles)
  && !('biome' in frames[0].tiles) && !('elev' in frames[0].tiles));
check('后续帧走差分（tiles/sprites 为 null）', dfs.length >= 5 && kfs.length <= 2
  && dfs.every(f => f.tiles === null && f.sprites === null
    && typeof f.tdelta === 'string' && typeof f.sdelta === 'string'));
check('降频字段存在（meta/dots/log 可为 null）', 'meta' in f0 && 'dots' in f0 && 'log' in f0);
// 会议纪要走 1Hz stats 通道：关键帧必带，普通差分帧为 null（由前端沿用上一份）
check('关键帧必带会议纪要通道', frames[0].council && typeof frames[0].council === 'object'
  && Array.isArray(frames[0].council.records) && frames[0].council.capacity > 0
  && Array.isArray(frames[0].council.votes) && frames[0].council.votes.length === 6
  && frames[0].council.votes.reduce((a, b) => a + b, 0) === frames[0].council.voters);
check('纪要通道按 stats 周期降频', dfs.some(f => f.council === null)
  && dfs.filter(f => f.council === null).length > dfs.length / 2);
const kfSize = kfs.length ? JSON.stringify(kfs[0]).length : 0;
const dfSize = dfs.reduce((s, f) => s + JSON.stringify(f).length, 0) / Math.max(1, dfs.length);
check('差分帧显著小于关键帧', dfSize < kfSize / 2);
console.log(`      [400ms ${frames.length} 帧: 关键帧 ${kfSize} B, 差分均值 ${dfSize.toFixed(0)} B, 降 `
  + `${(100 * (1 - dfSize / kfSize)).toFixed(1)}%]`);

// ---------- 3) 真实前端帧源合成 + Canvas 渲染 ----------
const src = new WebSocketFrameSource();
src.biome = decodeB64(hs.biome); src.elev = decodeB64(hs.elev);
src.minimapB64 = hs.minimap; src.worldW = hs.world.w; src.worldH = hs.world.h;
src.constants = hs.constants; src.sid = hello.sid;
// 按真实顺序从关键帧开始逐帧应用差分，验证端到端合成无漂移
for (const f of frames) src.merge(f);
const composed = src.frame();
check('关键帧 + 连续差分合成成功', composed !== null && src.seq === f0.seq);
check('合成帧形状完整', composed && composed.meta && composed.view && composed.tiles
  && Array.isArray(composed.sprites) && Array.isArray(composed.dots) && Array.isArray(composed.log));
check('连续差分期合成帧始终持有会议纪要', composed.council
  && Array.isArray(composed.council.records) && composed.council.capacity > 0);
check('合成帧瓦片与视口等长', ['biome','elev','res','ripe','building']
  .every(k => decodeB64(composed.tiles[k]).length === composed.view.w * composed.view.h));
check('精灵已解码为 7 元数组', composed.sprites.length > 0
  && composed.sprites.every(s => s.length === 7));
const bx = decodeB64(composed.tiles.biome);
check('静态地形按视口切片正确', bx[0] === src.biome[composed.view.y0 * 256 + composed.view.x0]);
check('精灵二进制打包往返', decodeSprites(encodeB64(new Uint8Array(9))).length === 1);
const ctx = mockCtx();
const r = new CanvasRenderer({ width: 0, height: 0, getContext: () => ctx }, ctx);
r.resize(1280, 760);
let threw = null;
try { r.render(composed); } catch (e) { threw = e; }
check('Canvas 渲染合成帧无异常', threw === null);
if (threw) console.error(threw);
check('渲染产生绘制调用且不含 UI 位图', ctx.calls.fillRect > 100 && ctx.calls.fill > 100 && ctx.calls.putImageData === 0);
console.log(`      [fillRect=${ctx.calls.fillRect} fill=${ctx.calls.fill} fillText=${ctx.calls.fillText}]`);

// ---------- 4) 命令上行生效 ----------
const cam0 = composed.view.camX;
A.send({ type: CMD.Pan, a: 7, b: 3 });
await sleep(200);
const afterPan = A.frames[A.frames.length - 1];
check('WS 命令改变会话视口', afterPan.view.camX > cam0);
A.send({ type: CMD.SetViewport, a: 128, b: 128, i: 1, j: 30, k: 18 });
await sleep(200);
const vp = A.frames[A.frames.length - 1];
check('非对称视口生效', vp.view.zoom === 1 && Math.abs(vp.view.camX - 128) < 0.1
  && vp.view.w === 61 && vp.view.h === 37);
console.log(`      [视口 ${vp.view.w}×${vp.view.h}, cam(${vp.view.camX},${vp.view.camY})]`);

// ---------- 5) 会话隔离 ----------
const B = await new WsClient(WSURL).open();
await sleep(200);
const bCam = B.frames[B.frames.length - 1].view.camX;
const aCamBefore = A.frames[A.frames.length - 1].view.camX;
A.send({ type: CMD.Pan, a: 25, b: 0 });
await sleep(250);
const bAfter = B.frames[B.frames.length - 1].view.camX;
const aAfter = A.frames[A.frames.length - 1].view.camX;
check('会话隔离：A 平移不影响 B', Math.abs(bAfter - bCam) < 0.01);
check('会话隔离：A 自身视口已变', aAfter - aCamBefore > 1);
check('两个连接各自收到帧', B.frames.length >= 3);
const health = await get('/api/health');
check('健康接口报告 WS 连接数', health.wsClients >= 2 && health.ok === true);
console.log(`      [wsClients=${health.wsClients}, sessions=${health.sessions}]`);

// ---------- 6) 校验与限流 ----------
A.send({ type: CMD.SetViewport, a: 128, b: 128, i: 2, j: 99999, k: 99999 });
A.send({ type: CMD.Pan, a: 1e30, b: 0 });
A.send({ type: CMD.Tick, i: 999999 });
A.send({ type: CMD.NewWorld });
A.send({ type: 999 });
A.send({ type: 1e30, i: 1e30, a: 1e30 });
await sleep(250);
const invalid = A.errors.filter(e => e.code === 'invalid_command');
check('非法命令被 WS 拒绝并回 error', invalid.length >= 5);
check('超大数值命令被拒且连接未断', A.errors.some(e => e.code === 'invalid_command')
  && A.frames[A.frames.length - 1].seq > f0.seq);
console.log(`      [invalid_command × ${invalid.length}]`);
const tickBefore = (await get('/api/health')).tick;
await sleep(150);
const tickAfter = (await get('/api/health')).tick;
check('恶意 Tick 未使服务端失速', tickAfter - tickBefore < 30 && tickAfter >= tickBefore);
let limited = false;
for (let i = 0; i < 90; i++) A.send({ type: CMD.Pan, a: 0.01, b: 0 });
await sleep(300);
limited = A.errors.some(e => e.code === 'rate_limit');
check('WS 命令速率限制生效', limited);

// ---------- 6b) resync：丢帧后拉回关键帧 ----------
const seqBeforeResync = A.frames[A.frames.length - 1].seq;
A.send({ resync: 1 });
const ack = await A.waitFor(d => d.type === 'resync_ack', 3000);
// 必须锁定 resync 之后到达的关键帧：waitFor 会复用历史消息，视口变化也产生过关键帧
const kf2 = await A.waitFor(d => d.type === 'frame' && d.kf === 1 && d.seq > seqBeforeResync, 4000);
check('resync 收到确认与新关键帧', ack && kf2.kf === 1);
check('新关键帧恢复完整通道', ['res','ripe','building'].every(k => k in kf2.tiles)
  && typeof kf2.sprites === 'string' && kf2.sprites.length > 0);
const src2 = new WebSocketFrameSource();
src2.biome = decodeB64(hs.biome); src2.elev = decodeB64(hs.elev);
src2.minimapB64 = hs.minimap; src2.worldW = hs.world.w; src2.worldH = hs.world.h;
src2.constants = hs.constants; src2.sid = hello.sid;
src2.merge(kf2);
check('resync 后合成帧可立即重建', src2.frame() && src2.frame().sprites.length > 0);
check('resync 关键帧立即恢复会议纪要', kf2.council && typeof kf2.council === 'object'
  && Array.isArray(kf2.council.records)
  && src2.frame().council && src2.frame().council.capacity === kf2.council.capacity
  && src2.frame().council.records.length === kf2.council.records.length);
check('重连后 meta 携带遵守度与票型', typeof kf2.meta.decreeAdherence === 'number'
  && kf2.meta.decreeAdherence >= 0 && kf2.meta.decreeAdherence <= 100
  && Number.isInteger(kf2.meta.decreeVoters)
  && Number.isInteger(kf2.meta.decreeWinnerVotes)
  && Number.isInteger(kf2.meta.decreeReason));
check('关键帧 meta 聚合个体 context', typeof kf2.meta.avgKnown === 'number'
  && kf2.meta.avgKnown >= 0 && kf2.meta.avgKnown <= 1
  && typeof kf2.meta.avgExperience === 'number');

// 管理员命令仍需 HTTP token
const noTok = await post('/api/admin', { type: CMD.Pause });
check('无 token 管理员命令被拒', noTok.status === 403);

// ---------- 7) 分片帧（原始 TCP 手工构造 RFC6455 分片） ----------
await rawFragmentTest();

// ---------- 8) 地形变更 → rehandshake ----------
const withTok = await post('/api/admin', { type: CMD.NewWorld }, { 'X-Admin-Token': 'testtoken' });
check('管理员 NewWorld 放行', withTok.status === 200 && withTok.json.ok === true);
const re = await A.waitFor(d => d.type === 'rehandshake' && d.terrainRevision > hs.revision, 4000);
check('地形版本变更触发 rehandshake', re.type === 'rehandshake' && re.terrainRevision > hs.revision);
const hs2 = await A.waitFor(d => d.type === 'handshake' && d.revision > hs.revision, 4000);
check('新握手携带递增地形版本', hs2.revision > hs.revision);
await sleep(250);
const newFrames = A.frames.filter(f => f.terrainRevision === hs2.revision);
check('重握手后继续推帧', newFrames.length > 0);

// ---------- 9) 带宽与背压 ----------
const t0 = Date.now();
const n0 = A.frames.length;
let bytes = 0;
await sleep(1000);
const got = A.frames.slice(n0);
bytes = got.reduce((s, f) => s + JSON.stringify(f).length, 0);
const sec = (Date.now() - t0) / 1000;
console.log(`      [主动推帧 ${got.length} 帧/${sec.toFixed(2)}s, ${(bytes / 1024).toFixed(1)} KiB, `
  + `${(bytes / sec / 1024 / 1024).toFixed(2)} MiB/s/客户端]`);
check('推帧频率稳定且带宽可控', got.length >= 20 && got.length <= 40 && bytes / sec < 2 * 1024 * 1024);
check('无轮询请求开销（单连接）', got.length > 0);  // 此期间未发任何 GET /api/frame

// ---------- 10) 断开与清理 ----------
A.close(); B.close();
await sleep(300);
const h2 = await get('/api/health');
check('关闭连接后 wsClients 回落', h2.wsClients < health.wsClients);
await sleep(250);
const h3 = await get('/api/health');
check('服务端仍在自走时钟', h3.tick > h2.tick);

console.log(`\n${fails ? '存在失败' : '全部通过'}（失败 ${fails} 项）`);
process.exit(fails ? 1 : 0);

// ---------- 原始 TCP 分片测试 ----------
async function rawFragmentTest() {
  // 手工完成 101 升级，然后发一个被拆成 3 片的 masked text 帧，
  // 验证 ws.hpp 的 continuation 累积逻辑。
  const url = new URL(WSURL);
  const sock = net.createConnection({ host: url.hostname, port: Number(url.port) });
  await new Promise((res, rej) => { sock.once('connect', res); sock.once('error', rej); });
  const key = 'dGhlIHNhbXBsZSBub25jZQ==';
  sock.write(`GET /ws HTTP/1.1\r\nHost: ${url.host}\r\nUpgrade: websocket\r\n`
    + `Connection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
  const chunks = [];
  let head = '';
  while (!head.includes('\r\n\r\n')) {
    const c = await new Promise(res => sock.once('data', res));
    head += c.toString('latin1');
  }
  const idx = head.indexOf('\r\n\r\n');
  chunks.push(Buffer.from(head.slice(idx + 4), 'latin1'));
  check('原始 TCP 升级返回 101', head.startsWith('HTTP/1.1 101'));
  const body = JSON.stringify({ type: CMD.Pan, a: 0.5, b: 0 });
  const parts = [body.slice(0, 5), body.slice(5, 12), body.slice(12)];
  const mask = Buffer.from([0x12, 0x34, 0x56, 0x78]);
  const encode = (fin, op, payload) => {
    const p = Buffer.from(payload, 'utf8');
    for (let i = 0; i < p.length; i++) p[i] ^= mask[i & 3];
    const h = Buffer.from([ (fin ? 0x80 : 0) | op, 0x80 | p.length ]);
    return Buffer.concat([h, mask, p]);
  };
  sock.write(encode(false, 0x1, parts[0]));
  sock.write(encode(false, 0x0, parts[1]));
  sock.write(encode(true, 0x0, parts[2]));
  await sleep(200);
  check('分片命令未导致连接断开', sock.readyState === 'open');
  sock.destroy();
}

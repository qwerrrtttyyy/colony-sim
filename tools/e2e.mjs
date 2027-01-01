// ============================================================
// e2e.mjs —— 前后端结构端到端验证
//
// 直接复用浏览器真实的 RemoteFrameSource 代码，把合成帧喂给
// mock Canvas 渲染器，覆盖「后端 → 协议 → 前端插件」整条链路。
// 用法: node tools/e2e.mjs [http://127.0.0.1:18088]
// ============================================================
import { RemoteFrameSource, decodeSprites, encodeB64 } from '../frontends/web/frame-source.js';
import { decodeB64, CMD } from '../frontends/web/palette.js';
import { CanvasRenderer } from '../frontends/web/canvas-renderer.js';

const BASE = process.argv[2] || process.env.COLONY_URL || 'http://127.0.0.1:18088';
let fails = 0;
const check = (name, ok) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}`); if (!ok) fails++; };
const sleep = ms => new Promise(r => setTimeout(r, ms));

async function get(p) {
  const r = await fetch(BASE + p, { cache: 'no-store' });
  return { status: r.status, json: await r.json() };
}
async function post(p, body, headers = {}) {
  const r = await fetch(BASE + p, {
    method: 'POST', headers: { 'Content-Type': 'application/json', ...headers },
    body: JSON.stringify(body)
  });
  return { status: r.status, json: await r.json() };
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

// ---------- 1) 服务端自走时钟 ----------
const h0 = (await get('/api/health')).json;
await sleep(250);
const h1 = (await get('/api/health')).json;
check('服务端时钟自走（无客户端时 tick 增长）', h1.tick > h0.tick);
check('健康接口字段齐备', ['ok','pop','tick','seq','tickMs','sessions','terrainRevision']
  .every(k => k in h1));
console.log(`      [tick ${h0.tick} → ${h1.tick}, seq ${h1.seq}, tickMs ${h1.tickMs.toFixed(3)}]`);

// ---------- 2) 真实前端帧源：握手 + 增量帧 ----------
const src = await RemoteFrameSource.create({ base: BASE });
check('join 拿到会话 id', src.sid > 0);
check('握手含全图地形', src.biome.length === 256 * 256 && src.elev.length === 256 * 256);
check('握手含小地图', decodeB64(src.minimapB64).length === 128 * 128);
check('握手常量一致', src.constants.tileW === 32 && src.constants.tileH === 16
  && src.constants.sprRecord === 9);
const f0 = src.frame();
check('合成帧形状完整', f0 && f0.meta && f0.view && f0.tiles && f0.minimap
  && Array.isArray(f0.sprites) && Array.isArray(f0.dots) && Array.isArray(f0.log));
check('合成帧瓦片与视口等长', ['biome','elev','res','ripe','building']
  .every(k => decodeB64(f0.tiles[k]).length === f0.view.w * f0.view.h));
check('合成帧带元数据', f0.meta.pop > 0 && typeof f0.meta.clock === 'string');
check('精灵已解码为 7 元数组', f0.sprites.every(s => s.length === 7));

// 静态切片正确性：视口左上角与全图地形一致
const bx = decodeB64(f0.tiles.biome), ex = decodeB64(f0.tiles.elev);
check('静态地形按视口切片正确', bx[0] === src.biome[f0.view.y0 * 256 + f0.view.x0]
  && ex[0] === src.elev[f0.view.y0 * 256 + f0.view.x0]);
check('精灵二进制打包往返', (() => {
  const packed = encodeB64(new Uint8Array(9));
  return decodeSprites(packed).length === 1;
})());

// ---------- 3) Canvas 渲染合成帧 ----------
const ctx = mockCtx();
const canvas = { width: 0, height: 0, getContext: () => ctx };
const r = new CanvasRenderer(canvas, ctx);
r.resize(1280, 760);
let threw = null;
try { r.render(f0); } catch (e) { threw = e; }
check('Canvas 渲染合成帧无异常', threw === null);
if (threw) console.error(threw);
check('渲染确实产生绘制调用且不含 UI 位图', ctx.calls.fillRect > 100 && ctx.calls.fill > 100
  && ctx.calls.putImageData === 0);
console.log(`      [fillRect=${ctx.calls.fillRect} fill=${ctx.calls.fill} fillText=${ctx.calls.fillText}]`);

// ---------- 4) 命令上行生效 ----------
const cam0 = f0.view.camX;
await post('/api/command', { sid: src.sid, type: CMD.Pan, a: 5, b: 2 });
await sleep(120);
await src.pull();
const f1 = src.frame();
check('Pan 命令改变会话视口', f1.view.camX > cam0);
check('帧序号单调递增', f1 !== f0 && src.seq >= src.since);

await post('/api/command', { sid: src.sid, type: CMD.SetViewport, a: 128, b: 128, i: 1, j: 30, k: 18 });
await sleep(120);
await src.pull();
const f2 = src.frame();
check('SetViewport 生效（非对称视口）', f2.view.zoom === 1 && Math.abs(f2.view.camX - 128) < 0.1
  && f2.view.w < f2.view.h + 40);
console.log(`      [视口 ${f2.view.w}×${f2.view.h}, cam(${f2.view.camX},${f2.view.camY}), zoom ${f2.view.zoom}]`);

// ---------- 5) 会话隔离 ----------
const other = await RemoteFrameSource.create({ base: BASE });
const otherCam = other.frame().view.camX;
await post('/api/command', { sid: src.sid, type: CMD.Pan, a: 20, b: 0 });
await sleep(150);
await src.pull(); await other.pull();
check('会话隔离：A 平移不影响 B', Math.abs(other.frame().view.camX - otherCam) < 0.01);
check('会话隔离：A 自身视口已变', Math.abs(src.frame().view.camX - f2.view.camX) > 1);

// ---------- 6) 输入校验与权限 ----------
const bad = [];
bad.push(await post('/api/command', { sid: src.sid, type: CMD.SetViewport, a: 128, b: 128, i: 2, j: 99999, k: 99999 }));
bad.push(await post('/api/command', { sid: src.sid, type: CMD.Pan, a: 1e30, b: 0 }));
bad.push(await post('/api/command', { sid: src.sid, type: CMD.Tick, i: 999999 }));
bad.push(await post('/api/command', { sid: src.sid, type: CMD.NewWorld }));
bad.push(await post('/api/command', { sid: src.sid, type: 999 }));
bad.push(await post('/api/command', { sid: 999999, type: CMD.Pan, a: 1, b: 1 }));
check('非法命令全部被拒（400）', bad.every(x => x.status === 400));
console.log(`      [拒绝状态: ${bad.map(x => x.status).join(',')}]`);
const tickBefore = (await get('/api/health')).json.tick;
await sleep(120);
const tickAfter = (await get('/api/health')).json.tick;
check('恶意 Tick 未让服务端失速', tickAfter - tickBefore < 30 && tickAfter >= tickBefore);

// 管理员命令需 token
const noTok = await post('/api/admin', { type: CMD.Pause });
check('无 token 管理员命令被拒', noTok.status === 403);
const withTok = await post('/api/admin', { type: CMD.Pause }, { 'X-Admin-Token': 'testtoken' });
check('有 token 管理员命令放行', withTok.status === 200 && withTok.json.ok === true);
// 管理员命令有 200ms 最小间隔，恢复前等一下（否则会被 429 拒绝而保持暂停）
await new Promise(r => setTimeout(r, 250));
const resume = await post('/api/admin', { type: CMD.Pause }, { 'X-Admin-Token': 'testtoken' });
check('管理员恢复命令放行', resume.status === 200);

// 速率限制
let limited = false;
for (let i = 0; i < 80; i++) {
  const x = await post('/api/command', { sid: other.sid, type: CMD.Pan, a: 0.01, b: 0 });
  if (x.status === 429) { limited = true; break; }
}
check('命令速率限制生效', limited);

// ---------- 7) 带宽 ----------
let total = 0, count = 0, unchanged = 0;
for (let i = 0; i < 12; i++) {
  const t = Date.now();
  const res = await fetch(`${BASE}/api/frame?sid=${src.sid}&since=${src.since}`);
  const txt = await res.text();
  total += txt.length; count++;
  const d = JSON.parse(txt);
  if (d.unchanged) unchanged++;
  else src.merge(d);
  const wait = 34 - (Date.now() - t);
  if (wait > 0) await sleep(wait);
}
const avg = total / count;
console.log(`      [增量帧平均 ${avg.toFixed(0)} B/帧, ${count} 帧, ${unchanged} 次 unchanged, `
  + `30fps ≈ ${(avg * 30 / 1024 / 1024).toFixed(2)} MiB/s/客户端]`);
check('增量帧显著小于完整快照', avg < 40000);
check('增量帧结构合法', src.frame() && src.frame().sprites.length > 0);

// ---------- 8) 静态托管与路径穿越 ----------
const idx = await fetch(BASE + '/');
check('后端托管浏览器页面', idx.status === 200 && (await idx.text()).includes('app.js'));
const js = await fetch(BASE + '/frame-source.js');
check('后端托管 ES module', js.status === 200 && (await js.text()).includes('RemoteFrameSource'));
const css = await fetch(BASE + '/ui.css');
check('后端托管样式表且 MIME 正确', css.status === 200
  && css.headers.get('content-type').includes('text/css')
  && (await css.text()).includes('.topbar'));
const evil = await fetch(BASE + '/../Makefile');
check('路径穿越被拒', evil.status === 404);
const h2 = (await get('/api/health')).json;
check('会话数已登记', h2.sessions >= 2);

// ---------- 9) 第五轮：开放 API 面 ----------
const api = {};
for (const p of ['/api/openapi.json', '/api/version', '/api/config', '/api/commands',
                 '/api/state', '/api/stats', '/api/diagnostics', '/api/decree',
                 '/api/log', '/api/history', '/api/agents', '/api/snapshot'])
  api[p] = await get(p);
check('开放 API 全部返回 200', Object.values(api).every(r => r.status === 200));
const spec = api['/api/openapi.json'].json;
check('接口清单自描述且覆盖新端点',
  spec.endpoints.includes('/api/history') && spec.endpoints.includes('/api/agents')
  && spec.endpoints.includes('/api/snapshot') && spec.endpoints.length >= 19);
check('版本接口与帧协议一致', api['/api/version'].json.protocol === 'colony/2'
  && api['/api/version'].json.frameVersion === 2);
const cfg = api['/api/config'].json;
check('配置接口暴露世界与采样常量',
  cfg.world.w === 256 && cfg.history.capacity >= 60 && cfg.council.decreeDuration > 0);
check('配置接口暴露议事投票常量', cfg.council.minParticipants >= 2
  && cfg.council.elderVoteWeight >= 2 && cfg.council.voteQuorum > 0
  && cfg.council.voteQuorum <= 1 && cfg.council.historyCapacity > 0
  && cfg.council.boostMul > 1 && cfg.council.searchBonus > 0);
check('配置接口暴露个体视野常量', cfg.vision.base >= cfg.vision.min
  && cfg.vision.max >= cfg.vision.base && cfg.vision.shareBonus > 0
  && cfg.vision.shareDuration > 0);
check('配置接口暴露个体 context 常量', cfg.context.knownDecay > 0
  && cfg.context.outcomeDecay > 0 && cfg.context.goalAvoid > 0
  && cfg.context.traitEffect > 0 && cfg.context.memoryEffect > 0
  && cfg.context.recordSize === 28);
const cmds = api['/api/commands'].json;
check('命令枚举接口完整', cmds.count >= 20
  && cmds.commands.some(c => c.name === 'viewport') && cmds.commands.every(c => 'networkAllowed' in c));
const st = api['/api/state'].json;
check('状态接口含时间天数与昼夜阶段', st.day >= 1
  && /^\d{2}:\d{2}$/.test(st.clock) && st.dateLabel.includes('天')
  && st.elapsedDays >= 0 && typeof st.behaviors === 'object');
check('状态接口含人口/库存/议事', st.pop > 0 && st.huts >= 0
  && 'deathsAge' in st && 'meetings' in st);
check('状态接口含承载量与四类新死因', Number.isInteger(st.carrying) && st.carrying > 0
  && typeof st.crowd === 'number' && st.crowd >= 0
  && ['deathsDisease','deathsCold','deathsExhaustion','deathsBirth']
       .every(k => Number.isInteger(st[k]) && st[k] >= 0));
check('状态接口行为分布含生育', '生育' in st.behaviors);
check('状态接口含决议遵守度与理由', typeof st.decreeAdherence === 'number'
  && st.decreeAdherence >= 0 && st.decreeAdherence <= 100
  && typeof st.decreeReason === 'string'
  && Number.isInteger(st.decreeVoters) && Number.isInteger(st.decreeWinnerVotes));
const stats = api['/api/stats'].json;
check('统计接口含历史与修复计数', stats.historyCapacity >= 60
  && stats.repairs === 0 && stats.tickMs >= 0);
const diag = api['/api/diagnostics'].json;
check('诊断接口健康且与状态吻合', diag.healthy === true && diag.pop === st.pop
  && diag.repairs === 0 && diag.animPhase >= 0);
check('诊断接口含会议纪要与遵守度', Number.isInteger(diag.councilRecords)
  && diag.councilRecords >= 0 && typeof diag.decreeAdherence === 'number');
check('诊断接口含平均视野与议事共享数', typeof diag.avgVision === 'number'
  && diag.avgVision > 0 && Number.isInteger(diag.councilShared));
check('诊断接口含承载量与新死因分布', diag.carrying === st.carrying
  && diag.crowd === st.crowd && diag.deathsDisease === st.deathsDisease
  && diag.deathsBirth === st.deathsBirth);
check('诊断接口聚合个体 context', typeof diag.avgKnown === 'number'
  && diag.avgKnown >= 0 && diag.avgKnown <= 1
  && typeof diag.avgExperience === 'number' && diag.avgExperience >= 0
  && Number.isInteger(diag.ctxRecords) && diag.ctxRecords > 0);
const dec = api['/api/decree'].json;
check('决议接口字段齐备', ['type','name','remain','participants','meetings','cooldown']
  .every(k => k in dec));
check('决议接口含议事共享资源数', Number.isInteger(dec.shared) && dec.shared >= 0);
check('决议接口含票型/理由/遵守度', Array.isArray(dec.votes)
  && dec.votes.length === 6 && typeof dec.reason === 'string'
  && typeof dec.adherence === 'number' && Number.isInteger(dec.elders)
  && Number.isInteger(dec.voters) && Number.isInteger(dec.winnerVotes));
check('会议纪要票型守恒且须过半', dec.history && Array.isArray(dec.history.records)
  && dec.history.capacity > 0 && dec.history.records.length <= dec.history.capacity
  && dec.history.records.every(r =>
       r.votes.reduce((a, b) => a + b, 0) === r.voters
       && Math.max(...r.votes) === r.winnerVotes
       && r.voters >= r.participants && r.elders <= r.participants
       && (r.decree === 0 || r.winnerVotes * 2 > r.voters)));
const lg = api['/api/log'].json;
check('日志接口支持 limit 且为字符串数组', Array.isArray(lg.log) && lg.log.every(x => typeof x === 'string'));
const hist = api['/api/history'].json;
check('历史接口返回时序样本', hist.count >= 0 && Array.isArray(hist.samples)
  && hist.samples.every(s => s.length === 16 && s[15].length >= 14)
  && hist.interval > 0);
const ags = api['/api/agents'].json;
check('诊断聚合的 context 记录数与人口容量一致', diag.ctxRecords === ags.cap);
check('居民列表接口分页可用', ags.cap > 0 && ags.agents.length > 0
  && ags.agents.every(a => 'ageDays' in a && 'model' in a && 'behName' in a));
const one = await get(`/api/agents/${ags.offset}`);
check('居民详情接口与列表一致', one.status === 200 && one.json.id === ags.offset);
check('居民详情含个体 context（人格+记忆）', one.json.context
  && ['caution','sociability','attachment','industry'].every(k =>
       Number.isInteger(one.json.context.traits[k]) && one.json.context.traits[k] >= 0
       && one.json.context.traits[k] <= 255)
  && Number.isInteger(one.json.context.experience)
  && typeof one.json.context.known === 'number'
  && typeof one.json.context.outcome === 'number'
  && Number.isInteger(one.json.context.successStreak)
  && Number.isInteger(one.json.context.failStreak));
check('居民详情含个体视野与据点归属', Number.isInteger(one.json.vision)
  && one.json.vision >= cfg.vision.min && one.json.vision <= cfg.vision.max
  && typeof one.json.sharedVision === 'number' && Number.isInteger(one.json.colony));
check('居民详情越界返回 404', (await get('/api/agents/999999')).status === 404);
const snap = api['/api/snapshot'].json;
check('快照接口为完整离线帧格式', snap.meta && snap.view && snap.tiles
  && snap.minimap && Array.isArray(snap.sprites) && Array.isArray(snap.dots));
check('快照 meta 含时间/动画/诊断字段',
  'dateLabel' in snap.meta && 'phaseName' in snap.meta
  && 'animPhase' in snap.meta && snap.meta.repairs === 0);
check('快照携带统计图数据源', snap.history && Array.isArray(snap.history.samples));
check('未知 API 返回 404 而非静态页', (await get('/api/nope')).status === 404);
const hugeBody = JSON.stringify({ sid: 1, type: 10, a: 'x'.repeat(1200000) });
const huge = await fetch(BASE + '/api/command', {
  method: 'POST', headers: { 'Content-Type': 'application/json' }, body: hugeBody
});
check('超大请求体被拒（413）', huge.status === 413);

// ---------- 9b) 全局大陆 + 殖民地 API ----------
const terr = await get('/api/terrain');
check('地形画像接口返回 200', terr.status === 200);
check('地形画像含复杂地形统计', terr.json.genVersion === 2
  && terr.json.world.w === 256 && terr.json.landFraction > 0
  && terr.json.riverSources > 0 && terr.json.coastTiles > 0
  && typeof terr.json.biomes === 'object' && Object.keys(terr.json.biomes).length === 8);
check('地形画像含大陆与据点参数', terr.json.connectedLand > 1000
  && terr.json.colonyRadius === 22 && terr.json.colonyMinGap === 56);
check('地形画像含承载量与生育参数', terr.json.areaPerPerson > 0
  && terr.json.hutCapacityBonus === 4 && terr.json.localDensityMax === 6
  && terr.json.birthCooldown > 0 && terr.json.birthFoodCost > 0);
const cols = await get('/api/colonies');
check('殖民地清单接口结构完整', cols.status === 200 && cols.json.count >= 1
  && Array.isArray(cols.json.list) && cols.json.list.length === cols.json.count
  && cols.json.active >= 0 && cols.json.max >= cols.json.count);
check('清单含各据点独立库存', cols.json.list.every(c =>
  Number.isInteger(c.food) && Number.isInteger(c.wood) && Number.isInteger(c.stone)));
check('状态接口标明库存为聚焦据点口径', Number.isInteger(st.stockColony)
  && st.stockColony === cols.json.active
  && st.food === cols.json.list.find(c => c.id === cols.json.active).food);
const c0 = await get(`/api/colonies/${cols.json.list[0].id}`);
check('殖民地详情接口含据点资源', c0.status === 200 && c0.json.id === cols.json.list[0].id
  && c0.json.pop > 0 && 'trees' in c0.json && 'berries' in c0.json
  && 'stones' in c0.json && 'huts' in c0.json && 'active' in c0.json);
check('殖民地详情含该据点库存', Number.isInteger(c0.json.food)
  && Number.isInteger(c0.json.wood) && Number.isInteger(c0.json.stone)
  && c0.json.food === cols.json.list[0].food);
check('殖民地详情越界返回 404', (await get('/api/colonies/999')).status === 404);
const badSite = await post('/api/colonies', { x: -1, y: -1 });
check('非法建城点被拒（400）', badSite.status === 400 && badSite.json.ok === false);
const nearSite = await post('/api/colonies', { x: cols.json.list[0].x + 2, y: cols.json.list[0].y + 2 });
check('过近建城点被拒且未新增据点', nearSite.status === 400
  && (await get('/api/colonies')).json.count === cols.json.count);
// 输入边界：超大数值若直接 static_cast<int>(double) 是 UB，且必须在校验前挡住
await sleep(600);   // 建城接口 500ms 冷却，避免把 429 当成校验拒绝
const hugeSite = await post('/api/colonies', { x: 1e30, y: 1e30 });
check('超大数值建城点被拒且不新增据点', hugeSite.status === 400
  && (await get('/api/colonies')).json.count === cols.json.count);
check('超大数值据点 id 不崩溃', (await get('/api/colonies/99999999999999999999')).status === 404);
check('超大数值 limit 被钳制', (await get('/api/log?limit=99999999999999999999')).status === 200);
check('恶意数值后服务端仍健康', (await get('/api/health')).json.ok === true);
const climate = await get('/api/climate');
check('气候接口返回 200 且字段齐备', climate.status === 200
  && typeof climate.json.seasonName === 'string' && typeof climate.json.weatherName === 'string'
  && climate.json.year >= 1 && Array.isArray(climate.json.routes)
  && 'tradeDeals' in climate.json && 'caravans' in climate.json);
check('季节与天气枚举合法', climate.json.season >= 0 && climate.json.season <= 3
  && climate.json.weather >= 0 && climate.json.weather <= 4);
check('帧携带殖民地清单与焦点字段',
  f0.meta && f0.meta.activeColony !== undefined && f0.meta.colonyCount >= 1);
check('帧 meta 携带平均视野', typeof f0.meta.avgVision === 'number'
  && f0.meta.avgVision > 0 && f0.meta.avgVision <= cfg.vision.max);
check('帧 meta 聚合个体 context（复用已有通道）', typeof f0.meta.avgKnown === 'number'
  && f0.meta.avgKnown >= 0 && f0.meta.avgKnown <= 1
  && typeof f0.meta.avgExperience === 'number' && f0.meta.avgExperience >= 0);
console.log(`      [大陆 ${terr.json.connectedLand} 连通格 · 河流 ${terr.json.riverTiles} · 殖民地 ${cols.json.count}]`);

// ---------- 10) 第五轮：动画调度与统计图绘制 ----------
const { AnimationDirector } = await import('../frontends/web/animation.js');
const { drawCharts } = await import('../frontends/web/charts.js');
const dir = new AnimationDirector({ fps: 60 });
const sp = snap.sprites;
dir.accept(sp, 1000);
dir.setContinuous(true);
let drawn = 0;
for (let t = 1000; t < 1400; t += 16) if (dir.tick(t)) drawn++;
check('动画调度器按目标帧率出帧', drawn >= 15 && drawn <= 30);
const a = dir.tick(1500);
check('动画状态含插值/相位/统计接口', a && a.alpha >= 0 && a.alpha <= 1
  && typeof a.position === 'function' && typeof a.stats === 'function');
const p = a.position(sp[0], 0, 0.5);
check('精灵插值返回合法坐标', p.length === 2 && Number.isFinite(p[0]) && Number.isFinite(p[1]));
dir2: {
  const d2 = new AnimationDirector({ fps: 60 });
  d2.accept(sp, 2000);
  d2.setContinuous(false);
  let n = 0;
  for (let t = 2010; t < 2400; t += 16) if (d2.tick(t)) n++;
  check('离线静止时不空转重绘', n <= 1);
}
let chartThrew = null;
try { drawCharts(mockCtx(), { history: hist, meta: snap.meta }, 1280, 800); }
catch (e) { chartThrew = e; }
check('统计图渲染无异常', chartThrew === null);
let chartSmallThrew = null;
try { drawCharts(mockCtx(), { history: null, meta: {} }, 390, 844); }
catch (e) { chartSmallThrew = e; }
check('统计图空数据与窄屏兼容', chartSmallThrew === null);
console.log(`      [开放接口 12 项 · 历史 ${hist.count} 样本 · 动画绘制 ${drawn} 帧]`);

console.log(`\n${fails ? '存在失败' : '全部通过'}（失败 ${fails} 项）`);
process.exit(fails ? 1 : 0);

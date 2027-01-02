// ============================================================
// frame-source.js —— 「帧从哪来」的插件注册表
//
// 前后端结构：默认 RemoteFrameSource（HTTP 后端 + 会话 + 静态握手 + 增量帧）。
// JsonFileFrameSource 退为离线快照 / 渲染回归夹具。
// 同一 Canvas 渲染器挂任意帧源，接口完全一致。
// ============================================================
import { CMD, COLONY_PROTOCOL, COLONY_FRAME_VERSION, decodeB64 } from './palette.js';

export class FrameSourceRegistry {
  constructor() { this.map = new Map(); }
  add(name, desc, factory) { this.map.set(name, { desc, factory }); }
  names() { return [...this.map.keys()]; }
  describe(name) { return this.map.get(name)?.desc ?? ''; }
  async create(name, opts) {
    const e = this.map.get(name);
    if (!e) return null;
    return await e.factory(opts);
  }
}

// 所有帧源共用的最小契约
export class FrameSource {
  constructor() { this.view = { camX: 128, camY: 128, zoom: 2, half: 24 }; }
  frame() { return null; }
  command(_c) {}
  tick(_n) {}
  get live() { return false; }
}

export function encodeB64(u8) {
  let s = '';
  for (let i = 0; i < u8.length; i++) s += String.fromCharCode(u8[i]);
  return btoa(s);
}

// 每精灵 9 字节：x*16(u16) y*16(u16) kind(u8) variant|overlay<<6(u8) flip(u8) id+1(u16)
export function decodeSprites(str) {
  const b = decodeB64(str);
  const out = [];
  for (let i = 0; i + 8 < b.length; i += 9) {
    out.push([
      (b[i] | (b[i + 1] << 8)) / 16,
      (b[i + 2] | (b[i + 3] << 8)) / 16,
      b[i + 4],
      b[i + 5] & 63,
      (b[i + 5] >> 6) & 3,
      b[i + 6],
      (b[i + 7] | (b[i + 8] << 8)) - 1
    ]);
  }
  return out;
}

// ---------- 远程后端帧源（前后端结构主路径） ----------
export class RemoteFrameSource extends FrameSource {
  static async create(opts = {}) {
    const s = new RemoteFrameSource();
    s.base = (opts.base || '').replace(/\/$/, '');
    const join = await s.post('/api/join', {});
    s.sid = join.sid;
    s.since = 0;
    s.terrainRevision = join.terrainRevision;
    await s.handshake();
    await s.pull();
    return s;
  }

  async post(path, body) {
    const r = await fetch(this.base + path, {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body)
    });
    if (!r.ok) throw new Error(`${path} → HTTP ${r.status}`);
    return r.json();
  }
  async get(path) {
    const r = await fetch(this.base + path, { cache: 'no-store' });
    if (!r.ok) throw new Error(`${path} → HTTP ${r.status}`);
    return r.json();
  }

  async handshake() {
    const h = await this.get(`/api/handshake?sid=${this.sid}`);
    this.biome = decodeB64(h.biome);
    this.elev = decodeB64(h.elev);
    this.minimapB64 = h.minimap;
    this.worldW = h.world.w;
    this.worldH = h.world.h;
    this.constants = h.constants;
    this.terrainRevision = h.revision;
    // 版本协商：协议/帧格式不匹配时不静默渲染错帧
    if ((h.protocol && h.protocol !== COLONY_PROTOCOL)
        || (h.version && h.version !== COLONY_FRAME_VERSION)) {
      throw new Error(`协议不匹配：服务端 ${h.protocol || '?'}/v${h.version ?? '?'}，前端 ${COLONY_PROTOCOL}/v${COLONY_FRAME_VERSION}`);
    }
    this.since = 0;
    this.cachedFrame = null;
    // 新地形到达：静态切片 / 增量状态全部作废，否则重握手后仍显示旧地形
    this.tileState = null;
    this.spriteMap = null;
    this.staticSlice = null;
    this.tileB64 = null;
    this.tileB64Dirty = true;
    this.seq = 0;
    this.resyncPending = false;
  }

  // 把「握手静态数据 + 增量帧」合成成 CanvasRenderer 期望的完整帧形状
  static emptyMeta() {
    return { time: 0, day: 1, clock: '00:00', dayFrac: 0, night: 0, pop: 0,
      births: 0, deaths: 0, huts: 0, happy: 0, tickMs: 0, food: 0, wood: 0, stone: 0,
      paused: 0, speed: 1, evals: 0, queue: 0, exp: 0, selected: -1, fps: 0, frameMs: 0,
      carrying: 0, crowd: 0, fertile: 0,
      deathsHunger: 0, deathsThirst: 0, deathsAge: 0,
      deathsDisease: 0, deathsCold: 0, deathsExhaustion: 0, deathsBirth: 0 };
  }
  // 丢帧 / 视口错位时请求服务端重发关键帧
  requestResync() {
    const pending = this.resyncPending;
    this.tileState = null;
    this.spriteMap = null;
    this.staticSlice = null;
    this.tileB64 = null;
    this.tileB64Dirty = true;
    this.cachedFrame = null;
    this.since = 0;
    this.seq = 0;              // 关键：不清零会对后续每个 delta 反复触发 resync
    this.resyncPending = true; // 防重入：关键帧到达前只发一次请求
    this.status = '重同步中';
    return !pending;
  }

  staticSliceFor(v, n) {
    const key = `${this.terrainRevision ?? 0},${v.x0},${v.y0},${v.w},${v.h}`;
    if (this.staticSlice && this.staticSlice.key === key) return this.staticSlice;
    const bw = new Uint8Array(n), ew = new Uint8Array(n), W = this.worldW;
    for (let y = 0; y < v.h; y++) {
      for (let x = 0; x < v.w; x++) {
        const gx = v.x0 + x, gy = v.y0 + y, k = y * v.w + x;
        const t = gy * W + gx;
        bw[k] = (gx < W && gy < this.worldH && t < this.biome.length) ? this.biome[t] : 0;
        ew[k] = (gx < W && gy < this.worldH && t < this.elev.length) ? this.elev[t] : 0;
      }
    }
    // 同时保留解码后的数组：CanvasRenderer 每帧需要 elev 做精灵抬升，
    // 否则「merge 里 encodeB64 → render 里 decodeB64」是纯粹的往返浪费。
    this.staticSlice = { key, biome: encodeB64(bw), elev: encodeB64(ew),
                         biomeArr: bw, elevArr: ew };
    return this.staticSlice;
  }

  initKeyframe(d, v, n) {
    this.tileState = {
      res: decodeB64(d.tiles.res), ripe: decodeB64(d.tiles.ripe),
      building: decodeB64(d.tiles.building)
    };
    this.tileB64Dirty = true;
    this.spriteMap = new Map();
    for (const sp of decodeSprites(d.sprites)) {
      const x = sp[0], y = sp[1];
      const tx = Math.max(0, Math.min(255, Math.floor(x)));
      const ty = Math.max(0, Math.min(255, Math.floor(y)));
      const t = ty * this.worldW + tx;
      let key;
      if (sp[2] === 8) key = (0x80000000 | sp[6]) >>> 0;
      else if (sp[2] === 5 || sp[2] === 6 || sp[2] === 7) key = (0x20000000 | t) >>> 0;
      else key = t >>> 0;
      this.spriteMap.set(key, sp);
    }
  }

  applyDelta(d, n) {
    const tb = decodeB64(d.tdelta || '');
    if (tb.length) this.tileB64Dirty = true;
    for (let i = 0; i + 4 < tb.length; i += 5) {
      const idx = tb[i] | (tb[i + 1] << 8);
      if (idx >= n) continue;
      this.tileState.res[idx] = tb[i + 2];
      this.tileState.ripe[idx] = tb[i + 3];
      this.tileState.building[idx] = tb[i + 4];
    }
    const sb = decodeB64(d.sdelta || '');
    // 变长记录：op 3=仅坐标(9B) / 2=删除(5B) / 1=完整属性(12B)
    for (let i = 0; i < sb.length;) {
      const op = sb[i];
      const len = op === 2 ? 5 : op === 3 ? 9 : op === 1 ? 12 : 0;
      if (!len || i + len > sb.length) break;
      const key = (sb[i + 1] | (sb[i + 2] << 8) | (sb[i + 3] << 16) | (sb[i + 4] << 24)) >>> 0;
      if (op === 2) { this.spriteMap.delete(key); i += len; continue; }
      const x = (sb[i + 5] | (sb[i + 6] << 8)) / 16;
      const y = (sb[i + 7] | (sb[i + 8] << 8)) / 16;
      if (op === 3) {
        const old = this.spriteMap.get(key);
        if (old) old[0] = x, old[1] = y;
        i += len; continue;
      }
      const kind = sb[i + 9], variant = sb[i + 10] & 63;
      // overlay 第 3 位借 flip 的 bit5（SPR_FLIP_OVERLAY_HI），与 C++ 打包对齐
      const overlay = ((sb[i + 10] >> 6) & 3) | (sb[i + 11] & 0x20 ? 4 : 0);
      const flip = sb[i + 11] & ~0x20;   // 位2 年长 / 位3 首领 / 位4 执事
      const id = (key & 0x80000000) ? (key & 0x7fffffff) : -1;
      this.spriteMap.set(key, [x, y, kind, variant, overlay, flip, id]);
      i += len;
    }
  }

  merge(d) {
    if (d.rehandshake) { this.needHandshake = true; return; }
    if (d.unchanged) return;
    if (this.needHandshake || !this.biome) { this.needHandshake = false; return; }
    const v = d.view, n = v.w * v.h;
    // 必须与 staticSliceFor 的 key 同构（含地形版本），否则每个 delta 都会误判视口错位
    const viewKey = `${this.terrainRevision ?? 0},${v.x0},${v.y0},${v.w},${v.h}`;
    const isDelta = d.kf === 0;
    // 差分帧必须严格连续；服务端背压丢帧后靠 resync 拉回关键帧
    if (isDelta && (!this.tileState || !this.seq || d.seq !== this.seq + 1
                    || (this.staticSlice && this.staticSlice.key !== viewKey))) {
      if (this.requestResync()) this.onResyncNeeded?.();
      return;
    }
    if (!isDelta) this.resyncPending = false;
    if (isDelta) this.applyDelta(d, n);
    else this.initKeyframe(d, v, n);
    const sl = this.staticSliceFor(v, n);
    const prev = this.cachedFrame;
    // 复用精灵数组容器：100fps × 1000 精灵时，每帧新建数组会造成明显 GC 抖动
    const sprites = this.spriteArr || (this.spriteArr = []);
    sprites.length = 0;
    for (const sp of this.spriteMap.values()) sprites.push(sp);
    sprites.sort((a, b) => (a[0] + a[1]) - (b[0] + b[1]));
    // 动态三通道只在瓦片真的变过时重编码；Canvas 渲染器不消费它们
    if (!this.tileB64 || this.tileB64Dirty) {
      this.tileB64 = {
        res: encodeB64(this.tileState.res),
        ripe: encodeB64(this.tileState.ripe),
        building: encodeB64(this.tileState.building)
      };
      this.tileB64Dirty = false;
    }
    this.cachedFrame = {
      elevArr: sl.elevArr, biomeArr: sl.biomeArr,
      version: d.version,
      selected: d.selected === undefined ? (prev && prev.selected) ?? -1 : d.selected,
      meta: d.meta || (prev && prev.meta) || RemoteFrameSource.emptyMeta(),
      view: v,
      tiles: {
        biome: sl.biome, elev: sl.elev,
        res: this.tileB64.res, ripe: this.tileB64.ripe, building: this.tileB64.building
      },
      minimap: this.minimapB64,
      sprites,
      dots: d.dots || (prev && prev.dots) || [],
      sel: d.sel === undefined ? (prev && prev.sel) || null : d.sel,
      log: d.log || (prev && prev.log) || [],
      history: d.history || (prev && prev.history) || null,
      colonies: d.colonies || (prev && prev.colonies) || null,
      climate: d.climate || (prev && prev.climate) || null,
      // 会议纪要走 1Hz stats 通道（关键帧必带），非统计帧沿用上一份
      council: d.council || (prev && prev.council) || null,
      // 据点计划/政体走 1Hz stats 通道（关键帧必带），非统计帧沿用上一份
      gov: d.gov || (prev && prev.gov) || null
    };
    this.since = d.seq;
    this.seq = d.seq;
    this.tickValue = d.tick;
    this.serverTimeMs = d.serverTimeMs;
    this.view.camX = v.camX; this.view.camY = v.camY; this.view.zoom = v.zoom;
  }

  async pull() {
    try {
      const d = await this.get(`/api/frame?sid=${this.sid}&since=${this.since}`);
      if (d.rehandshake) { await this.handshake(); return this.pull(); }
      this.merge(d);
      this.status = 'ok';
    } catch (e) {
      this.status = `离线：${e.message}`;
    }
  }

  frame() { return this.cachedFrame; }
  command(c) {
    // 上行只发白名单命令；服务端会再校验一次
    fetch(this.base + '/api/command', {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ sid: this.sid, type: c.type, a: c.a || 0, b: c.b || 0,
                             i: c.i || 0, j: c.j || 0, k: c.k || 0 }),
      keepalive: true
    }).catch(() => {});
  }
  tick() {
    // 节流到 ~30Hz；模拟节奏由服务端时钟决定，客户端不推进 tick
    const now = (typeof performance !== 'undefined' ? performance.now() : Date.now());
    if (now - (this.lastPull || 0) < 30) return;
    this.lastPull = now;
    this.pull();
  }
  get live() { return true; }
  get desc() { return `会话 #${this.sid} · seq ${this.seq || 0} · ${this.status || ''}`; }
}

// ---------- WebSocket 帧源（前后端结构主路径） ----------
// 单连接双向：连上即自动 join + 静态握手，服务端 30Hz 主动推增量帧，
// 客户端只发命令、不轮询、不推进 tick。继承 RemoteFrameSource 复用
// merge() 的「静态握手 + 增量帧 → 完整帧形状」合成逻辑。
export class WebSocketFrameSource extends RemoteFrameSource {
  static async create(opts = {}) {
    const s = new WebSocketFrameSource();
    s.base = (opts.base || '').replace(/\/$/, '');
    s.url = opts.wsUrl || s.wsUrlFromBase(s.base);
    await s.connect();
    return s;
  }

  wsUrlFromBase(base) {
    const loc = (typeof location !== 'undefined')
      ? location : { protocol: 'http:', host: '127.0.0.1:8088' };
    const host = base ? base.replace(/^https?:\/\//, '') : loc.host;
    const scheme = (loc.protocol === 'https:' || base.startsWith('https://')) ? 'wss:' : 'ws:';
    return `${scheme}//${host.replace(/\/$/, '')}/ws`;
  }

  connect() {
    return new Promise((resolve, reject) => {
      let settled = false;
      const ws = new WebSocket(this.url);
      this.ws = ws;
      this.status = '连接中';
      const timer = setTimeout(() => {
        if (!settled) { settled = true; reject(new Error('WebSocket 握手超时')); }
      }, 6000);
      ws.onopen = () => { this.status = '已连接'; };
      ws.onmessage = (e) => {
        const d = JSON.parse(e.data);
        switch (d.type) {
          case 'hello':
            this.sid = d.sid;
            this.since = 0;
            this.terrainRevision = d.terrainRevision;
            break;
          case 'handshake':
            if ((d.protocol && d.protocol !== COLONY_PROTOCOL)
                || (d.version && d.version !== COLONY_FRAME_VERSION)) {
              this.status = `协议不匹配：${d.protocol || '?'}/v${d.version ?? '?'}`;
              if (!settled) { settled = true; clearTimeout(timer); reject(new Error(this.status)); }
              ws.close();
              return;
            }
            this.biome = decodeB64(d.biome);
            this.elev = decodeB64(d.elev);
            this.minimapB64 = d.minimap;
            this.worldW = d.world.w;
            this.worldH = d.world.h;
            this.constants = d.constants;
            this.terrainRevision = d.revision;
            this.cachedFrame = null;
            this.tileState = null;
            this.spriteMap = null;
            this.staticSlice = null;
            this.seq = 0;
            if (!settled) { settled = true; clearTimeout(timer); resolve(this); }
            break;
          case 'frame':
            // 错误提示保留 3 秒，之后恢复连接态
            if (this.lastError && Date.now() - (this.errorAt || 0) > 3000) {
              this.lastError = null; this.status = '已连接';
            }
            this.merge(d);       // 合成为 CanvasRenderer 期望的完整帧形状
            break;
          case 'rehandshake':
            this.cachedFrame = null;
            this.tileState = null;
            this.spriteMap = null;
            this.staticSlice = null;
            this.seq = 0;
            break;
          case 'error':
            this.lastError = d.code;
            this.errorAt = Date.now();
            this.status = `服务端拒绝：${d.code}`;
            break;
          default: break;
        }
      };
      ws.onerror = () => {
        this.status = '连接失败';
        if (!settled) { settled = true; clearTimeout(timer); reject(new Error('WebSocket 连接失败')); }
      };
      ws.onclose = () => {
        this.status = '已断开';
        if (!settled) { settled = true; clearTimeout(timer); reject(new Error('WebSocket 已关闭')); }
        this.scheduleReconnect();
      };
    });
  }

  scheduleReconnect() {
    if (this.closed) return;
    if (this.reconnectTimer) return;
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      this.connect().catch(() => {});
    }, 2000);
  }

  onResyncNeeded() {
    if (this.ws && this.ws.readyState === 1) this.ws.send(JSON.stringify({ resync: 1 }));
  }
  command(c) {
    if (!this.ws || this.ws.readyState !== 1) return;
    this.ws.send(JSON.stringify({ type: c.type, a: c.a || 0, b: c.b || 0,
                                  i: c.i || 0, j: c.j || 0, k: c.k || 0 }));
  }
  tick() {}          // 服务端主动推帧，客户端不轮询、不推进模拟
  async pull() {}    // 保留接口一致性，WS 路径不主动拉
  get desc() {
    return `会话 #${this.sid || '?'} · seq ${this.seq || 0} · ${this.status || ''}`;
  }
  close() {
    this.closed = true;
    if (this.reconnectTimer) clearTimeout(this.reconnectTimer);
    if (this.ws) this.ws.close();
  }
}

// ---------- 静态 JSON 快照源：离线回放 / 渲染回归夹具 ----------
export class JsonFileFrameSource extends FrameSource {
  static async create(opts = {}) {
    const s = new JsonFileFrameSource();
    const res = await fetch(opts.url || 'frame.json');
    if (!res.ok) throw new Error(`加载帧快照失败: ${res.status}`);
    s.data = await res.json();
    s.view.camX = s.data.view.camX;
    s.view.camY = s.data.view.camY;
    s.view.zoom = s.data.view.zoom;
    s.view.half = Math.floor(s.data.view.w / 2);
    return s;
  }
  frame() { return this.data; }
  command(c) {
    const v = this.view, d = this.data;
    switch (c.type) {
      case CMD.ZoomIn: case CMD.ZoomOut:
        v.zoom = Math.max(1, Math.min(2, v.zoom + (c.type === CMD.ZoomIn ? 1 : -1)));
        d.view.zoom = v.zoom;
        break;
      case CMD.Pan:
        v.camX = Math.max(4, Math.min(252, v.camX + c.a));
        v.camY = Math.max(4, Math.min(252, v.camY + c.b));
        break;
      case CMD.PanPixels: {
        const z = c.i || v.zoom;
        v.camX = Math.max(4, Math.min(252, v.camX - (c.a / 32 + c.b / 16) / z));
        v.camY = Math.max(4, Math.min(252, v.camY - (c.b / 16 - c.a / 32) / z));
        break;
      }
      case CMD.Select: {
        d.meta.selected = -1; d.sel = null; d.selected = -1;
        for (const s of d.sprites) {
          if (s[6] < 0 || s[2] !== 8) continue;
          const dx = s[0] - c.a, dy = s[1] - c.b;
          if (dx * dx + dy * dy < 0.81) {
            d.meta.selected = s[6]; d.selected = s[6];
            // 离线快照只有精灵与 meta，没有逐人需求值；构造诚实的最小面板，
            // bars 保持 null 让 DOM 侧显示「快照不含需求数据」而不是编造数值。
            d.sel = { title: `居民 #${s[6]} · 离线回放`,
                      sub: `快照位置 (${Math.floor(s[0])}, ${Math.floor(s[1])})`,
                      bars: null };
            break;
          }
        }
        break;
      }
      case CMD.Escape: d.meta.selected = -1; d.selected = -1; d.sel = null; break;
      case CMD.ToggleHelp: d.meta.showHelp = !d.meta.showHelp; break;
      case CMD.ToggleDebug: d.meta.showDebug = !d.meta.showDebug; break;
      default: break;
    }
    d.view.camX = v.camX; d.view.camY = v.camY;
  }
}

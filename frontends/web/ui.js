// ============================================================
// ui.js —— 游戏化 DOM HUD 控制器
//
// 与画布彻底解耦：canvas 只画等距世界，所有界面、面板、抽屉、
// 小地图、统计图都由本模块按帧快照更新（节流 + 差分比较）。
// 只暴露 onAction / onSource 两个回调，装配层不感知 DOM 细节。
// ============================================================
import { MINIMAP, decodeB64 } from './palette.js';
import { drawCharts } from './charts.js';

const $ = (id) => document.getElementById(id);
const fmt = (v, d = 0) => Number(v || 0).toFixed(d);

function setText(el, v) {
  const s = String(v);
  if (el && el.textContent !== s) el.textContent = s;
}
// 只在值变化时写 style / class：稳定状态下 DOM mutation 接近 0，
// 避免 100fps 主循环里反复触发样式重算（MutationObserver 实测原先 ~98 次/秒）。
const styleCache = new WeakMap();
function setStyle(el, prop, v) {
  if (!el) return;
  let m = styleCache.get(el);
  if (!m) { m = Object.create(null); styleCache.set(el, m); }
  const s = String(v);
  if (m[prop] === s) return;
  m[prop] = s;
  el.style[prop] = v;
}
function setClass(el, name, on) {
  if (el && el.classList.contains(name) !== !!on) el.classList.toggle(name, !!on);
}
function setHidden(el, v) {
  if (el && el.hidden !== !!v) el.hidden = !!v;
}
function setAttr(el, name, v) {
  if (el && el.getAttribute(name) !== String(v)) el.setAttribute(name, String(v));
}
function setNum(el, v, suffix = '') {
  if (!el) return;
  const s = String(v) + suffix;
  if (el.textContent === s) return;
  el.textContent = s;
  // Web Animations 不写 class、不强制同步布局（旧实现 remove/class + offsetWidth
  // 会触发 reflow 并产生 2 次 attribute mutation），更适合 100fps 节拍
  if (el.animate) {
    el.animate([{ transform: 'scale(1)' }, { transform: 'scale(1.22)', color: 'var(--amber)' },
                { transform: 'scale(1)' }], { duration: 450, easing: 'ease' });
  }
}
const DECREE_NAMES = ['无决议', '优先采石', '优先伐木', '优先捕鱼', '扩建房屋', '休养生息'];
const REASON_NAMES = ['维持现状', '粮食短缺', '石料不足', '木材不足', '住房不足', '士气低落'];
const NEED_NAMES = ['饥饿', '口渴', '疲劳', '健康', '幸福'];
const NEED_COLORS = ['#e69632', '#4696e6', '#a078dc', '#5ac85a', '#f0c83c'];
const TRAIT_NAMES = ['谨慎', '好社交', '恋家', '勤勉'];
const PLAN_NAMES = ['无计划', '屯粮增产', '扩建居所', '开采石料', '储备木材', '休养抚众'];
const REGIME_NAMES = ['世袭首领制', '据点选举制'];

export class GameUI {
  constructor({ onAction, onSource }) {
    this.onAction = onAction;
    this.onSource = onSource;
    this.stage = $('stage');
    this.lastUi = 0;
    this.lastCharts = 0;
    this.lastLog = '';
    this.lastSel = -2;
    this.lastCtxId = -1;
    this.mmSrc = null;
    this.mmImg = null;
    this.panel = null;            // 'help' | 'debug' | 'charts' | null
    this.resEls = {};
    for (const el of document.querySelectorAll('.res-val')) this.resEls[el.dataset.k] = el;
    this.mm = $('minimap');
    this.mmCtx = this.mm ? this.mm.getContext('2d') : null;
    this.charts = $('chartsCanvas');
    this.bind();
  }

  bind() {
    document.addEventListener('click', (e) => {
      const srcItem = e.target.closest('.src-item');
      if (srcItem) { this.closeSourceMenu(); this.onSource(srcItem.dataset.name); return; }
      const speedBtn = e.target.closest('[data-speed]');
      if (speedBtn) { this.onAction('speed', Number(speedBtn.dataset.speed)); return; }
      const pill = e.target.closest('.colony-pill');
      if (pill) { this.onAction('focusColony', Number(pill.dataset.id)); return; }
      const btn = e.target.closest('[data-action]');
      if (btn) { this.onAction(btn.dataset.action); return; }
      if (!e.target.closest('.source-wrap')) this.closeSourceMenu();
    });
    const sb = $('sourceBtn');
    if (sb) sb.addEventListener('click', (e) => {
      e.stopPropagation();
      this.toggleSourceMenu();
    });
    document.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') { this.closeSourceMenu(); this.onAction('closeDrawer'); }
    });
    window.addEventListener('resize', () => { this.lastCharts = 0; this.resizeCharts(); });
  }

  // ---------- 帧源菜单（替代原生 <select>） ----------
  setSources(names, describe, current) {
    const box = $('sourceItems');
    if (!box) return;
    box.replaceChildren();
    for (const n of names) {
      const b = document.createElement('button');
      b.className = 'src-item' + (n === current ? ' active' : '');
      b.dataset.name = n;
      const dot = document.createElement('i'); dot.className = 'dot';
      const txt = document.createElement('span');
      const title = document.createElement('b'); title.textContent = n;
      const desc = document.createElement('span'); desc.textContent = describe(n);
      txt.append(title, desc); b.append(dot, txt);
      box.append(b);
    }
  }
  setSource(name) {
    for (const b of document.querySelectorAll('.src-item')) setClass(b, 'active', b.dataset.name === name);
  }
  toggleSourceMenu() {
    const m = $('sourceMenu'), b = $('sourceBtn');
    if (!m) return;
    m.hidden = !m.hidden;
    setClass(b, 'on', !m.hidden);
    const ax = String(!m.hidden); if (b.getAttribute('aria-expanded') !== ax) b.setAttribute('aria-expanded', ax);
  }
  closeSourceMenu() {
    const m = $('sourceMenu'), b = $('sourceBtn');
    if (m) m.hidden = true;
    if (b) { setClass(b, 'on', false); if (b.getAttribute('aria-expanded') !== 'false') b.setAttribute('aria-expanded', 'false'); }
  }

  // ---------- 每帧（节流）更新 ----------
  // state 可传对象或惰性 getter：100fps 主循环传 getter，只有真正要更新 DOM 时才构造快照。
  // force 用于交互反馈，绕过节流让按钮态 / 抽屉 / 选址提示立刻响应。
  update(frame, state, force = false) {
    if (!frame) return;
    const now = performance.now();
    if (!force && now - this.lastUi < 90) return;   // 8Hz 帧到达节奏，DOM 不做 100fps 更新
    this.lastUi = now;
    if (typeof state === 'function') state = state();
    const m = frame.meta || {};
    const cols = frame.colonies || {};
    const list = cols.list || [];
    const cur = list.find(c => c.id === (cols.active ?? 0));

    // 资源胶囊
    setNum(this.resEls.pop, m.pop);
    setNum(this.resEls.food, m.food);
    setNum(this.resEls.wood, m.wood);
    setNum(this.resEls.stone, m.stone);
    setNum(this.resEls.happy, fmt(m.happy), '%');
    setText($('speedTag'), `×${m.speed ?? 1}`);
    for (const b of document.querySelectorAll('#speedSeg button'))
      setClass(b, 'on', Number(b.dataset.speed) === Number(m.speed ?? 1));

    // 日历（dayNum 含 <small> 子节点，按天号缓存重建）
    const dn = $('dayNum');
    if (dn && dn.dataset.day !== String(m.day ?? 1)) { dn.dataset.day = String(m.day ?? 1); dn.innerHTML = `${m.day ?? 1}<small>天</small>`; }
    setText($('clock'), m.clock || '00:00');
    setText($('phaseName'), m.phaseName || '白天');
    setText($('elapsed'), `已运行 ${fmt(m.elapsedDays, 1)} 天`);
    const dc = $('dayCursor');
    setStyle(dc, 'left', `${Math.max(0, Math.min(1, m.dayFrac ?? 0)) * 100}%`);

    // 议事厅
    const d = m.decree ?? 0;
    setText($('decreeName'), DECREE_NAMES[d] || '无决议');
    const orb = $('decreeOrb');
    setClass(orb, 'live', d !== 0);
    setText($('decreeSub'), d !== 0
      ? `共识生效 · 剩 ${fmt(Math.max(0, m.decreeRemain ?? 0))}s · ${REASON_NAMES[m.decreeReason ?? 0] || '维持现状'}`
      : (frame.council && frame.council.records && frame.council.records.length
          ? '上届会议已归档 · 等待下一次聚议' : '等待居民聚集商量'));
    const dt = $('decreeTrack');
    setStyle(dt, 'width', `${Math.max(0, Math.min(100, (m.decreeRemain ?? 0) / 60 * 100))}%`);
    setText($('adherence'), `${fmt(m.decreeAdherence)}%`);
    setText($('votes'), `${m.decreeWinnerVotes ?? 0}/${m.decreeVoters ?? 0}`);
    setText($('elders'), fmt(m.elders));
    setText($('shared'), (frame.council && frame.council.shared) || 0);
    setText($('meetTag'), `${m.meetings ?? 0} 次`);

    // 据点计划 / 政体：完整数据来自 gov 通道（1Hz），离线旧帧回退 meta 摘要
    const gov = frame.gov || {};
    const gl = gov.list || [];
    const g = gl.find(c => c.id === (gov.active ?? cols.active ?? 0)) || gl[0] || null;
    const p = (g && g.plan) || {};
    const regime = g ? g.regime : (m.regime ?? 0);
    setText($('regimeTag'), REGIME_NAMES[regime] || '未知制度');
    setText($('planName'), p.name || PLAN_NAMES[m.plan ?? 0] || '无计划');
    const pct = Math.round((p.ratio ?? m.planRatio ?? 0) * 100);
    setText($('planPct'), `${pct}%`);
    const ceremony = g ? (g.ceremonyKind === 1 ? '待受命' : g.ceremonyFor >= 0 ? '待就任' : '')
                       : '';
    const pending = g && g.planPending && !ceremony ? ' · 待立项' : '';
    setText($('planLeader'), `首领 ${(g && g.leaderName) || m.leaderName || '空缺'} · ${p.behavior || '—'}`
      + (ceremony ? ` · ${ceremony}` : '') + pending);
    setText($('planGoal'), `目标 ${p.baseline ?? 0} → ${p.target ?? 0}（当前 ${p.progress ?? 0}）`);
    setStyle($('planTrack'), 'width', `${Math.max(0, Math.min(100, pct))}%`);
    setText($('planRemain'), `${fmt(Math.max(0, p.remain ?? m.planRemain ?? 0))}s`);
    setText($('dynasty'), g ? g.dynasty : 0);
    setText($('electionCount'), g ? g.elections : (m.elections ?? 0));
    setText($('plansDone'), g ? g.plansDone : 0);
    setText($('stewardName'), g ? (g.stewardName || '空缺') : '空缺');
    setText($('appointments'), g ? g.appointments : 0);
    setText($('regimeBtn'), regime === 0 ? '改用选举制' : '改回世袭制');
    setText($('styleBtn'), `名册：${(gov.style || '中文姓名')}`);

    // 据点
    setText($('colonyName'), cur ? cur.name : '—');
    setText($('colonyCount'), `${list.length}/${cols.max ?? 24}`);
    const flag = $('colonyFlag');
    if (flag && cur) setStyle(flag, 'background', `#${(cur.tint >>> 0 & 0xffffff).toString(16).padStart(6, '0')}`);
    setText($('cPop'), cur ? cur.pop : 0);
    setText($('cFood'), cur ? (cur.food ?? 0) : 0);
    setText($('cWood'), cur ? (cur.wood ?? 0) : 0);
    setText($('cStone'), cur ? (cur.stone ?? 0) : 0);
    setText($('cRadius'), cols.radius ?? 22);
    // 单位面积容人限制：据点承载量与拥挤超量（与 C++ 每 tick 缓存同口径）
    const cap = m.carrying ?? 0, crowd = m.crowd ?? 0;
    setText($('cCarrying'), cap ? `${cur ? cur.pop : 0}/${cap}` : '—');
    setText($('cCrowd'), `${Math.round(crowd * 100)}%`);
    const crowdEl = $('cCrowd');
    if (crowdEl) crowdEl.style.color = crowd > 0.35 ? 'var(--danger)' : crowd > 0 ? 'var(--amber)' : '';
    this.renderColonyList(list, cols.active);

    // 气候
    setText($('climateMain'), `第${m.year ?? 1}年 ${m.seasonName ?? '春'}季 · ${m.weatherName ?? '晴'}`);
    setText($('climateSub'), `在途商队 ${m.caravans ?? 0} · 成交 ${m.tradeDeals ?? 0}`);

    // 夜间氛围、选址模式、连接状态
    const vg = $('vignette');
    setStyle(vg, 'opacity', String(0.32 + (m.night ?? 0) * 0.55));
    setClass(this.stage, 'placing', !!state.placingColony);
    setHidden($('placingHint'), !state.placingColony);
    const fb = $('foundBtn');
    setClass(fb, 'on', !!state.placingColony);
    const conn = $('conn');
    if (conn) {
      setClass(conn, 'off', !state.live);
      setText(conn.querySelector('span'), state.connText || '离线');
    }
    // 顶部工具按钮态
    for (const [a, on] of [['help', !!state.showHelp], ['debug', !!state.showDebug], ['charts', !!state.showCharts]])
      setClass(document.querySelector(`.icon-btn[data-action="${a}"]`), 'on', on);

    // 暂停按钮（跟随服务端真实状态）
    const paused = !!m.paused;
    setText($('pauseLabel'), paused ? '继续' : '暂停');
    const use = $('pauseBtn')?.querySelector('use');
    if (use) setAttr(use, 'href', paused ? '#i-play' : '#i-pause');

    this.drawMinimap(frame);
    this.renderLog(frame.log || []);
    this.renderInspector(frame, !state.live);
    this.syncDrawer(state);
    if (this.panel === 'debug') this.renderDebug(frame, state);
    if (this.panel === 'charts' && now - this.lastCharts > 220) {
      this.lastCharts = now; this.drawCharts(frame);
    }
    if (this.panel === 'help') setText($('drawerSub'), `${m.pop ?? 0} 位居民 · 第 ${m.day ?? 1} 天`);
  }

  renderColonyList(list, active) {
    const box = $('colonyList');
    if (!box) return;
    const key = list.map(c => `${c.id}:${c.name}`).join('|') + `/${active}`;
    if (box.dataset.key === key) return;
    box.dataset.key = key;
    box.replaceChildren();
    for (const c of list) {
      const b = document.createElement('button');
      b.className = 'colony-pill' + (c.id === active ? ' active' : '');
      b.dataset.id = String(c.id);
      b.textContent = c.name;
      b.title = `聚焦 ${c.name}`;
      box.append(b);
    }
  }

  renderLog(lines) {
    const box = $('logFeed');
    if (!box) return;
    const tail = lines.slice(-6).reverse();
    const key = tail.join('|');
    if (key === this.lastLog) return;
    this.lastLog = key;
    setText($('insLog'), lines.length ? `› ${lines[lines.length - 1]}` : '');
    // 节点池：首帧建 6 个槽，之后只改文本 / hidden，日志滚动不再产生 12 次 childList mutation
    if (!this.logSlots) {
      this.logSlots = [];
      for (let i = 0; i < 6; i++) {
        const d = document.createElement('div');
        d.className = 'log-line';
        box.append(d); this.logSlots.push(d);
      }
    }
    for (let i = 0; i < this.logSlots.length; i++) {
      const el = this.logSlots[i];
      if (i < tail.length) { setText(el, tail[i]); setHidden(el, false); }
      else setHidden(el, true);
    }
  }

  // ---------- 小地图：独立 canvas，不污染世界渲染 ----------
  drawMinimap(frame) {
    const c = this.mmCtx;
    if (!c) return;
    if (this.mmSrc !== frame.minimap) {
      const mm = decodeB64(frame.minimap || '');
      const img = c.createImageData(128, 128);
      for (let i = 0; i < 128 * 128; i++) {
        const col = MINIMAP[mm[i]] ?? MINIMAP[7];
        img.data[i * 4] = (col >> 16) & 255;
        img.data[i * 4 + 1] = (col >> 8) & 255;
        img.data[i * 4 + 2] = col & 255;
        img.data[i * 4 + 3] = 255;
      }
      this.mmImg = img; this.mmSrc = frame.minimap;
    }
    c.putImageData(this.mmImg, 0, 0);
    c.fillStyle = 'rgba(255,240,120,.85)';
    for (const [ax, ay] of (frame.dots || [])) c.fillRect(Math.floor(ax / 2), Math.floor(ay / 2), 1, 1);
    const v = frame.view;
    c.strokeStyle = 'rgba(255,255,255,.85)'; c.lineWidth = 1;
    c.strokeRect(v.x0 / 2, v.y0 / 2, Math.max(2, (v.x1 - v.x0) / 2), Math.max(2, (v.y1 - v.y0) / 2));
    for (const col of (frame.colonies?.list || [])) {
      const px = Math.floor(col.x / 2), py = Math.floor(col.y / 2);
      c.fillStyle = `#${(col.tint >>> 0 & 0xffffff).toString(16).padStart(6, '0')}`;
      c.fillRect(px - 2, py - 2, 5, 5);
      if (col.id === (frame.colonies.active ?? -1)) {
        c.strokeStyle = '#fff'; c.strokeRect(px - 4, py - 4, 9, 9);
      }
    }
  }

  // ---------- 选中居民：帧快照 + 按需拉取个体 context ----------
  renderInspector(frame, offline = false) {
    const sel = frame.sel;
    const box = $('inspector');
    if (!sel) { setHidden(box, true); this.lastSel = -2;
                setClass(this.stage, 'has-inspector', false); return; }
    setHidden(box, false);
    setClass(this.stage, 'has-inspector', true);
    // sel.title = "居民 #12 · 采果"，sel.sub = "草地 · 有屋 · 3岁… (x,y)"
    // 行为名在 title 里；原先误取 sub 首段，chip 显示成了地形名。
    const parts = (sel.title || '居民').split('·');
    setText($('insTitle'), parts[0].trim());
    setText($('insSub'), sel.sub || '');
    setText($('insBeh'), (parts.length > 1 ? parts[1] : '').trim() || '观察中');
    const needs = $('insNeeds');
    const bars = sel.bars || null;
    const key = bars ? bars.map(v => Math.round(v * 100)).join(',') : 'offline';
    if (needs.dataset.key !== key) {
      needs.dataset.key = key;
      needs.replaceChildren();
      if (!bars) {
        const tip = document.createElement('div');
        tip.className = 'ins-offline';
        tip.textContent = '离线快照不含逐人需求数据';
        needs.append(tip);
      }
      if (bars) for (let k = 0; k < 5; k++) {
        const row = document.createElement('div'); row.className = 'need';
        const name = document.createElement('span'); name.textContent = NEED_NAMES[k];
        const track = document.createElement('div'); track.className = 'track';
        const fill = document.createElement('i');
        fill.style.width = `${Math.max(0, Math.min(1, bars[k])) * 100}%`;
        fill.style.background = `linear-gradient(90deg, ${NEED_COLORS[k]}, #fff8)`;
        track.append(fill);
        const val = document.createElement('b'); val.textContent = `${Math.round(bars[k] * 100)}`;
        row.append(name, track, val); needs.append(row);
      }
    }
    const id = (frame.selected === undefined ? null : frame.selected) ?? frame.meta?.selected ?? -1;
    if (id !== this.lastSel) { this.lastSel = id; this.fetchContext(id, offline); }
  }

  async fetchContext(id, offline = false) {
    this.lastCtxId = id;
    const traits = $('insTraits'), ctx = $('insCtx');
    if (id < 0 || !traits || !ctx) return;
    if (offline) {
      // 离线回放不能去 /api/agents：那会拉到另一个在线世界的居民档案，造成错配
      traits.innerHTML = '<span class="trait">离线快照 · 无个体档案</span>';
      ctx.replaceChildren();
      return;
    }
    traits.innerHTML = '<span class="trait">读取中…</span>';
    ctx.replaceChildren();
    try {
      const r = await fetch(`/api/agents/${id}`);
      if (!r.ok) throw new Error('offline');
      const a = await r.json();
      if (this.lastCtxId !== id) return;   // 选择已变，丢弃过期响应
      const c = a.context;
      if (c) {
        traits.replaceChildren();
        const vals = [c.traits.caution, c.traits.sociability, c.traits.attachment, c.traits.industry];
        for (let k = 0; k < 4; k++) {
          const t = document.createElement('span'); t.className = 'trait';
          const pct = Math.round(vals[k] / 255 * 100);
          t.textContent = `${TRAIT_NAMES[k]} ${pct}%`;
          t.style.opacity = String(0.62 + vals[k] / 255 * 0.38);
          traits.append(t);
        }
        const items = [
          ['经验', `${c.experience} 次`], ['记忆', fmt(c.known * 100) + '%'],
          ['视野', `${a.vision} 格`], ['归属', `据点 #${a.colony}`],
          ['成败', c.outcome >= 0 ? `+${fmt(c.outcome * 100)}%` : `${fmt(c.outcome * 100)}%`]
        ];
        ctx.replaceChildren();
        for (const [k, v] of items) {
          const s = document.createElement('span');
          s.append(document.createTextNode(k + ' '));
          const b = document.createElement('b'); b.textContent = v; s.append(b);
          ctx.append(s);
        }
      } else traits.innerHTML = '<span class="trait">离线快照 · 无个体档案</span>';
    } catch {
      if (this.lastCtxId === id) {
        traits.replaceChildren();
        traits.innerHTML = '<span class="trait">离线快照 · 无个体档案</span>';
        ctx.replaceChildren();
      }
    }
  }

  // ---------- 抽屉 ----------
  syncDrawer(state) {
    const want = state.showCharts ? 'charts' : state.showDebug ? 'debug' : state.showHelp ? 'help' : null;
    if (want === this.panel) return;
    this.panel = want;
    const root = $('drawerRoot');
    setHidden(root, !want);
    for (const p of ['Help', 'Debug', 'Charts']) setHidden($('pane' + p), p.toLowerCase() !== want);
    const titles = { help: '操作指南', debug: '运行诊断', charts: '殖民地统计图' };
    setText($('drawerTitle'), titles[want] || '');
    if (want === 'charts') this.resizeCharts();
  }

  resizeCharts() {
    const cv = this.charts;
    if (!cv) return;
    const w = Math.max(280, cv.parentElement.clientWidth - 4);
    const h = w < 560 ? 520 : 500;
    const dpr = Math.min(2, devicePixelRatio || 1);
    cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr);
    cv.style.height = `${h}px`;
    const ctx = cv.getContext('2d');
    if (ctx.setTransform) ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  }

  drawCharts(frame) {
    const cv = this.charts;
    if (!cv) return;
    const ctx = cv.getContext('2d');
    const dpr = Math.min(2, devicePixelRatio || 1);
    drawCharts(ctx, frame, cv.width / dpr, cv.height / dpr);
  }

  renderDebug(frame, state) {
    const m = frame.meta || {}, box = $('debugGrid');
    if (!box) return;
    const budget = 1000 / (m.targetFps ?? 100);
    const groups = [
      ['渲染', [
        ['FPS', `${fmt(m.fps)} / ${m.targetFps ?? 100}`], ['帧耗时', `${fmt(m.frameMs, 2)} ms`],
        ['P95', `${fmt(m.frameP95, 2)} ms`], ['预算', `${budget.toFixed(1)} ms · ${m.frameBudgetOk ? '达标' : '未达标'}`],
        ['模拟 tick', `${fmt(m.tickMs, 2)} ms`], ['动画相位', fmt(m.animPhase, 3)]
      ]],
      ['世界', [
        ['人口', m.pop], ['AI 评估', `${m.evals}/tick`], ['寻路队列', m.queue],
        ['扩展节点', m.exp], ['数值修复', m.repairs ?? 0], ['地形版本', frame.terrainRevision ?? 0]
      ]],
      ['议事与视野', [
        ['平均视野', `${fmt(m.avgVision, 1)} 格`], ['共享资源', `${(frame.council && frame.council.shared) || 0} 处`],
        ['平均记忆', fmt(m.avgKnown, 2)], ['平均经验', fmt(m.avgExperience)],
        ['纪要', `${frame.council?.records?.length ?? 0}/${frame.council?.capacity ?? 0}`], ['决议', DECREE_NAMES[m.decree ?? 0]]
      ]],
      ['承载与生育', [
        ['人口 / 承载', `${m.pop ?? 0} / ${m.carrying ?? 0}`], ['拥挤超量', `${fmt((m.crowd ?? 0) * 100)}%`],
        ['可育居民', m.fertile ?? 0], ['累计出生', m.births ?? 0],
        ['局部密度上限', '6 人 / 25 格'], ['建屋容量加成', '+4 人 / 间']
      ]],
      ['死因分布', [
        ['饥饿', m.deathsHunger ?? 0], ['脱水', m.deathsThirst ?? 0],
        ['衰老', m.deathsAge ?? 0], ['疫病', m.deathsDisease ?? 0],
        ['失温', m.deathsCold ?? 0], ['过劳', m.deathsExhaustion ?? 0],
        ['难产', m.deathsBirth ?? 0], ['伤病', (m.deaths ?? 0) - (m.deathsHunger ?? 0) - (m.deathsThirst ?? 0)
          - (m.deathsAge ?? 0) - (m.deathsDisease ?? 0) - (m.deathsCold ?? 0)
          - (m.deathsExhaustion ?? 0) - (m.deathsBirth ?? 0)]
      ]],
      ['会话', [
        ['相机', `(${fmt(frame.view.camX)}, ${fmt(frame.view.camY)})`], ['缩放', `×${frame.view.zoom}`],
        ['帧源', state.srcName || '—'], ['渲染器', state.rendererName || '—'],
        ['帧序号', frame.seq ?? '—'], ['库存口径', `据点 #${m.activeColony ?? 0}`]
      ]]
    ];
    const html = groups.map(([g, items]) =>
      `<div class="dbg-sec">${g}</div><div class="dbg-grid">` +
      items.map(([k, v]) => {
        const cls = (k === '预算' && !m.frameBudgetOk) || (k === '数值修复' && (m.repairs ?? 0) > 0) ? 'warn'
          : (k === '预算' || k === '数值修复') ? 'good' : '';
        return `<div class="dbg-item ${cls}"><span>${k}</span><b>${v}</b></div>`;
      }).join('') + '</div>').join('');
    if (box.dataset.sig !== html) { box.dataset.sig = html; box.innerHTML = html; }
  }

  toast(msg) {
    const t = $('toast');
    if (!t) return;
    setText(t, msg);
    setHidden(t, false);
    clearTimeout(this.toastTimer);
    this.toastTimer = setTimeout(() => { setHidden(t, true); }, 2600);
  }
}

// ============================================================
// animation.js —— 统一动画调度（第五轮：为动画提供总的优化）
//
// 把此前分散在各处的时基收敛到一个时钟：
//   · 单一 rAF 循环 + 帧预算 → 目标帧率自适应
//   · 精灵位置帧间插值 → 30Hz 推帧也能画得平滑
//   · 全局相位 → 篝火 / 行走帧 / 气泡共用，不再各自为政
//   · 脏标记 → 无新帧、无交互、相位未变时不重复重绘
// ============================================================
const nowMs = () => (typeof performance !== 'undefined' ? performance.now() : Date.now());

export const ANIM_BASE_HZ = 6;          // 与 C++ ANIM_BASE_HZ 对齐
export const SPRITE_STRIDE = 1;         // 插值权重上限

export class AnimationDirector {
  constructor({ fps = 100, baseHz = ANIM_BASE_HZ } = {}) {
    // 目标帧率上限 120（高刷屏物理上限），下限 100：移动端 100fps 帧预算 10ms
    this.targetFps = Math.max(1, Math.min(120, fps));
    this.baseHz = baseHz;
    this.frameInterval = 1000 / this.targetFps;
    this.lastRender = 0;
    this.lastFrameAt = 0;
    this.lastPhase = -1;
    this.dirty = true;                  // 有交互/新帧时必须重画
    this.smoothedMs = 1000 / fps;
    this.positions = new Map();         // key → [fromX, fromY, toX, toY]
    this.fps = fps;
    this.rendered = 0;
    this.skipped = 0;
    this.degraded = false;
    this.continuous = false;        // 在线帧源才需要连续插值绘制
  }

  setContinuous(v) { this.continuous = !!v; this.dirty = true; }

  // 运行时调整目标帧率（如根据实测帧耗时自适应）
  setTargetFps(fps) {
    const v = Math.max(1, Math.min(120, fps));
    if (v === this.targetFps) return;
    this.targetFps = v;
    this.frameInterval = 1000 / v;
    this.degraded = false;
    this.dirty = true;
  }

  // 每收到一帧新数据调用：以「上一刻的显示位置」为插值起点
  accept(sprites, now = nowMs()) {
    const next = new Map();
    for (let i = 0; i < sprites.length; i++) {
      const s = sprites[i];
      const key = s[6] >= 0 ? 'a' + s[6] : 'r' + i + ':' + s[0].toFixed(1) + ',' + s[1].toFixed(1);
      const old = this.positions.get(key);
      // 老条目若存在，用其当前插值位置作为新起点，避免帧率抖动时回跳
      const alpha = this.lastFrameAt ? Math.min(1, (now - this.lastFrameAt) / (this.serverInterval || 33)) : 1;
      const fx = old ? old[0] + (old[2] - old[0]) * alpha : s[0];
      const fy = old ? old[1] + (old[3] - old[1]) * alpha : s[1];
      // 距离过大（重生/换世界）不做插值，直接跳
      const far = Math.abs(s[0] - fx) + Math.abs(s[1] - fy) > 4;
      next.set(key, far ? [s[0], s[1], s[0], s[1]] : [fx, fy, s[0], s[1]]);
    }
    this.positions = next;
    if (this.lastFrameAt) this.serverInterval = Math.max(16, Math.min(200, now - this.lastFrameAt));
    this.lastFrameAt = now;
    this.dirty = true;
  }

  markDirty() { this.dirty = true; }

  // 返回本轮是否应该绘制，以及统一的插值/相位参数
  tick(now = nowMs(), force = false) {
    // 冷启动：首个 now 可能距 0 很远（performance.now 已在数百 ms），
    // 若直接计入平滑帧时会误触发降频，这里只建立时基、不出帧。
    if (this.lastRender === 0 && !force) { this.lastRender = now; this.skipped++; return null; }
    const dt = now - this.lastRender;
    // 离线静止：无新帧 / 无交互就完全不重绘（省电，也避免空转占 CPU）
    if (!force && !this.dirty && !this.continuous) { this.skipped++; return null; }
    // 新帧（dirty）也守目标帧率，但 dirty 不清，下一轮必定补画。
    // 0.8 而非 0.85：120Hz 屏 rAF 间隔 8.33ms，目标 100fps(10ms) 时不应被误跳。
    if (!force && dt < this.frameInterval * 0.8) { this.skipped++; return null; }
    this.smoothedMs = this.smoothedMs * 0.9 + Math.max(1, dt) * 0.1;
    const fps = 1000 / Math.max(1, this.smoothedMs);
    // 帧预算连续吃紧时自动降频，优先保住模拟/网络线程；降级下限 60 而非 30
    if (this.smoothedMs > this.frameInterval * 1.8) this.degraded = true;
    else if (this.smoothedMs < this.frameInterval * 1.15) this.degraded = false;
    this.frameInterval = 1000 / (this.degraded ? Math.max(60, this.targetFps / 2) : this.targetFps);
    this.fps = fps;
    this.lastRender = now;
    this.dirty = false;
    this.rendered++;
    const alpha = this.lastFrameAt
      ? Math.max(0, Math.min(1, (now - this.lastFrameAt) / (this.serverInterval || 33))) : 1;
    const phase = ((now / 1000) * this.baseHz) % 1;
    const changed = Math.abs(phase - this.lastPhase) > 0.001;
    this.lastPhase = phase;
    return { alpha, phase, changed, fps, now, degraded: this.degraded,
             position: (s, i, a) => this.position(s, i, a),
             stats: () => this.stats() };
  }

  // 零分配版本：写入调用方复用的 2 元缓冲，避免 100fps × 上千精灵的 GC 抖动
  positionInto(s, i, alpha, out) {
    if (alpha >= SPRITE_STRIDE) { out[0] = s[0]; out[1] = s[1]; return out; }
    const key = s[6] >= 0 ? 'a' + s[6] : 'r' + i + ':' + s[0].toFixed(1) + ',' + s[1].toFixed(1);
    const p = this.positions.get(key);
    if (!p) { out[0] = s[0]; out[1] = s[1]; return out; }
    out[0] = p[0] + (p[2] - p[0]) * alpha;
    out[1] = p[1] + (p[3] - p[1]) * alpha;
    return out;
  }

  // 精灵插值位置（资源精灵无 id 时返回原坐标）
  position(s, i, alpha) {
    if (alpha >= SPRITE_STRIDE) return [s[0], s[1]];
    const key = s[6] >= 0 ? 'a' + s[6] : 'r' + i + ':' + s[0].toFixed(1) + ',' + s[1].toFixed(1);
    const p = this.positions.get(key);
    if (!p) return [s[0], s[1]];
    return [p[0] + (p[2] - p[0]) * alpha, p[1] + (p[3] - p[1]) * alpha];
  }

  stats() {
    return { fps: this.fps, rendered: this.rendered, skipped: this.skipped,
             degraded: this.degraded, tracked: this.positions.size };
  }
}

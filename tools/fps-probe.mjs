// ============================================================
// fps-probe.mjs —— 服务端主动推帧率达标探针
//
// 连真实 C++ 后端的 /ws，统计单位时间内 frame 消息数与下行带宽。
// 用于验证「100Hz 推帧」目标（对应移动端 100fps 渲染节拍的数据源节奏）。
// 用法: node tools/fps-probe.mjs [http://127.0.0.1:18099] [期望Hz=100] [采样ms=2000]
// ============================================================
let WSImpl = globalThis.WebSocket;
if (!WSImpl) {
  for (const m of ['undici', 'node:undici']) {
    try { WSImpl = (await import(m)).WebSocket; break; } catch { /* 继续尝试 */ }
  }
}
if (!WSImpl) { console.error('需要 Node 22+ 或 undici 提供 WebSocket'); process.exit(1); }

const BASE = process.argv[2] || process.env.COLONY_URL || 'http://127.0.0.1:18099';
const EXPECT = Number(process.argv[3]) || 100;
const DURATION = Number(process.argv[4]) || 2000;
const WSURL = BASE.replace(/^http/, 'ws') + '/ws';

const ws = new WSImpl(WSURL);
let frames = 0, bytes = 0, started = 0, handshaken = false;
const sleep = ms => new Promise(r => setTimeout(r, ms));

ws.onmessage = (e) => {
  const raw = typeof e.data === 'string' ? e.data : '';
  if (!handshaken) {
    if (raw.includes('"type":"handshake"')) { handshaken = true; started = performance.now(); }
    return;
  }
  if (raw.includes('"type":"frame"')) { frames++; bytes += raw.length; }
};
await new Promise((resolve, reject) => {
  ws.onopen = resolve;
  ws.onerror = reject;
  setTimeout(() => reject(new Error('WS 连接超时')), 6000);
});
await sleep(DURATION + 200);
const elapsed = (performance.now() - started) / 1000;
const hz = frames / elapsed;
const mbps = bytes / elapsed / (1024 * 1024);
console.log(`采样 ${elapsed.toFixed(2)}s · 帧 ${frames} · 实测 ${hz.toFixed(1)}Hz`
  + ` · 下行 ${mbps.toFixed(3)} MiB/s/客户端`);
// 允许 10% 调度抖动；服务端 poll 5ms 超时在高 Hz 下属正常损耗
const ok = hz >= EXPECT * 0.9;
console.log(`${ok ? 'PASS' : 'FAIL'}  目标 ${EXPECT}Hz（容差 10% → ${(EXPECT * 0.9).toFixed(0)}Hz）`);
ws.close();
process.exit(ok ? 0 : 1);

// ============================================================
// local-e2e.mjs —— Termux / 本地单用户模式端到端验证
//
// 不带 --admin-token 启动后端（等价于 termux-setup.sh 的默认启动方式），
// 验证「帮助面板上的管理员命令真的可用」、版本、降频与恢复语义。
// 用法: node tools/local-e2e.mjs [server 二进制路径]
// ============================================================
import { spawn } from 'node:child_process';
import { CMD } from '../frontends/web/palette.js';

const BIN = process.argv[2] || './build/colony_server';
const PORT = 18102;
const BASE = `http://127.0.0.1:${PORT}`;
let fails = 0;
const check = (name, ok) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}`); if (!ok) fails++; };
const sleep = ms => new Promise(r => setTimeout(r, ms));

const proc = spawn(BIN, ['--port', String(PORT), '--seed', '2026', '--agents', '400', '--fps', '15'],
  { stdio: 'ignore' });
let ws = null;
try {
  let health = null;
  for (let i = 0; i < 40; i++) {
    try { health = await (await fetch(BASE + '/api/health')).json(); if (health.ok) break; } catch {}
    await sleep(100);
  }
  check('本地模式后端启动', health && health.ok === true);
  check('版本重置为 0.0.1.alpha.1', health.version === '0.0.1.alpha.1' && health.fps === 15);

  ws = new WebSocket(`ws://127.0.0.1:${PORT}/ws`);
  const msgs = [];
  ws._msgs = msgs;
  ws.onmessage = e => msgs.push(JSON.parse(e.data));
  // since 可显式指定起点：服务端「rehandshake + handshake」常在同一批到达，
  // 连续两次 waitFor 若各取自己的起点，会漏掉同批的第二条。
  const waitFor = (pred, ms = 4000, since = msgs.length) => new Promise((resolve, reject) => {
    const from = since;                // 只看起点之后的新消息，避免命中旧帧
    const t0 = Date.now();
    const iv = setInterval(() => {
      const h = msgs.slice(from).find(pred);
      if (h) { clearInterval(iv); resolve(h); }
      else if (Date.now() - t0 > ms) { clearInterval(iv); reject(new Error('waitFor 超时')); }
    }, 20);
  });
  await waitFor(d => d.type === 'handshake');
  const hello = msgs.find(d => d.type === 'hello');
  check('WS 自动建会话', hello && hello.sid > 0);
  await sleep(400);
  const frames = () => msgs.filter(d => d.type === 'frame');
  check('15Hz 主动推帧', frames().length >= 4 && frames().length <= 9);

  // 1) 暂停：服务端真的暂停模拟（不是前端假暂停）
  ws.send(JSON.stringify({ type: CMD.Pause }));
  const pausedFrame = await waitFor(d => d.type === 'frame' && d.meta && d.meta.paused === 1, 3000);
  check('空格/Pause 让服务端真实暂停', !!pausedFrame);
  const tickA = (await (await fetch(BASE + '/api/health')).json()).tick;
  await sleep(300);
  const tickB = (await (await fetch(BASE + '/api/health')).json()).tick;
  check('暂停时模拟时钟停走', tickB === tickA);
  ws.send(JSON.stringify({ type: CMD.Pause }));
  await waitFor(d => d.type === 'frame' && d.meta && d.meta.paused === 0, 3000);
  check('再次 Pause 恢复', true);

  // 2) 速度命令
  ws.send(JSON.stringify({ type: CMD.Speed4 }));
  const sp = await waitFor(d => d.type === 'frame' && d.meta && d.meta.speed === 4, 3000);
  check('速度命令生效', !!sp);
  ws.send(JSON.stringify({ type: CMD.Speed1 }));

  // 3) 新世界 → 全客户端重握手
  const rev0 = hello.terrainRevision;
  const mark = msgs.length;
  ws.send(JSON.stringify({ type: CMD.NewWorld }));
  const re = await waitFor(d => d.type === 'rehandshake' && d.terrainRevision > rev0, 4000, mark);
  const hs2 = await waitFor(d => d.type === 'handshake' && d.revision > rev0, 4000, mark);
  check('N 触发 rehandshake 与新握手', !!re && !!hs2);

  // 4) 恶意命令仍被拒（开放管理员 ≠ 放松校验）
  ws.send(JSON.stringify({ type: CMD.SetViewport, a: 128, b: 128, i: 2, j: 99999, k: 99999 }));
  const bad = await waitFor(d => d.type === 'error' && d.code === 'invalid_command', 3000);
  check('越界视口仍被拒绝', !!bad);

  // 5) resync 独立冷却仍生效
  for (let i = 0; i < 6; i++) ws.send(JSON.stringify({ resync: 1 }));
  await sleep(300);
  const acks = msgs.filter(d => d.type === 'resync_ack').length;
  const cools = msgs.filter(d => d.type === 'error' && d.code === 'resync_cooldown').length;
  check('resync 冷却防关键帧放大', acks === 1 && cools >= 4);

  // 6) 降频频率（15Hz → meta≈7.5Hz / dots≈5Hz / log≈2Hz）
  const t0 = Date.now(), n0 = frames().length;
  await sleep(2000);
  const got = frames().slice(n0), sec = (Date.now() - t0) / 1000;
  const metaHz = got.filter(f => f.meta !== null).length / sec;
  const dotsHz = got.filter(f => f.dots !== null).length / sec;
  const logHz = got.filter(f => f.log !== null).length / sec;
  check('15Hz 下 meta 约 8Hz', metaHz >= 6 && metaHz <= 9);
  check('15Hz 下 dots 约 5Hz', dotsHz >= 4 && dotsHz <= 6.5);
  check('15Hz 下 log 约 2Hz', logHz >= 1.4 && logHz <= 3);
  console.log(`      [降频实测 meta ${metaHz.toFixed(2)}Hz / dots ${dotsHz.toFixed(2)}Hz / log ${logHz.toFixed(2)}Hz]`);
} catch (e) {
  console.log('FAIL  本地模式端到端异常:', e.message);
  if (ws) {
    console.log('      最近消息:', JSON.stringify((ws._msgs || []).slice(-6)));
  }
  fails++;
} finally {
  if (ws) ws.close();
  proc.kill('SIGTERM');
}
console.log(`\n${fails ? '存在失败' : '全部通过'}（失败 ${fails} 项）`);
process.exit(fails ? 1 : 0);

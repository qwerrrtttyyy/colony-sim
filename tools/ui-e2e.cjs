// ============================================================
// ui-e2e.cjs —— 真实浏览器里的 DOM HUD / 响应式 / 交互回归
//   与 mock-canvas 的 webcheck 互补：这里检查布局、抽屉、菜单、
//   选中面板、夜间氛围、多视口溢出与叠压、命令与键盘的即时反馈。
//   用法：node tools/ui-e2e.cjs http://127.0.0.1:18090 [--shots dir]
// ============================================================
const puppeteer = require('puppeteer');

const BASE = process.argv[2] || 'http://127.0.0.1:18090';
const shotArg = process.argv.indexOf('--shots');
const SHOTS = shotArg > 0 ? process.argv[shotArg + 1] : '';
let fails = 0;
const check = (name, ok) => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${name}`);
  if (!ok) ++fails;
};
const sleep = (ms) => new Promise(r => setTimeout(r, ms));

async function open(b, w, h, mobile) {
  const p = await b.newPage();
  const errs = [];
  p.on('pageerror', e => errs.push(String(e)));
  p.on('console', m => { if (m.type() === 'error') errs.push(m.text()); });
  p.on('response', r => { if (r.status() >= 400) errs.push(`${r.status()} ${r.url()}`); });
  await p.setViewport({ width: w, height: h, deviceScaleFactor: 1,
                        isMobile: mobile, hasTouch: mobile });
  await p.goto(BASE + '/', { waitUntil: 'networkidle2' });
  await sleep(2200);
  return { p, errs };
}

// 布局不变量：画布恰好填满「顶栏与动作坞之间」，页面不产生滚动
async function layout(p) {
  return p.evaluate(() => {
    const top = document.querySelector('.topbar').getBoundingClientRect();
    const cv = document.querySelector('#view').getBoundingClientRect();
    const dock = document.querySelector('.dock').getBoundingClientRect();
    const rail = document.querySelector('.rail-left').getBoundingClientRect();
    const band = document.querySelector('.resources').getBoundingClientRect();
    const cards = [...document.querySelectorAll('.rail-left .card')].map(e => e.getBoundingClientRect());
    const res = [...document.querySelectorAll('.res')].map(e => e.getBoundingClientRect());
    return {
      topH: top.height, cvTop: cv.top, cvBottom: cv.bottom, dockTop: dock.top,
      cvW: cv.width, cvH: cv.height,
      scrollH: document.documentElement.scrollHeight,
      scrollW: document.documentElement.scrollWidth,
      winH: innerHeight, winW: innerWidth,
      railH: rail.height, railW: rail.width, railTop: rail.top,
      // 情报卡是否落在可见舞台内（横滑容器内超出的算不可见，允许部分）
      cardsVisible: cards.filter(c => c.top >= 0 && c.bottom <= innerHeight
        && c.left >= -2 && c.right <= innerWidth + 2).length,
      cards: cards.length,
      // 资源胶囊是否完整落在横滑带内
      resVisible: res.filter(r => r.left >= band.left - 2 && r.right <= band.right + 2).length,
      res: res.length
    };
  });
}

// 深交互检查：抽屉、菜单、选址、检视卡
async function deepChecks(b, label, w, h, mobile) {
  const { p, errs } = await open(b, w, h, mobile);
  const L = await layout(p);
  check(`${label}·页面无纵向溢出`, L.scrollH <= L.winH + 1);
  check(`${label}·页面无横向溢出`, L.scrollW <= L.winW + 1);
  check(`${label}·画布填满顶栏与动作坞之间`,
    Math.abs(L.cvTop - L.topH) <= 1 && Math.abs(L.cvBottom - L.dockTop) <= 1);
  check(`${label}·画布尺寸为正`, L.cvW > 200 && L.cvH > 200);

  const res = await p.evaluate(() => ({
    vals: [...document.querySelectorAll('.res-val')].map(e => e.textContent),
    cards: document.querySelectorAll('.rail-left .card').length,
    mm: !!document.querySelector('#minimap'),
    dockBtns: document.querySelectorAll('.dock-btn').length,
    cssLoaded: getComputedStyle(document.querySelector('.topbar')).backdropFilter !== '',
    conn: document.querySelector('#conn span').textContent
  }));
  check(`${label}·样式表已加载`, res.cssLoaded);
  check(`${label}·资源胶囊已填充`, res.vals.length === 5 && res.vals.every(v => v && v !== '—'));
  check(`${label}·信息卡与小地图齐全`, res.cards === 4 && res.mm);
  check(`${label}·动作坞命令齐备`, res.dockBtns >= 9);
  check(`${label}·连接状态非初始值`, res.conn && res.conn !== '连接中');
  const helpTxt = await p.evaluate(() => document.querySelector('#paneHelp').textContent);
  check(`${label}·操作指南说明承载与生育`, helpTxt.includes('承载量') && helpTxt.includes('生育')
    && helpTxt.includes('15 种行为'));

  // 抽屉：帮助 / 调试 / 统计图
  await p.click('.icon-btn[data-action="help"]'); await sleep(350);
  let d = await p.evaluate(() => ({ open: !document.querySelector('#drawerRoot').hidden,
    title: document.querySelector('#drawerTitle').textContent,
    help: !document.querySelector('#paneHelp').hidden,
    bodyW: document.querySelector('.drawer-body').scrollWidth,
    clientW: document.querySelector('.drawer-body').clientWidth }));
  check(`${label}·帮助抽屉打开且无横向溢出`, d.open && d.title === '操作指南' && d.help && d.bodyW <= d.clientW + 1);
  if (SHOTS) await p.screenshot({ path: `${SHOTS}/ui-${mobile ? 'mobile' : 'desktop'}-help.png` });

  await p.click('.close-btn'); await sleep(250);
  await p.click('.icon-btn[data-action="debug"]'); await sleep(350);
  d = await p.evaluate(() => ({ title: document.querySelector('#drawerTitle').textContent,
    txt: document.querySelector('#debugGrid').textContent }));
  check(`${label}·诊断抽屉含个体 context 指标`, d.title === '运行诊断' && d.txt.includes('平均记忆') && d.txt.includes('平均视野'));
  check(`${label}·诊断抽屉含承载量与死因分布`,
    d.txt.includes('承载与生育') && d.txt.includes('人口 / 承载')
    && d.txt.includes('死因分布') && d.txt.includes('疫病') && d.txt.includes('难产'));
  d = await p.evaluate(() => ({ carrying: document.querySelector('#cCarrying').textContent,
    crowd: document.querySelector('#cCrowd').textContent }));
  check(`${label}·据点卡显示承载与拥挤`, /^\d+\/\d+$/.test(d.carrying) && /%$/.test(d.crowd));

  await p.click('.close-btn'); await sleep(200);
  await p.click('.icon-btn[data-action="charts"]'); await sleep(600);
  d = await p.evaluate(() => {
    const c = document.querySelector('#chartsCanvas');
    const ctx = c.getContext('2d');
    const px = ctx.getImageData(0, 0, Math.min(80, c.width), Math.min(80, c.height)).data;
    let nonEmpty = 0; for (let i = 3; i < px.length; i += 4) if (px[i]) nonEmpty++;
    return { title: document.querySelector('#drawerTitle').textContent,
             w: c.width, h: c.height, nonEmpty };
  });
  check(`${label}·统计图抽屉实际绘制`, d.title === '殖民地统计图' && d.w > 200 && d.nonEmpty > 0);
  if (SHOTS) await p.screenshot({ path: `${SHOTS}/ui-${mobile ? 'mobile' : 'desktop'}-charts.png` });
  await p.click('.close-btn'); await sleep(200);

  // 帧源菜单（原生 select 已移除）
  await p.click('#sourceBtn'); await sleep(200);
  d = await p.evaluate(() => ({ open: !document.querySelector('#sourceMenu').hidden,
    items: document.querySelectorAll('.src-item').length,
    selects: document.querySelectorAll('select').length }));
  check(`${label}·自定义帧源菜单替代原生选择框`, d.open && d.items === 3 && d.selects === 0);
  await p.click('#sourceBtn'); await sleep(150);

  // 选址模式反馈：交互必须立刻刷新，不等下一次节流
  await p.click('[data-action="found"]'); await sleep(120);
  d = await p.evaluate(() => ({ hint: !document.querySelector('#placingHint').hidden,
    placing: document.querySelector('#stage').classList.contains('placing') }));
  check(`${label}·建据点选址即时反馈`, d.hint && d.placing);
  await p.click('[data-action="found"]'); await sleep(200);

  // 选中居民：点人群密集处，等服务端帧带回 sel 与个体 context
  let selected = false;
  for (const [x, y] of mobile ? [[190, 260], [150, 330], [230, 200]] : [[700, 300], [740, 250], [660, 350]]) {
    await p.mouse.click(x, y); await sleep(450);
    selected = await p.evaluate(() => !document.querySelector('#inspector').hidden);
    if (selected) break;
  }
  check(`${label}·点选居民打开检视卡`, selected);
  if (selected) {
    await sleep(500);
    const ins = await p.evaluate(() => ({
      needs: document.querySelectorAll('#insNeeds .need').length,
      traits: [...document.querySelectorAll('#insTraits .trait')].map(e => e.textContent),
      ctx: document.querySelector('#insCtx').textContent,
      title: document.querySelector('#insTitle').textContent,
      chip: document.querySelector('#insBeh').textContent,
      sub: document.querySelector('#insSub').textContent
    }));
    check(`${label}·检视卡含需求条与个体 context`, ins.needs === 5 && ins.traits.length === 4
      && ins.ctx.includes('经验'));
    // 行为 chip 必须来自 title 的行为段，不能误取 sub 的地形名
    check(`${label}·检视卡行为 chip 取自动作名而非地形`,
      /^居民 #\d+$/.test(ins.title) && ins.chip.length > 0 && ins.chip !== '观察中'
      && ins.chip !== ins.sub.split('·')[0].trim());
    if (SHOTS) await p.screenshot({ path: `${SHOTS}/ui-${mobile ? 'mobile' : 'desktop'}-inspector.png` });
  }
  if (SHOTS) await p.screenshot({ path: `${SHOTS}/ui-${mobile ? 'mobile' : 'desktop'}.png` });

  check(`${label}·无脚本错误`, errs.length === 0);
  if (errs.length) console.log('      [console]', errs.slice(0, 3).join(' | '));
  await p.close();
}

// 布局矩阵：只验不变量，覆盖短视口 / 超窄 / 平板 / 宽屏
async function matrixChecks(b) {
  for (const [label, w, h, mobile, minCards, minRes] of [
    ['超窄 320', 320, 568, true, 3, 4],
    ['横屏 844', 844, 390, true, 4, 5],
    ['平板 768', 768, 1024, true, 4, 4],
    ['宽屏 1920', 1920, 1080, false, 4, 5]
  ]) {
    const { p, errs } = await open(b, w, h, mobile);
    const L = await layout(p);
    check(`${label}·无溢出且画布对齐`, L.scrollH <= L.winH + 1 && L.scrollW <= L.winW + 1
      && Math.abs(L.cvTop - L.topH) <= 1 && Math.abs(L.cvBottom - L.dockTop) <= 1);
    // 短视口的关键回归：情报轨改横滑后四张卡都不再被舞台裁掉
    check(`${label}·情报卡未被舞台裁切`, L.cardsVisible >= minCards);
    check(`${label}·资源胶囊可见`, L.resVisible >= minRes);
    check(`${label}·情报轨高度不吞掉舞台`, L.railH < L.cvH);
    check(`${label}·无脚本错误与资源 404`, errs.length === 0);
    if (errs.length) console.log('      [console]', errs.slice(0, 3).join(' | '));
    if (SHOTS) await p.screenshot({ path: `${SHOTS}/ui-matrix-${w}x${h}.png` });
    await p.close();
  }
}

// 命令与键盘的即时反馈（桌面单页连续操作）
async function interactionChecks(b) {
  const { p, errs } = await open(b, 1280, 800, false);
  const state = () => p.evaluate(() => ({
    speed: document.querySelector('#speedTag').textContent,
    pause: document.querySelector('#pauseLabel').textContent,
    toast: document.querySelector('#toast').hidden ? '' : document.querySelector('#toast').textContent,
    drawer: document.querySelector('#drawerRoot').hidden ? '' : document.querySelector('#drawerTitle').textContent,
    onHelp: document.querySelector('.icon-btn[data-action="help"]').classList.contains('on'),
    onDebug: document.querySelector('.icon-btn[data-action="debug"]').classList.contains('on'),
    onCharts: document.querySelector('.icon-btn[data-action="charts"]').classList.contains('on'),
    placing: document.querySelector('#stage').classList.contains('placing')
  }));

  await p.click('[data-speed="2"]'); await sleep(350);
  let s = await state();
  check('交互·速度 ×2 生效', s.speed === '×2');
  await p.click('[data-action="pause"]'); await sleep(350);
  s = await state();
  check('交互·暂停按钮跟随服务端状态', s.pause === '继续');
  await p.click('[data-action="pause"]'); await sleep(350);
  check('交互·继续恢复', (await state()).pause === '暂停');
  await p.click('[data-action="save"]'); await sleep(200);
  check('交互·存档即时 toast', (await state()).toast === '已保存世界');

  await p.keyboard.press('F3'); await sleep(250);
  s = await state();
  check('交互·F3 打开诊断且图标态同步', s.drawer === '运行诊断' && s.onDebug && !s.onHelp);
  await p.keyboard.press('Escape'); await sleep(250);
  s = await state();
  check('交互·Esc 关闭抽屉与图标态', s.drawer === '' && !s.onDebug && !s.onHelp);
  await p.keyboard.press('g'); await sleep(350);
  s = await state();
  check('交互·G 打开统计图', s.drawer === '殖民地统计图' && s.onCharts);
  await p.keyboard.press('g'); await sleep(300);
  check('交互·再按 G 关闭', (await state()).drawer === '');
  await p.keyboard.press('h'); await sleep(300);
  check('交互·H 打开操作指南', (await state()).drawer === '操作指南');
  await p.keyboard.press('h'); await sleep(250);

  // 抽屉互斥：开帮助后开调试，不应同时亮两个图标
  await p.click('.icon-btn[data-action="help"]'); await sleep(200);
  await p.click('.close-btn'); await sleep(150);
  await p.click('.icon-btn[data-action="debug"]'); await sleep(250);
  s = await state();
  check('交互·抽屉互斥', s.onDebug && !s.onHelp && !s.onCharts);
  await p.click('.close-btn'); await sleep(150);

  check('交互·全程无脚本错误', errs.length === 0);
  if (errs.length) console.log('      [console]', errs.slice(0, 3).join(' | '));
  await p.close();
}

// 运行时卫生：DOM 写入差分是否生效、节点数是否泄漏、离线帧源是否诚实降级
async function runtimeChecks(b) {
  const p = await b.newPage();
  const errs = [], api = [];
  p.on('pageerror', e => errs.push(String(e)));
  p.on('request', r => { if (r.url().includes('/api/agents/')) api.push(r.url()); });
  await p.setViewport({ width: 1280, height: 800, deviceScaleFactor: 1 });
  await p.goto(BASE + '/', { waitUntil: 'networkidle2' }); await sleep(1500);

  await p.evaluate(() => {
    window.__mut = 0;
    window.__obs = new MutationObserver(ms => { window.__mut += ms.length; });
    window.__obs.observe(document.body, { subtree: true, childList: true,
      attributes: true, characterData: true });
    window.__nodes = document.querySelectorAll('*').length;
  });
  await sleep(3000);
  const rt = await p.evaluate(() => {
    window.__obs.disconnect();
    return { mut: window.__mut, nodes: document.querySelectorAll('*').length,
             before: window.__nodes };
  });
  // 优化前约 98 次/秒（无条件 hidden/href/class/style 写入 + 日志全量重建）
  check('运行时·DOM 变更仅为真实数据变化', rt.mut / 3 < 60);
  check('运行时·DOM 节点数不泄漏', rt.nodes === rt.before);

  // 离线帧源：选人要出检视卡，但不能去 /api/agents 拉在线世界的档案
  await p.click('#sourceBtn'); await sleep(150);
  await p.click('.src-item[data-name="json"]'); await sleep(900);
  let hit = false, st = {};
  for (const [x, y] of [[700, 300], [640, 340], [760, 260], [600, 400], [700, 400]]) {
    await p.mouse.click(x, y); await sleep(300);
    st = await p.evaluate(() => ({
      ins: !document.querySelector('#inspector').hidden,
      title: document.querySelector('#insTitle').textContent,
      needs: document.querySelector('#insNeeds').textContent.trim(),
      traits: document.querySelector('#insTraits').textContent
    }));
    if (st.ins) { hit = true; break; }
  }
  check('离线·帧源 json 选人打开检视卡', hit && /^居民 #\d+$/.test(st.title));
  check('离线·需求区诚实标注快照不含数据', st.needs.includes('离线快照不含逐人需求数据'));
  check('离线·个体档案不串到在线 API', st.traits.includes('离线快照 · 无个体档案') && api.length === 0);
  check('运行时·全程无脚本错误', errs.length === 0);
  if (errs.length) console.log('      [console]', errs.slice(0, 3).join(' | '));
  await p.close();
}

(async () => {
  const b = await puppeteer.launch({ headless: true,
    args: ['--no-sandbox', '--disable-dev-shm-usage'] });
  await deepChecks(b, '桌面', 1280, 800, false);
  await deepChecks(b, '手机', 390, 844, true);
  await matrixChecks(b);
  await interactionChecks(b);
  await runtimeChecks(b);
  await b.close();
  console.log(fails ? `存在失败（失败 ${fails} 项）` : '全部通过（失败 0 项）');
  process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });

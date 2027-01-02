# 浏览器渲染前端（前后端结构 · WebSocket） · v0.0.1.alpha.3

模拟跑在 C++ 后端服务里，浏览器只负责渲染与输入。核心输出帧快照，浏览器上行命令，
双方通过**一条 WebSocket 单连接双向**通信：服务端默认 30Hz 主动推帧（`--fps` 可调至 100/120Hz，见根目录 README「移动端 100fps 性能」），客户端不发轮询请求。

## 快速开始

```bash
cd <项目根>
make server
./build/colony_server --port 8088 --seed 2026 --agents 800
# 浏览器打开 http://localhost:8088/
```

后端**同时托管本目录的静态文件与 WebSocket 端点**，一个端口即可完整游玩，
不需要 WASM 工具链、不需要 Node、不需要额外 HTTP 服务。
页面默认挂 `ws` 帧源；顶栏帧源菜单里另有 `remote`（HTTP 轮询回退）与 `json`（离线快照夹具）。

前后端分离部署时：`RemoteFrameSource.create({ base })` 或
`WebSocketFrameSource.create({ wsUrl: 'ws://后端地址/ws' })`，后端已带 CORS 头。

## WebSocket 协议（`/ws`）

连上即自动完成会话创建与静态握手，**无需先发 join**：

```
浏览器 ──── GET /ws (Upgrade: websocket) ───▶ 服务端
浏览器 ◀──── 101 Switching Protocols ───────── 服务端
浏览器 ◀──── {"type":"hello","sid":1,"seq":...,"tick":...,"terrainRevision":2}
浏览器 ◀──── {"type":"handshake", ...全图 biome/elev/minimap/常量...}
浏览器 ◀──── {"type":"frame", ...增量帧...}        （服务端 30Hz 主动推）
浏览器 ──── {"type":10,"a":3,"b":1,...} ───────▶ 服务端（命令上行）
```

消息类型：

| `type` | 方向 | 内容 |
| --- | --- | --- |
| `hello` | S→C | `sid / seq / tick / terrainRevision` |
| `handshake` | S→C | 一次：全图 `biome`/`elev`（base64）、128×128 `minimap`、世界与常量、`revision` |
| `frame` | S→C | 30Hz 增量帧（结构见下） |
| `rehandshake` | S→C | 地形版本变更，随后紧跟新的 `handshake` |
| `error` | S→C | `invalid_command` / `rate_limit` / `bad_session` / `session_limit` |
| `resync_ack` | S→C | 收到 `{"resync":1}` 后确认，随后紧跟关键帧 |
| 命令枚举数值 | C→S | `{type,a,b,i,j,k}`，`type` 为 `Cmd` 整数值 |
| `{"resync":1}` | C→S | 丢帧后请求重发关键帧（1 秒冷却，不占命令限流额度） |
| `pong` | S→C | 响应文本 ping |

帧另带每帧 `selected`（选中环立即响应，不再等降频 meta）与 `version`（服务端版本）。

WS 控制帧：ping→pong 自动响应，close 正常关闭；客户端→服务端帧必须 masked，
支持 7/16/64 位长度与分片消息（RFC 6455 子集，见 `frontends/net/ws.hpp`）。

**本地单用户模式**：不带 `--admin-token` 启动时（Termux 默认）WS 侧放行管理员命令，
暂停/速度/保存/载入/新世界/截图都真的生效；带 token 的多用户模式仍然只放行观赛型白名单，
管理员命令走 `/api/admin`。前端按钮文本跟随服务端 `meta.paused`，不做本地假暂停。

**时钟**：服务端用 `steady_clock` 按 `SIM_DT` 自走，客户端帧率不参与模拟推进；
浏览器"暂停"只是停止取帧渲染，世界继续跑。暂停/速度/存档/新世界属管理员命令，
走 `POST /api/admin` 带 `X-Admin-Token`（`--admin-token` 启动参数），WS 侧不接受。

**会话隔离**：每条 WS 连接绑定一个会话，独立持有视口、选中、跟随、帧序号与速率计数，多客户端互不干扰。
后端 `/api/health` 里 `wsClients` 可观察当前连接数。

**输入校验**：服务端对命令做枚举范围、`std::isfinite`、视口面积上界、tick 上界与白名单校验，
再统一交给 `App::apply`；每会话 **60 命令/秒滑动窗口限流**（避免自然秒边界的 2 倍突发）。

**帧差分**：首帧（及视口变化、重握手、resync 后）是 `kf:1` 关键帧，带完整 `tiles`/`sprites`；
之后 `kf:0` 帧只带 `tdelta`（变化瓦片格，5B/格）与 `sdelta`（变长精灵记录：仅坐标 9B /
删除 5B / 完整 12B），`tiles`/`sprites` 为 `null`。`merge()` 用 `tileState` + `spriteMap`
累积差分并按 `seq` 检测丢帧，一旦跳帧就发 `resync`，服务端回 `resync_ack` 并补关键帧。
实测关键帧 27,362 B → 差分均值 8,136 B（降 70.3%），稳态约 0.03 MiB/s/客户端。

**背压**：发送非阻塞，拥塞时直接丢弃本帧不排队堆积，慢客户端自动跳到最新帧；连续丢弃 30 帧则断开。
地形版本变更会自动 `rehandshake`，客户端清空合成帧缓存重新握手。

## HTTP 兼容路径

保留完整 HTTP API 作为回退 / 对比 / 运维用途：

| 接口 | 说明 |
| --- | --- |
| `POST /api/join` | 创建会话 |
| `GET /api/handshake?sid=` | 静态握手 |
| `GET /api/frame?sid=&since=` | 轮询增量帧（`since` 相同返回 `unchanged`） |
| `POST /api/command` | 命令上行 |
| `POST /api/admin` | 管理员命令（需 token） |
| `GET /api/health` | 健康检查：pop / tick / seq / tickMs / sessions / **wsClients** / terrainRevision |
| `GET /api/openapi.json` | 自描述接口清单（含下列 13 个只读端点与 WS 路径） |
| `GET /api/version` `/api/config` `/api/commands` | 版本 / 常量 / 命令枚举 |
| `GET /api/state` `/api/stats` `/api/diagnostics` `/api/decree` | 运行状态 / 性能 / 健康 / 决议 |
| `GET /api/log` `/api/history` | 事件日志 / 统计图时序（`limit` 可控） |
| `GET /api/agents` `/api/agents/{id}` `/api/snapshot` | 居民分页 / 单人详情 / 完整离线帧 |
| `GET /api/terrain` | 复杂地形画像（群系格数 / 河流 / 海岸 / 连通域 / 据点参数） |
| `GET /api/colonies` `POST /api/colonies` | 殖民地清单 / 按坐标开辟新据点（400 附拒绝原因） |
| `GET /api/colonies/{id}` | 据点详情（人口、半径内树/果/石/房屋计数） |
| `GET /` 等 | 本目录静态文件白名单（拒绝路径穿越） |

## 帧协议速查

```jsonc
// 握手（一次）
{
  "type": "handshake", "version": 2, "protocol": "colony/2", "revision": 3,
  "world":     { "w": 256, "h": 256, "seed": 2026, "camp": [160, 207] },
  "constants": { "tileW": 32, "tileH": 16, "elevPx": 6, "minimapSize": 128, "sprRecord": 9 },
  "biome": "<base64 65536>", "elev": "<base64 65536>", "minimap": "<base64 16384>"
}

// 增量帧（30Hz，主动推送）
{
  "type": "frame", "version": 2, "seq": 128, "tick": 132, "serverTimeMs": ..., "sid": 1,
  "terrainRevision": 3,
  "view":  { "x0":..., "y0":..., "w":..., "h":..., "camX":..., "camY":..., "zoom":2 },
  "tiles": { "res":"<base64>", "ripe":"<base64>", "building":"<base64>" },
  "sprites": "<base64，每精灵 9 字节>",
  "meta": {...} | null,       // 8Hz
  "dots": [[x,y],...] | null, // 5Hz
  "sel": {...} | null,
  "log": [...] | null,        // 2Hz
  "history": {...} | null,    // ~1Hz，统计图时序数据
  "colonies": {...} | null,   // ~1Hz，全局大陆上的殖民地清单
  "climate": {...} | null,    // ~1Hz，季节/天气/商队路线
  "council": {...} | null     // ~1Hz，会议纪要 + 当前决议诊断
}
```

`meta` 含 `dateLabel` / `phase` / `phaseName` / `elapsedDays` / `animPhase` / `repairs` 等时间、动画与诊断字段，另带 `carrying` / `crowd` / `fertile` 与七类 `deaths*` 计数：据点卡显示「人口/承载」与拥挤百分比（超载变红），`F3` 面板新增「承载与生育」「死因分布」两组；
`history` 结构为 `{ interval, capacity, count, samples: [[time,day,pop,elders,huts,food,wood,stone,happy,deaths,meetings,decree,[15 个行为计数，含生育]], ...] }`，
离线帧 `frame.json` 同样带 `history` 字段。
`colonies` 结构为 `{ active, radius, minGap, max, count, list: [{id,name,x,y,day,tint,pop}, ...] }`，
DOM HUD 用它画大陆地图卡的旗帜标记（白框 = 当前焦点）与据点卡；`app.js` 的「建据点」进入选址模式后点地图发 `FoundColony`，「切据点」轮换 `FocusColony`。

`merge()` 把「握手静态数据 + 增量帧」合成成 `CanvasRenderer` 期望的完整帧形状：
按 `view` 窗口从全图切出 `biome/elev`、复用小地图、解码精灵、保留降频字段的上次值。
**渲染器因此完全不感知增量协议**，换成 WebGL 也不用改协议层。
`council` 结构为 `{ capacity, count, meetings, adherence, reason, voters, winnerVotes, votes[6], records:[{i,time,day,decree,reason,participants,elders,voters,winnerVotes,votes[6]}] }`；降频帧为 `null` 时 `merge()` 沿用上一份，`F3` 面板展示上届会议与纪要容量。
新连接首帧强制全量 `meta/dots/log`，避免前端合成出空 meta 骨架；**关键帧不受降频标志影响，始终自包含 meta 与全部 ~1Hz 通道**，因此 resync 后纪要/遵守度/票型可立即重建，无需等下一个统计帧。

精灵打包格式（9 字节）：`x*16(u16) y*16(u16) kind(u8) variant|overlay<<6(u8) flip(u8) id+1(u16)`；
`flip` 位0 = 水平翻转、位2 = 年长外观，`overlay` = 0 无 / 1 Zzz / 2 聊天气泡 / 3 议事气泡。
`kind` 对应 `SprKind`：0/1 树、2/3 浆果丛、4 石、5 屋、6/7 篝火、8 居民；
居民 `variant = model*6 + facing*2 + frame`（8 种外观模型，见 `palette.js` 的 `MODELS`）。

## 呈现与输入

- **DOM HUD**：`ui.css` + `ui.js` + `index.html` 负责全部界面；`canvas-renderer.js` 只画等距世界，
  两者按帧快照节流（~11Hz DOM / 100fps 画布）互不阻塞。详见仓库根 `功能扩展-前端UI重构.md`。
- **DPR**：`renderer.resize(w,h,dpr)` 放大 backing store，绘制坐标仍是 CSS 像素；手机高分屏不发虚
- **烘焙缓存**：静态瓦片层按视口矩形离屏烘焙，精灵按 `(kind,variant,overlay,flip,zoom,id)` 烘焙图集，
  重复帧只做 `drawImage`（`make webcheck` 验证二次渲染零新建离屏画布）
- **响应式**：`100dvh` flex 布局，手机端情报条横滑、地图缩角、抽屉变底部 sheet、动作坞横滑；`touch-action:none`
- **输入**：`pointer` 事件统一鼠标/触摸/笔，拖拽平移（6px 阈值区分点选）、双指捏合缩放、滚轮 80ms 节流
- **光晕**：夜间按真实篝火精灵位置叠加 `lighter` 混合，最多 8 处

## 版本协商（v0.0.1.alpha.1 第二轮）

`palette.js` 导出 `COLONY_PROTOCOL = 'colony/2'` 与 `COLONY_FRAME_VERSION = 2`；
WS 握手与 HTTP 握手都会核对，不匹配时明确报错并停止渲染，不静默按错误版本解帧。

## 三层插件边界

| 层 | 接口 / 注册表 | 现有实现 |
| --- | --- | --- |
| 帧从哪来 | `FrameSourceRegistry` | `WebSocketFrameSource`、`RemoteFrameSource`（HTTP 轮询）、`JsonFileFrameSource` |
| 帧怎么画 | `CanvasFrontendPlugin` → `CanvasRenderer` | Canvas 2D 等距像素渲染 |
| 输入怎么回去 | `CMD` 枚举 → `Command` | WS 文本帧 / `/api/command` |
| 界面怎么更新 | `GameUI`（`ui.js`） | 资源胶囊 / 情报卡 / 抽屉 / 检视卡 / 独立小地图 |

`WebSocketFrameSource` 继承 `RemoteFrameSource` 复用 `merge()`，只覆盖
`connect / command / tick / pull`：`tick()` 为空操作（服务端主动推），
`command()` 直接 `ws.send`，断线 2 秒后自动重连；`requestResync()` 会归零 `seq` 并防重入，
错误码在状态栏显示 3 秒。

C++ 侧的 `FrontendRegistry` 再提供一层对等抽象：`net` 插件输出 `FrameJson`（按会话出帧）、
`sdl` 插件输出 `Pixels`；两者都实现 `poll/present/invalidate/onCommand`。

## 扩展点

- **换渲染器**：实现 `create(canvas, ctx)` 返回带 `resize(w,h)` 与 `render(frame)` 方法的对象，
  在 `app.js` 里替换 `CanvasFrontendPlugin`（WebGL / Three.js / DOM tile 均可）。
- **改界面**：只动 `ui.css` / `ui.js` / `index.html`；`GameUI` 只依赖帧快照与 `onAction/onSource` 两个回调。
- **加帧源**：`sources.add(name, desc, async opts => src)`，`src` 需提供 `frame()`、`command(c)`、`tick()`、`live`。
- **加命令**：`include/col/Frame.hpp` 的 `Cmd` 枚举末尾加项，同步 `palette.js` 的 `CMD`，
  在 `App::apply` 实现并按需加入 `networkCommandAllowed` 白名单。

## 离线快照 / 回归夹具

```bash
make dump       # 生成 frontends/web/frame.json（800 人 × 600 tick 的完整帧）
make webcheck   # Node + mock Canvas 跑离线帧渲染路径，39 项断言
```
页面帧源菜单里的 `json` 项走这份快照，可平移/缩放/点选高亮但模拟不推进，用于回放与渲染回归。离线选人会显示最小检视卡，明确标注「快照不含逐人需求数据」且不会去 `/api/agents` 拉在线世界档案。

## 关于 WASM

前后端结构是主路径，浏览器内不跑核心。若确需**离线免部署试玩**，可走备选路线
`make wasm`（需 emcc）：把核心 **+ `frontends/sdl` 全部**整体编译，SDL2 的 Emscripten 后端
直接映射到 HTML Canvas，产物在 `dist-wasm/colony.html`。这是独立产物，与本前端页面互不依赖。

## 校验

```bash
make wstest     # WebSocket 协议层回归（26 项，RFC 6455 标准向量）
make wse2e      # 自动起后端，跑 WS 端到端（50 项）
make uie2e      # Chromium 真浏览器 DOM HUD / 响应式 / 交互回归（79 项）
make locale2e   # Termux 本地单用户模式端到端（14 项）
make e2e        # HTTP 轮询 + WebSocket 两套端到端
```

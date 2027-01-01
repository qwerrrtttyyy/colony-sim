# 殖民地模拟 · v0.0.1.alpha.1 · Colony Sim

一个用 **C++20 + SDL2** 编写的 2.5D 等距像素风殖民地模拟游戏。
程序化生成地形与自然资源，支持世界存档；成百上千名居民由**效用 AI + C++20 协程**驱动，
拥有饥饿、口渴、疲劳、健康、幸福五项需求与十余种行为，并针对大规模人群做了关键性能优化。

> 全部像素美术由代码逐像素绘制，**零外部图片/音频资源**；运行时仅依赖 SDL2 与 SDL2_ttf。

## 功能一览

- **地形系统**：256×256 世界，值噪声 fBm 生成大陆 / 海洋 / 沙滩 / 草原 / 森林 / 丘陵 / 高山 / 雪峰，带海拔与悬崖阻挡。
- **自然资源系统**：树木（伐木）、浆果丛（采摘，会再生）、石矿（采石）、水域（饮水 / 钓鱼）；资源空间索引支持 O(1) 桶定位的"最近资源"查询。
- **世界生成与存档**：种子确定性生成；二进制存档（ magic + 版本 + CRC32 校验），保存地形 / 资源 / 建筑 / 库存 / 全部居民状态，F5 保存 / F9 载入。
- **大规模人群**：默认 800 人（可配置至 2400），SoA 数据布局 + 空间哈希 + 时间分片 AI + 预算制 A*。
- **复杂行为**：发呆、闲逛、采浆果、吃存粮、喝水、露宿、回屋睡觉、社交聊天、伐木、采石、建造小屋、钓鱼、养伤休息、议事商量 —— 共 14 种，由效用评分 + 滞回 + 紧急打断调度。
- **8 种居民模型 + 衰老**：体型 / 发型 / 帽饰 / 装备各异；年龄随模拟时间增长，进入老年后白发、拐杖、步速与健康下降，寿终正寝计入死亡统计，年龄随存档往返。
- **议事机制**：多人聚拢商量后按 colony 当前缺口形成 60 秒短期决议（优先采石 / 伐木 / 捕鱼 / 扩建 / 休养），期间影响全体效用评分，日志与 HUD 同步显示。
- **需求与生态**：饥饿 / 口渴 / 疲劳随时间变化，健康受需求影响，幸福由综合状态驱动；夜晚居民回家睡觉；食物充足且幸福时人口增长，需求崩溃会死亡。
- **2.5D 像素渲染**：等距菱形瓦片 + 海拔侧壁，区块纹理缓存（脏标记重建），深度排序精灵，昼夜遮罩 + 篝火点光源，小地图、HUD、事件日志、调试面板。
- **复杂地形生成（v2）**：域扭曲海岸线、多板块大陆核、山脊山脉、河流溯源与河谷、湿度/雨影/雪线气候带、生态化资源与矿脉；连通域剪枝保证可达性，`/api/terrain` 输出地形画像。
- **全局大陆 + 可创建殖民地**：大陆是全图 256×256，殖民地只是半径 22 的据点；可在远处开辟新据点（间距/连通/库存/人数规则），居民按归属在半径内活动，小地图旗帜标记与「建据点 / 切据点」按钮，据点随存档往返。
- **季节 / 天气 / 商队**：16 天一年、四季轮转；晴雨雪雾风暴每日按种子确定性变化，影响行程、心情与浆果树木生长，画面带季节色调与天气粒子；多据点间派出商队以粮换木石，`/api/climate` 可查。
- **时间天数与统计图**：HUD 时间卡显示第几天 / 时刻 / 昼夜阶段 / 累计天数与进度条；核心侧 180 点环形历史采样，`G` / `F2` 打开人口、库存、幸福、行为分布四格统计图。
- **统一动画调度**：单一 rAF 节拍 + 帧预算 + 精灵帧间插值 + 全局相位，静止时不空转重绘；`animation.js` 与核心 `animPhase` 同源。
- **数值守卫与容量防护**：每 tick 自检 NaN / 越界 / 非法枚举并计数（正常恒 0），HTTP 请求体与 WS 消息有硬上限，只读 API 令牌桶限流。
- **开放 API**：`/api/openapi.json` 自描述清单，另有 `version` / `config` / `commands` / `state` / `stats` / `diagnostics` / `decree` / `log` / `history` / `agents` / `agents/{id}` / `snapshot` 只读端点。
- **前后端结构（主路径）**：WebSocket 单连接双向，服务端 30Hz 主动推增量帧；C++ 后端自走时钟、会话隔离、静态握手；浏览器 Canvas 前端只渲染与上行命令。
- **可插拔前端**：核心编译为零前端依赖的静态库，只输出帧快照、只接收归一化命令；`sdl`（Pixels）、`net`（HTTP+WS）、`web`（离线 JSON）三个插件对等注册。WASM 仅作为「整体编译免部署试玩」的备选产物。
- **WS 帧差分**：关键帧 + 变长差分记录（仅坐标 9B / 删除 5B / 完整 12B）+ 瓦片脏格 5B，丢帧自动 resync；稳态下行约 0.03 MiB/s/客户端。
- **Termux 适配**：`bash termux-setup.sh` 一键装依赖、搬进家目录、编译、自检并用手机浏览器游玩，详见 `TERMUX.md`。

## 操作

| 按键 | 功能 |
| --- | --- |
| WASD / 方向键 | 平移视角 |
| 鼠标中键拖拽 | 平移视角 |
| `+` / `-` / 滚轮 | 缩放（×1 / ×2） |
| 左键 | 选择居民（查看五项需求与当前行为） |
| F | 跟随选中居民 |
| 空格 | 暂停 / 继续 |
| 1 / 2 / 3 | 模拟速度 ×1 / ×2 / ×4 |
| F5 / F9 | 保存 / 载入世界（`world.colony`） |
| N | 生成新世界（随机种子） |
| F3 | 调试信息（FPS / 模拟耗时 / AI 评估数 / 寻路队列） |
| G / F2 | 统计图（人口 / 库存 / 幸福 / 行为分布） |
| 「建据点」 | 进入选址模式，点地图在全局大陆上开辟新殖民地 |
| 「切据点」 | 轮流聚焦已有殖民地（小地图白框为当前焦点） |
| F12 | 截图（BMP） |
| H / F1 | 帮助 |
| Esc | 取消选中 / 关闭面板 |

## 构建与运行

需要 C++20 编译器（GCC 10+ / Clang 12+ / MSVC 19.29+）、SDL2、SDL2_ttf。

### Linux（Debian/Ubuntu）
```bash
sudo apt install g++ make libsdl2-dev libsdl2-ttf-dev
make            # 生成 build/colony（原生 SDL2 前端）
make server     # 生成 build/colony_server（HTTP + WebSocket 后端，零第三方依赖）
make e2e        # HTTP 轮询 + WebSocket 两套端到端验证
make wse2e      # 只跑 WebSocket 端到端
make wstest     # WebSocket 协议层回归（RFC 6455 标准向量，26 项）
make deltatest  # 帧差分算法回归（120 帧连续差分无漂移，25 项）
make locale2e   # Termux 本地单用户模式端到端
make test       # 116 项逻辑/协议/会话/插件回归（无需 SDL）
make dump       # 导出离线帧快照 frontends/web/frame.json（回放 / 回归夹具）
make webcheck   # Node 无头校验离线帧的 Canvas 渲染
make synthcheck # 无 SDL2 库时用头文件桩校验原生前端编译与链接
make wasm       # [备选，需 emcc] 核心 + SDL 前端整体编译到 dist-wasm/
./build/colony
```

### macOS
```bash
brew install sdl2 sdl2_ttf
make
./build/colony
```

### Windows（MSYS2 / vcpkg）
```bash
# MSYS2: pacman -S mingw-w64-x86_64-SDL2 mingw-w64-x86_64-SDL2_ttf
# 或用 CMake + vcpkg:
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

### 命令行 / 无头模式
```bash
./build/colony --seed 2026 --agents 800          # 指定种子、初始人口与人口上限
./build/colony --headless --ticks 4500 --save world.colony --shot shot.bmp
./build/colony --headless --load world.colony --ticks 2400
./build/colony --list-frontends                  # 列出已注册前端插件
./build/colony --frontend web --headless --ticks 600   # 用 Web 前端插件跑核心
```
`--headless` 用 SDL dummy 视频驱动，可在无显示环境跑模拟 / 存档 / 截图（CI 友好）。

### 浏览器前端（前后端结构）

```bash
make server
./build/colony_server --port 8088 --seed 2026 --agents 800
# 浏览器打开 http://localhost:8088/
```
### Termux（手机本地游玩）

```bash
bash termux-setup.sh        # 自动装 clang/make/nodejs、编译、自检、启动
# 手机浏览器打开 http://localhost:8088
```
默认 400 人 / 15Hz 推帧，可用 `PORT / AGENTS / FPS / SEED` 环境变量调整。详见 `TERMUX.md`。

后端同时托管 `frontends/web` 静态文件、WebSocket `/ws` 与 HTTP API，一个端口即可游玩：
Upgrade `/ws` → 自动建会话 → `hello` + `handshake` → 服务端 30Hz 主动推 `frame`；
命令直接走同一条连接上行。HTTP `/api/*` 保留为回退与运维路径。
服务端时钟自走，浏览器只渲染、只发命令；多客户端各自持有视口与选中状态。
详见 `frontends/web/README.md` 与 `插件化架构说明.md`。

> 仓库附带预编译的 `colony-linux-x64`（动态链接 SDL2/SDL2_ttf，需系统已装运行库）。

## 架构：核心库 + 可插拔前端 + HTTP 后端

```
include/col/                 公共契约（不依赖任何前端）
├── Common.hpp Sim.hpp World.hpp   模拟核心
├── Frame.hpp                    帧协议 / 命令协议 / 校验 / 握手与增量序列化
├── Session.hpp                  会话状态与注册表
├── Frontend.hpp                 前端插件接口 + 注册表
├── App.hpp                      前端无关引擎（命令归一化 / 固定步长 / 按会话出帧）
└── capi.h                       嵌入宿主 / 离线工具 C ABI
src/core/                    核心实现（→ libcolony_core.a，零 SDL / 零网络依赖）
frontends/
├── sdl/                     自带渲染前端插件（sdl, Pixels）
├── net/                     HTTP + WebSocket 后端插件（net, FrameJson）+ ws.hpp 协议层
└── web/                     浏览器渲染前端（canvas2d, FrameJson→Canvas）
tools/                       dump_frame / webcheck / e2e / ws-e2e / sdl-stub
tests/                       116 项回归
```

**数据边界**：核心只通过 `buildFrame(sim, viewport, selected)` 产出不可变 `Frame`；
前端/网络只回交 `Command`，由 `App::apply` 唯一执行（先 `validateCommand`）。
`sdl` 与 `canvas2d` 消费同一份帧形状，`net` 按会话生成帧并序列化为增量 JSON，
浏览器 `WebSocketFrameSource.merge()`（继承 `RemoteFrameSource`）把握手静态数据 + 增量帧合成回完整帧形状，
渲染器因此不感知增量协议。

**时间边界**：服务端用 `steady_clock` 驱动 `App::advance`，客户端帧率不参与模拟；
原生前端仍由 SDL 性能计数器驱动 `App::pump`。

新增前端只需实现 `Frontend` 接口并用 `COLONY_REGISTER_FRONTEND` 注册，
或按 `FrameSourceRegistry` 挂一个新帧源；引擎与模拟核心无需改动。
详见 `插件化架构说明.md`（历史审查见 `审查报告-前后端结构.md`）。

### 关键优化（针对"大量人类 + 复杂行为"）

1. **SoA 数据布局**：所有代理的同一属性存于连续数组，需求更新是紧凑的线性遍历，缓存友好。
2. **空间哈希**：代理按 8×8 格分桶，社交邻居查询 / 点击选人 / 渲染剔除只扫附近桶；资源按 16×16 格分桶，"最近资源"螺旋查询并保证不漏更近的格。
3. **饮水点索引**：生成时预计算「可行走且临水」的格并分桶，把每 tick 每人的 O(r²) 螺旋扫描降为桶内查询；建屋选址避开饮水点，索引保持静态有效。
4. **时间分片 AI**：效用重估按代理 id 错峰（每 ~0.45s 一次），每 tick 仅约 1/15 的代理重新决策；动作执行中不打断。
5. **预算制 A\***：每 tick 限定节点扩展数（默认 6000），**搜索状态（open 队列 / g 值 / 世代戳）跨帧保留**，从断点续跑而非从头重算；可视直线直接走捷径跳过 A*；单请求累计节点、队列长度均有上界，不可达目标明确失败而非雪崩。
6. **协程行为**：每个行为是一段 `co_yield` 协程，等待时挂起、到点恢复，避免巨型状态机与每帧全量轮询。
7. **渲染缓存**：地形按 16×16 区块烘焙成纹理；瓦片烘焙只依赖运行时不变的地形/海拔，资源与建筑改动不再触发重建，仅在换世界 / 载入时强制重建一次；文字纹理按「字体+颜色+文本」缓存，阴影复用同一纹理染黑。
8. **经济反馈**：钓鱼、采石、伐木评分随库存与人口动态变化，建屋同时消耗木材与石料，存粮有缓慢损耗，幸福计入食物安全加成。

**实测性能**（本沙箱 4 核 / 软件渲染）：1200 人 × 1800 tick 平均 **0.12 ms/tick**；800 人 × 20000 tick 稳定在 **0.12~0.24 ms/tick**，寻路队列 6~77；2400 人 × 6000 tick **0.48~0.71 ms/tick**。远低于 30Hz 模拟步长预算（33ms）。

### 用到的 C++20 特性

- **协程**（`<coroutine>`）：行为任务 `Task` / `promise_type` / `co_yield`
- **概念**（`concept Hashable64`）与 **ranges**（`<ranges>`）
- **三路比较**（`Vec2::operator<=>`）
- **`std::span`**（资源索引重建接口）
- **`std::erase`**（容器元素删除）
- **指定初始化**、**`constexpr`** 常量与函数、**`<bit>`** 等

## 存档格式

二进制小端，两段各自带全量 CRC32：

- **世界段**：`"COLY"` magic + 版本 + 种子 + 时间/天数 + 库存 + 营地坐标 +
  地形/海拔/资源/浆果成熟度/建筑/屋主数组 + CRC32（覆盖段内全部字节）。
- **代理段**：`"AGNT"` magic + 槽位数 + **RNG 状态** + 每代理 45 字节记录（含年龄）+ CRC32。

载入时校验 magic / 版本 / 两段 CRC，并对枚举范围、库存、坐标、屋主 id 做边界检查；任意字节篡改都会被拒绝。
**事务式载入**：全部解析与校验在临时对象上完成，通过后才一次性提交，热载入失败不会留下半初始化世界。
RNG 状态随档恢复，同种子后续演化不再分叉（协程、路径、冷却仍是快照式重置）。

## 测试

`make test` 运行 **116 项**回归：地形、存档、性能、A*、经济闭环、帧协议、插件与 C ABI，
加命令校验、会话隔离与速率、静态握手与增量帧、事务式载入、跨帧寻路目标覆盖，
以及统一视口钳制、精准缓存失效、Save/Load 对称等本轮新增断言。全部通过。

`make webcheck` 另有 38 项离线帧的 Canvas 渲染校验；
`make e2e` 自动起后端跑 **31 项** HTTP 轮询端到端断言（真实 `RemoteFrameSource` + mock Canvas）：
服务端自走时钟、握手、增量帧合成与渲染、命令生效、会话隔离、非法命令拒绝、
管理员 token、速率限制、带宽、静态托管与路径穿越。

`make wstest` **26 项** WebSocket 协议层回归（RFC 6455 标准 Accept 向量、帧编解码、masked 校验、
半包/粘包/分片、ping/pong）；`make deltatest` **25 项**帧差分算法回归（关键帧、变长记录、
120 帧连续差分零漂移、视口变化/resync 触发关键帧）；`make wse2e` **43 项** WebSocket 端到端
（101 升级、主动推帧、差分合成、命令与会话隔离、限流、原始 TCP 分片、resync、rehandshake、带宽、断连清理）。

---

内容由 AI 生成

---

## v0.0.1.alpha.1 · 本轮修复（呈现 / 交互 / Termux / 审查 P0）

**版本**：单一版本源 `VERSION` 与 `include/col/Version.hpp`，`--version`、`/api/health.version`、页脚一致。

**呈现**
- 设备像素比适配：`canvas` backing store 按 DPR 放大，绘制坐标仍用 CSS 像素，手机高分屏不再发虚
- 静态瓦片层离屏烘焙（相当于原生区块缓存）；精灵按 `(kind,variant,overlay,flip,zoom,id)` 运行时烘焙图集，每帧一次 `drawImage`
- 窄屏响应式 HUD / 帮助面板 / 事件日志 / 选中面板；`touch-action:none` + `100dvh`
- 夜间光晕按**真实篝火精灵位置**叠加 `lighter` 混合，不再固定在相机中心
- 精灵细节补描边与高光，保留原有色块像素风

**交互**
- `pointer` 事件统一鼠标/触摸/笔：拖拽平移（6px 阈值区分点选）、双指捏合缩放、滚轮 80ms 节流
- 暂停改为**服务端真实暂停**（本地单用户模式）；按钮文本跟随 `meta.paused`，不再本地假装
- 帧新增每帧 `selected` 字段，选中环不再等降频 meta
- 帮助/页脚文案与实际能力对齐；服务端 `error` 会显示在状态栏 3 秒
- 首帧到达后才推非对称视口；`requestResync()` 归零 `seq` 并防重入

**审查 P0/P1 全收**
- CMake 补 `src/core/Session.cpp`（此前必链接失败）
- 降频周期改 `fps/8、fps/5、fps/2`，HTTP 路径共用；实测 15Hz 下 7.50/5.00/2.00 Hz
- WS 部分发送改**有界发送队列 + 每轮续发**，不再丢弃帧尾导致静默假死；超限断开由前端自动重连
- `resync` 独立 1 秒冷却（不占常规命令额度），高频放大从 11 倍降到 1 次/秒
- 本地单用户模式（无 `--admin-token`）通过 `TaggedCommand.privileged` 把权限打通到 `App::apply`，
  帮助面板上的暂停/速度/保存/载入/新世界/截图**真的可用**；公网模式仍需 token
- Termux 脚本自动把项目从共享存储搬进 `$HOME`（`noexec`），最多 `-j2`；`TMPDIR` 三级兜底、C++ 工具链存在性检查
- `/api/admin` 200ms 最小间隔；控制帧禁止分片、精灵 kind 边界修正

**过程中抓到并修掉的回归**：世界级帧缓存按 tick 缓存，而暂停时 tick 不增长，导致 `meta.paused` 永远为 0；
现于 `App::apply` 显式让缓存失效。`locale2e` 的暂停断言正是为此新增。

已完成的审查报告见 `审查报告-算法升级与Termux.md`（顶部已标注落地状态）。

---

## v0.0.1.alpha.1 · 第二轮：呈现修复 + 引擎现代化

**版本不变**，本轮是同版本内的缺陷修复与底层重构，未改变线协议。

### 呈现层 P0 全修

- 精灵烘焙画布按 `zoom` 放大（`48 * z`），`drawImage` 目标尺寸同步；z=2 下树冠/屋顶不再被裁
- 瓦片层缓存 key 并入 `terrainRevision`；帧源 `staticSliceFor` 的 key 与 `merge` 的 `viewKey` 同构含版本
- `RemoteFrameSource.handshake()` 与 WS `rehandshake` 分支清空 `tileState`/`spriteMap`/`staticSlice`/`seq`
- `webcheck` 新增 9 项断言锁住以上行为（画布不越界、版本触发重建、静态切片更新、真实握手清缓存）

### 权限 / 交互 / 健壮性

- 无 token 时默认只听 `INADDR_LOOPBACK`；`--allow-lan` 显式放开并在启动日志标注监听地址
- F12 改为纯前端 `canvas.toDataURL` 下载，不再发一个没人处理的命令
- 拖拽跨阈值时补发首段累计位移；resize 后在线帧源等下一帧，避免地形闪一下
- 精灵缓存换简单 LRU（上限 512、命中重插），不再整体 clear 抖动
- `App::apply` 只对 `Pause`/`Speed*`/`Load`/`NewWorld` 让世界级帧缓存失效，视口命令不再每 50ms 重算 meta/dots/log
- Save/Load 路径对称（F5 回写 `--load` 的路径）、`--load` 失败打印路径、`/api/admin` 200ms 冷却、
  `wsSend` 用 offset 索引替代 `erase(0,n)`、控制帧禁分片、`locale2e.waitFor` 只看新消息且支持显式起点
- 前端握手核对 `colony/2` 与帧格式版本，不匹配明确报错

### 底层引擎现代化（行为不变，116 项 C++ 回归全过）

- **单一视口钳制**：`col::clampViewport(Viewport&)` 提到 `Frame.hpp`，`App::clampViewport` 与
  `Session::clampViewport` 共用一份实现，消除两份易漂移的逻辑；新增一致性断言
- **C++20 接口**：工具函数与查询全面 `constexpr` / `[[nodiscard]]`；
  `crc32`、`BuildingGrid::rebuild`、`World::loadFromBytes`、`World::rebuildGrid` 统一 `std::span<const uint8_t>`
- **活的 concept**：删除从未使用的 `Hashable64`，改 `IndexVisitor` 约束 `AgentHash::forEachInRect`；
  `Session.cpp` / `Frontend.cpp` 用 `std::ranges::find`、`std::erase_if`、`std::views::transform`；
  `Noise` 置换表用 `std::iota` 初始化；清掉无用的 `<bit>` 依赖
- **插件契约**：`Frontend::name/description` 与注册表接口改 `std::string_view`，注册宏保持静态注册语义
- **SoA 扩容**：`Agents::resize` 用模板 lambda + fold expression 统一处理 24 列，新增列只改一处清单
- **命令层去重**：`App::apply` 用 `clampVp` / `savePath` 两个局部 lambda 收掉重复分支
- 新增 9 项 C++ 断言（统一钳制一致性、精准缓存失效、Save/Load 对称）

**过程中抓到并修掉的回归**：`staticSliceFor` 的 key 改为含版本后，`merge` 里的 `viewKey` 未同步，
会导致每个 delta 帧被误判视口错位而反复 resync —— 全套 e2e 抓到后统一了两处 key 的构造。

验证：`test` 116 / `wstest` 26 / `deltatest` 25 / `e2e` 31 / `wse2e` 43 / `locale2e` 14 /
`webcheck` 38 / `synthcheck` 全过，`-Wall -Wextra` 无警告；差分帧均值约 4.5KB（较关键帧降 83.5%）。

---

## v0.0.1.alpha.1 · 第三轮：深度优化（版本与线协议不变）

以 `make bench` 建立微基准与确定性指纹，按 `gprof` 热点做定向优化，**不改行为语义 / 帧格式 / 存档格式**：

- 空间索引三层剪枝（社交邻居 / 资源 / 饮水点的桶矩形距离下界），`AgentHash` 改 CSR 扁平布局
- 行为协程帧池（按 agent id 复用定长槽，实测最大帧 72B、堆回退 0 次）、出生槽位改最小 id 堆
- 差分状态由 `unordered_map` 改排序向量双指针归并、38 处整数序列化改 `std::to_chars`
- 前端只解码实际使用的 `elev` 通道、小地图位图按握手数据缓存

实测：1200 人 **0.1453 → 0.1052 ms/tick（−27.6%）**；2400 人 **0.3464 → 0.2069 ms/tick（−40.3%）**；
Canvas 渲染 **−16.5%**。三组确定性指纹与优化前逐位一致，帧快照字节等价，全套回归全过（新增 13 项断言）。

详见 `深度优化说明.md`；复现用 `make bench [BENCH_ARGS="..."]`。

---

## v0.0.1.alpha.1 · 第四轮：8 模型 / 衰老 / 议事

- 8 套外观模型（体型 / 发型 / 帽饰 / 装备），`flip` 位2 复用为老年外观，线协议不变
- 年龄随模拟时间增长，老年白发 / 拐杖 / 步速与健康下降，寿终正寝计入死亡统计；存档记录扩为 45 字节
- 第 14 种行为「议事商量」：多人聚拢后按 colony 缺口形成 60 秒决议，影响全体效用评分，HUD 与日志同步

三组确定性指纹取新玩法基线，`test` 143 项全过。详见 `功能扩展-模型衰老与议事.md`。

---

## v0.0.1.alpha.1 · 第五轮：时间天数 / 稳定性 / 开放 API / 动画调度 / 统计图

- **时间天数**：`meta` 新增 `dateLabel` / `phase` / `phaseName` / `elapsedDays` / `animPhase` / `repairs`；HUD 时间卡带昼夜进度条
- **稳定性**：`guardState()` 每 tick 两次数值自检（正常演化修复数恒 0）、HTTP/WS 容量上限、只读 API 令牌桶、完整状态码表
- **开放 API**：新增 13 个只读端点，含 `/api/openapi.json` 自描述清单、`/api/history`、`/api/agents/{id}`、`/api/snapshot`
- **动画总优化**：`animation.js` 单一节拍 + 帧预算 + 精灵帧间插值 + 全局相位 + 脏标记静止跳过
- **统计图**：核心 180 点环形历史采样（含 14 种行为分布），`charts.js` 自绘四格/窄屏三图，`G` / `F2` 打开

实测 1200 人 0.1613 ms/tick、2400 人 0.2748 ms/tick，差分帧 8668 B，三组指纹与第四轮逐位一致；
全套回归 `test` 160 / `wstest` 25 / `deltatest` 26 / `webcheck` 38 / `locale2e` 14 / `e2e` 100 / `wse2e` 43 全过。

详见 `功能扩展-时间天数API与统计图.md`。

---

## v0.0.1.alpha.1 · 第六轮：复杂地形 + 全局大陆 / 可创建殖民地

- **地形生成 v2**：域扭曲、多板块大陆核、山脊噪声、河流溯源与河谷、湿度/雨影/雪线、生态化资源与矿脉；连通域剪枝与据点资源保底保证可达性
- **全局大陆 + 据点模式**：大陆是全图，殖民地是半径 22 的小据点；`foundColony` 带间距/连通/库存/人数规则，`focusColony` 切换焦点，居民按 `agColony` 归属在范围内活动；存档新增可选 `CLNY` 段，旧档兼容
- **协议与接口**：`FoundColony` / `FocusColony` 命令、`colonies` 降频通道、`/api/terrain`、`/api/colonies`、`/api/colonies/{id}`；小地图旗帜标记与 HUD 据点行
- **性能护栏**：A* 单次节点上界 20000，三组指纹按新玩法重取基线

全套回归 `test` 183 / `wstest` 25 / `deltatest` 26 / `webcheck` 38 / `locale2e` 14 / `e2e` 109 / `wse2e` 43 全过。
详见 `功能扩展-全局大陆与殖民地.md`。

---

## v0.0.1.alpha.1 · 第七轮：季节 / 天气 / 商队

- **季节**：16 天一年（每季 4 天），影响浆果成熟、树木再生、心情与冬季步速
- **天气**：晴/雨/雪/雾/风暴由 `(seed, day)` 纯哈希派生，影响移动、心情、自然恢复；前端叠季节色调与确定性雨雪雾/风暴粒子
- **商队**：多据点间每 45 秒派发、60 秒行程，以粮换木石；帧里有背货包的「商」字小人，`/api/climate` 与统计图摘要可见
- **顺带修复**：`Agents::hut` 改 32 位（旧存档 2 字节编码不变），修复地图后半段小屋坐标溢出导致的载入失败

全套回归 `test` 201 / `wstest` 25 / `deltatest` 26 / `webcheck` 38 / `locale2e` 14 / `e2e` 111 / `wse2e` 43 全过。
详见 `功能扩展-季节天气与商队.md`。

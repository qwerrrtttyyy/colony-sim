# 殖民地模拟 · v0.0.1.alpha.7 · Colony Sim

一个用 **C++20 + SDL2/SDL3** 编写的 2.5D 等距像素风殖民地模拟游戏。
程序化生成地形与自然资源，支持世界存档；默认 32 人的小社群由**效用 AI + C++20 协程**驱动（可配置至 2400），
拥有饥饿、口渴、疲劳、健康、幸福五项需求与 17 种行为，并针对大规模人群做了关键性能优化。

> 全部像素美术由代码逐像素绘制，**零外部图片/音频资源**；原生前端运行时依赖 SDL2 + SDL2_ttf 或 SDL3 + SDL3_ttf（二选一，两个插件对等注册）。

## 功能一览

- **地形系统**：256×256 世界，值噪声 fBm 生成大陆 / 海洋 / 沙滩 / 草原 / 森林 / 丘陵 / 高山 / 雪峰，带海拔与悬崖阻挡。
- **自然资源系统**：树木（伐木）、浆果丛（采摘，会再生）、石矿（采石）、水域（饮水 / 钓鱼）；资源空间索引支持 O(1) 桶定位的"最近资源"查询。
- **世界生成与存档**：种子确定性生成；二进制存档（ magic + 版本 + CRC32 校验），保存地形 / 资源 / 建筑 / 库存 / 全部居民状态，F5 保存 / F9 载入。
- **小社群 / 大规模两档**：默认 32 人（可配置至 2400），SoA 数据布局 + 空间哈希 + 时间分片 AI + 预算制 A*；每人有姓名、双亲与可查的身份档案。
- **复杂行为**：发呆、闲逛、采浆果、吃存粮、喝水、露宿、回屋睡觉、社交聊天、伐木、采石、建造小屋、钓鱼、养伤休息、议事商量、生育、**被任命**、**计划** —— 共 17 种，由效用评分 + 滞回 + 紧急打断调度。后两种是政体仪式行为：新首领就任 / 被首领任命为执事时，本人走到篝火完成「被任命」；首领到篝火聚拢居民后执行「计划」正式立项。
- **8 种居民模型 + 衰老**：体型 / 发型 / 帽饰 / 装备各异；年龄随模拟时间增长，进入老年后白发、拐杖、步速与健康下降，寿终正寝计入死亡统计，年龄随存档往返。
- **议事机制**：多人聚拢后按 colony 缺口提出议题、加权投票（长者 2 票）过半才形成 60 秒短期决议（优先采石 / 伐木 / 捕鱼 / 扩建 / 休养）；决议只放大本就可行的行为，遵守度与会议纪要全程可观测。
- **需求与生态**：饥饿 / 口渴 / 疲劳随时间变化，健康受需求影响，幸福由综合状态驱动；夜晚居民回家睡觉；据点按单位面积有容人上限，建屋可提高承载，超载会压抑幸福并滋生疫病；小屋可多人共住、承载量按座数推导；成年居民在有房、粮足时主动生育（拥挤压低意愿、人口缺口则放大），婴儿 0 岁起算、需长大成人；死因含饥饿、脱水、衰老、疫病、失温、过劳、难产与伤病。
- **2.5D 像素渲染**：等距菱形瓦片 + 海拔侧壁，区块纹理缓存（脏标记重建），深度排序精灵，昼夜遮罩 + 篝火点光源，小地图、HUD、事件日志、调试面板。
- **复杂地形生成（v2）**：域扭曲海岸线、多板块大陆核、山脊山脉、河流溯源与河谷、湿度/雨影/雪线气候带、生态化资源与矿脉；连通域剪枝保证可达性，`/api/terrain` 输出地形画像。
- **全局大陆 + 可创建殖民地**：大陆是全图 256×256，殖民地只是半径 22 的据点，且**每个据点一份独立库存**；可在远处开辟新据点（间距/连通/库存/人数规则），居民按归属在半径内活动，小地图旗帜标记与「建据点 / 切据点」按钮，据点与各自库存随存档往返。
- **个体视野**：居民只知道视野内的资源/饮水点（基础 9 格，受夜间、天气、年龄、健康修正），议事和社交会互相共享已知资源点并短期延长视野；`F3` 与 API 可查平均视野与共享数。
- **个体 context**：出生人格（谨慎 / 好社交 / 恋家 / 勤勉，终身稳定）+ 记忆经验（近期成败、已知资源点、失败目标回避、累计熟练度），真正进效用评分与行为；人格与记忆完整随档持久化，`F3` 与 `/api/agents/{id}` 可查。
- **季节 / 天气 / 商队**：16 天一年、四季轮转；晴雨雪雾风暴每日按种子确定性变化，影响行程、心情与浆果树木生长，画面带季节色调与天气粒子；多据点间派出商队以粮换木石，`/api/climate` 可查。
- **时间天数与统计图**：日历卡显示第几天 / 时刻 / 昼夜阶段 / 累计天数与进度条；核心侧 180 点环形历史采样，`G` / `F2` 打开人口、库存、幸福、行为分布四格统计图抽屉。
- **统一动画调度**：单一 rAF 节拍 + 帧预算 + 精灵帧间插值 + 全局相位，静止时不空转重绘；`animation.js` 与核心 `animPhase` 同源。
- **数值守卫与容量防护**：每 tick 自检 NaN / 越界 / 非法枚举并计数（正常恒 0），HTTP 请求体与 WS 消息有硬上限，只读 API 令牌桶限流。
- **热更新脚本（alpha.5）**：默认内嵌 Lua 5.4.6 进程内沙箱，引擎实际链接增量 189K，小于游戏本体 532K；`scripts/tuning.lua` 免重启调参，mtime 自动检测 / `SIGHUP` / `POST /api/reload` 三种触发；白名单 + 硬范围 + 原子替换 + 失败回滚，指令数与内存双上限，`/api/hotreload` 与统计接口可观测。
- **稳定性加固（alpha.3）**：SIGPIPE 免疫、响应循环发送、慢连接与连接风暴有预算、WS 协议边界严格化、协程异常不再终止进程、坐标取整与寻路链校验；`/api/stats` 新增 `wsRejected` / `coroutineExceptions` 观测。
- **据点政体与计划**：默认**世袭首领制**（首领去世由直系成年子女继位，无子嗣则推定继承），可切换**据点选举制**（加权投票、周期改选、票型入纪要）；首领每 3 天**任命一名执事**（执事带头推行当前计划），由「被任命」行为完成仪式；首领提出有明确指标、目标、进度与任期的**据点计划**（由「计划」行为立项，而非后台直接生成），HUD 卡片、`gov` 帧通道与 `/api/plan` 全程可查；短期议事决议优先于长期计划，不叠乘。
- **个体名称生成器**：中文姓名（姓+单/双字名）与西式名+代号两种风格，纯哈希派生、不消费随机流；名称与双亲由 AGID 存档段持久化，检视卡与 `/api/names` 可直接看到名册；`POST /api/names` 切换风格。
- **开放 API**：`/api/openapi.json` 自描述清单，另有 `version` / `config` / `commands` / `state` / `stats` / `diagnostics` / `decree` / `log` / `history` / `agents` / `agents/{id}` / `snapshot` / `plan` / `names` 只读端点，以及 `POST /api/regime`。
- **前后端结构（主路径）**：WebSocket 单连接双向，服务端 30Hz 主动推增量帧；C++ 后端自走时钟、会话隔离、静态握手；浏览器端 DOM 游戏 HUD + Canvas 世界渲染，只渲染与上行命令。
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

需要 C++20 编译器（GCC 10+ / Clang 12+ / MSVC 19.29+）。原生前端二选一：SDL2 + SDL2_ttf（默认 `make`），或 SDL3 3.4.0+ + SDL3_ttf 3.x（`make sdl3`，用到了 3.4 的像素美术缩放 API）；SDL2 已停止发布，新环境建议走 SDL3 插件。

### Linux（Debian/Ubuntu）
```bash
sudo apt install g++ make libsdl2-dev libsdl2-ttf-dev
make            # 生成 build/colony（原生 SDL2 前端）
make sdl3       # 生成 build/colony_sdl3（原生 SDL3 前端，需 SDL3 + SDL3_ttf）
make server     # 生成 build/colony_server（HTTP + WebSocket 后端，零第三方依赖）
make e2e        # HTTP 轮询 + WebSocket 两套端到端验证
make wse2e      # 只跑 WebSocket 端到端
make balance    # 模拟实况探针（CSV：人口 / 死因 / 库存 / 行为分布）
make lineage    # 代际探针（CSV：房屋 / 入住 / 可育 / 年龄结构）
make wstest     # WebSocket 协议层回归（RFC 6455 标准向量，26 项）
make deltatest  # 帧差分算法回归（120 帧连续差分无漂移，25 项）
make locale2e   # Termux 本地单用户模式端到端
make test       # 340 项逻辑/协议/会话/插件回归（无需 SDL）
make dump       # 导出离线帧快照 frontends/web/frame.json（回放 / 回归夹具）
make webcheck   # Node 无头校验离线帧的 Canvas 渲染
make uie2e      # Chromium 真浏览器 DOM HUD / 响应式回归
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

### 原生 SDL3 前端（推荐新环境）

```bash
# Debian/Ubuntu 需系统已提供 SDL3 + SDL3_ttf（pkg-config: sdl3 / SDL3_ttf）
make sdl3
./build/colony_sdl3 --seed 2026 --agents 800
./build/colony_sdl3 --headless --ticks 4500 --shot shot.bmp
./build/colony_sdl3 --list-frontends     # 含 sdl3:Pixels
./build/colony_sdl3 --renderer-info      # 渲染器 / 驱动 / 属性系统诊断
./build/colony_sdl3 --renderer software --headless --ticks 600   # 按名选驱动做 A/B
# 或 CMake：cmake -B build -DCOLONY_BUILD_SDL3=ON -DCOLONY_BUILD_SDL=OFF && cmake --build build
```

`sdl3` 与 `sdl` 是两个对等的 `Frontend` 插件：类实现放在 `col::sdl3` 命名空间，互不冲突；核心库、116 项回归、`net`/`web` 插件、WASM 备选路线均不改。迁移按 SDL3 API 重写：`<SDL3/SDL.h>` / `<SDL3_ttf/SDL_ttf.h>`、`SDL_InitSubSystem`、`SDL_RenderTexture(SDL_FRect)`、`SDL_RenderTextureRotated`、`SDL_GetCurrentRenderOutputSize`、`SDL_GetTextureSize`、`SDL_CreateSurface` / `SDL_DestroySurface`、`SDL_RenderReadPixels` 返回 surface、`SDL_EVENT_*` 与 `e.key.key`、`SDL_GetKeyboardState` 返回 `bool*`、`SDL_SetRenderVSync`，以及 `TTF_RenderText_Blended`。`--headless` 改用 `SDL_HINT_VIDEO_DRIVER=dummy`。
暂不升级的环境可继续用 SDL2，或换用官方 `sdl2-compat` 兼容层（ABI/API 兼容），无需改代码。

**SDL3 特性利用**（不是 API 平移）：

- **像素美术专用缩放**：`SDL_SCALEMODE_PIXELART`（3.4.0+）+ `SDL_SetDefaultTextureScaleMode` 渲染器级默认值。SDL3 纹理默认缩放是 **LINEAR**（SDL2 是 NEAREST），直接平移会把等距像素风糊掉；现在程序化瓦片、区块、小地图、文字纹理全部走 `pixelArtScaleMode()`，按运行时版本选择 PIXELART / NEAREST；构建侧已在 `pkg-config` 与 `find_package` 卡住 SDL3 ≥ 3.4.0，源码里仍保留 3.2 头编译降级为 NEAREST 的兼容门控。
- **浮点颜色域**：昼夜遮罩、篝火 glow、文字阴影改用 `SDL_SetRenderDrawColorFloat` / `SDL_SetTextureAlphaModFloat` / `SDL_SetTextureColorModFloat`，不再把 `nightAlpha` 量化成 uint8。
- **纳秒单调时钟**：`SDL_GetTicksNS()` 与 `SDL_Event::timestamp` 同一时间域，替代性能计数器 + 频率换算。
- **按名选择渲染驱动**：`SDL_CreateRenderer(win, name)` + `--renderer`，失败自动回退；`SDL_GetRenderDriver` / `SDL_GetNumRenderDrivers` 枚举可用后端。
- **属性系统诊断**：`--renderer-info` 用 `SDL_GetRendererProperties` 读 `VSYNC` / `MAX_TEXTURE_SIZE` / `NAME`，并回读 `SDL_GetRenderVSync` 与默认缩放模式，把渲染后端信息变成可观测项。
- **一致的日志与窗口**：错误走 `SDL_LogError`（Android 转发 logcat），`SDL_WINDOW_HIGH_PIXEL_DENSITY` 处理高 DPI，`SDL_HINT_VIDEO_DRIVER=dummy` 保留无头模式。

**刻意没用的**：GPU API 全量重写（2D renderer 在 SDL3 已自动 batching，瓶颈在 CPU 模拟；真要上 GPU 应另开 `gpu` 插件）、main callbacks（与 `Frontend::poll` 输入归一化契约冲突，会双重消费事件）、音频流 / IME / 异步窗口（项目无对应需求）、logical presentation 整数缩放（会改变渲染坐标域，需重做 `screenToTile` 与 `SDL_ConvertEventToRenderCoordinates`，收益不抵风险）。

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
├── sdl/                     自带渲染前端插件（sdl, Pixels, SDL2）
├── sdl3/                    对等渲染前端插件（sdl3, Pixels, SDL3）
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
8. **经济反馈**：钓鱼、采石、伐木评分随库存与人口动态变化，建屋同时消耗木材与石料，存粮有缓慢损耗，幸福计入食物安全加成；缺粮时人力从基建让给产粮。
9. **基于模拟实况的算法改良**：饮水求生通道、房屋继承与据点侧树木再生、疫病慢性化、幸福低通、生育软反馈、死因按主导衰减通道归因，详见 `改良说明-基于模拟实况.md`；用 `make balance` 复现实况 CSV。
10. **代际更替**：一屋多住 + 空闲床位分配 + 屋主继承 + 新生儿随父母入住 + 人口缺口生育反馈 + 疲劳紧急打断，把长程模拟从「必然灭绝」拉回可持续人口循环；视野内树木再生与木材目标封顶消除基建挤占产粮，详见 `改良说明-代际更替与住房共住.md`；用 `make lineage` 复现代际 CSV。
11. **小社群与政体**：默认 32 人 + 个体名称生成器（两种风格、纯哈希派生）、世袭首领 / 据点选举 / 可展示的据点计划（目标、进度、任期、纪要）、首领精灵王冠位；顺带修掉首帧人口为 0、难产自毁协程帧、同 tick 重复扩容等小社群下暴露的隐患，详见 `改良说明-据点政体与个体名称.md`；仪式行为与精灵 overlay 高位扩展见该文档「第四轮」。

**实测性能**（本沙箱 4 核 / 软件渲染）：1200 人 × 1800 tick 平均 **0.12 ms/tick**；800 人 × 20000 tick 稳定在 **0.12~0.24 ms/tick**，寻路队列 6~77；2400 人 × 6000 tick **0.48~0.71 ms/tick**。远低于 30Hz 模拟步长预算（33ms）。

### 用到的 C++20 特性

- **协程**（`<coroutine>`）：行为任务 `Task` / `promise_type` / `co_yield`
- **概念**（`concept Hashable64`）与 **ranges**（`<ranges>`）
- **三路比较**（`Vec2::operator<=>`）
- **`std::span`**（资源索引重建接口）
- **`std::erase`**（容器元素删除）
- **指定初始化**、**`constexpr`** 常量与函数、**`<bit>`** 等

## 存档格式

二进制小端，世界段 + 代理段各自带全量 CRC32，其后可按顺序追加可选段：

- **世界段**：`"COLY"` magic + 版本 + 种子 + 时间/天数 + 库存 + 营地坐标 +
  地形/海拔/资源/浆果成熟度/建筑/屋主数组 + CRC32（覆盖段内全部字节）。
- **代理段**：`"AGNT"` magic + 槽位数 + **RNG 状态** + 每代理 45 字节记录（含年龄）+ CRC32。

- **可选段**：`"CLNY"` 据点注册表（含分据点库存与归属）、`"CTXT"` 个体人格与记忆、`"AGID"` 个体名称与双亲，各自独立 CRC32；缺段按旧档兼容重建。
载入时校验 magic / 版本 / 各段 CRC，并对枚举范围、库存、坐标、屋主 id 做边界检查；任意字节篡改都会被拒绝。
**事务式载入**：全部解析与校验在临时对象上完成，通过后才一次性提交，热载入失败不会留下半初始化世界。
RNG 状态随档恢复，同种子后续演化不再分叉（协程、路径、冷却仍是快照式重置）。

## 移动端 100fps 性能

**口径先说清**：「100 帧」在移动端涉及三条独立节拍——

| 节拍 | 现状 | 100 是否可达 |
| --- | --- | --- |
| 模拟 tick | 0.12 ms/tick，30Hz 预算 33ms | 从来不是瓶颈 |
| 服务端推帧 | `--fps`，1..120Hz | 可达（实测 100.5Hz） |
| 浏览器渲染 | rAF + `AnimationDirector` | 需 120Hz 高刷屏 |

**硬件前提**：多数手机屏是 60Hz，rAF 与 VSync 物理上限就是 60fps；要看到 100fps 必须在 120Hz 高刷设备上跑。本轮优化的目标是**把每帧成本压进 10ms 预算并解除所有人为节流**，让高刷设备能稳定跑满，而不是声称 60Hz 屏能刷出 100 帧。

**实测**（800 人 / 单客户端 / 1001 精灵 / 视口 49×49）：

- 100Hz 推帧：优化前 **82.7Hz** → 优化后 **100.5Hz**（`make fpsprobe`）；120Hz 配置实测 126.0Hz
- 浏览器 `render()` JS 侧 P95：**1.325ms → 0.88~1.07ms**（约 -20%~34%，多次运行有 JIT/负载波动），100fps 预算余量约 8.9~9.1ms（`make perfbench`）
- 注意 perfbench 用 mock Canvas，**不含真实光栅化成本**，真机达标以 `F3` 调试面板的 `P95 / 帧预算 / 达标` 行为准

**关键改动**

1. **推帧固定网格调度**（决定性）：原先 `lastFrameMs_ = 实际触发时刻`，把每轮 `poll` + 出帧 + flush 的约 2ms 开销累积进周期，10ms 目标漂成 12ms。改为 `nextFrameMs += frameIntervalMs_` 绝对网格，`poll` 超时按「距下一帧」动态收敛（上限 5ms 不饿死命令/连接事件），落后超 4 帧重新对齐而非补偿式连推。
2. **解除人为节流**：`--fps` 上限 60→120；`AnimationDirector` 默认目标 100（上限 120，`?fps=` 可覆盖），节流系数 0.85→0.8（否则 120Hz 屏的 8.33ms rAF 会被误跳），降频下限 30→60。
3. **消除 encode/decode 往返**：`staticSliceFor` 缓存解码后的 `elevArr` 并挂到帧上，Canvas 渲染器不再每帧 `decodeB64(f.tiles.elev)`；动态三通道改脏标记懒编码；`sprites` 数组复用原地排序。
4. **热路径零分配**：精灵循环把等距投影内联为标量、插值写入复用缓冲，去掉每帧约 3000 次临时数组分配（100fps × 1000 精灵 = 10 万次/秒，原本是移动端 GC 抖动主因）。
5. **填充率优化**：篝火辉光烘焙成离屏位图、逐帧 `drawImage` + `globalAlpha` 表现呼吸；小地图同样改离屏烘焙（顺带修好高 DPR 下 `putImageData` 不受 `setTransform` 影响的缩放错位）。
6. **SDL3 原生前端**：`--no-vsync` 解锁屏幕刷新率限制，`--fps N` 用 `SDL_DelayPrecise` 限帧避免全速空转烧电。
7. **可观测**：`F3` 面板显示 `FPS/目标`、帧耗时 P95、`帧预算 10.0ms · 达标/未达标`；`make perfbench` 与 `make fpsprobe` 把两条节拍的达标情况变成可复现断言。

**移动端起步配置**（Termux，120Hz 高刷设备）：

```bash
./build/colony_server --port 8088 --agents 400 --fps 100
# 手机浏览器打开 http://localhost:8088/?fps=100，F3 看达标行
```

## 前端 UI 重构（拓荒纪元）

原来的浏览器界面确实不像游戏：一条扁平 header 塞着原生 `<select>` 与 9 个按钮，所有 HUD 又用 `fillRect`/`fillText` 硬画在 canvas 里；移动端 header 换行成 110px、画布却按固定 53px 扣除，底部溢出 57px，信息条、时间卡、小地图、日志、页脚彼此叠压。本轮彻底重构，帧协议与命令枚举零改动。

**画布只画世界**：`canvas-renderer.js` 删掉全部 HUD/帮助/调试/统计图/日志/小地图/选中面板绘制，render() 只留等距瓦片、精灵、昼夜光晕与气候粒子；剥离后 `perfbench` P95 从 ~0.88ms 降到 **0.703ms**（10ms 预算）。

**DOM 游戏 HUD**：新增 `ui.css` 设计系统（玻璃层次、发光强调、圆角、动效、安全区）与 `ui.js` 控制器，`index.html` 重写为顶栏资源胶囊、左侧情报卡（日历/议事厅/据点/天候）、右侧大陆地图、右下事件流、底部动作坞、抽屉（操作指南/运行诊断/统计图）与自定义帧源菜单。原生选择框消失，改为带描述与选中态的弹出菜单；小地图与统计图各用独立 canvas，按帧节流更新（`~11Hz`），世界画布仍保持 100fps。

**响应式重做**：`#app` 用 `100dvh` flex，`stage` 用 `flex:1` + 绝对定位画布，彻底去掉 53px 假设；手机端顶栏两行、情报条横滑、小地图缩到右下、抽屉变底部 sheet、动作坞横滑并让位给核心动作，选中检视卡与小地图/日志互不叠压。

**让新机制可见**：点选居民打开检视卡，除五项需求条外还按需拉 `/api/agents/{id}`，展示四项出生人格、经验、记忆强度、视野、归属与近期成败 —— 前两轮的视野与 context 终于看得见。统计图也重画为渐变面积折线、圆角柱与不重叠标签。

验证：`make uie2e`（73 项真浏览器断言，桌面/手机/超窄/横屏/平板/宽屏）、`make e2e`（141 项）、其余全套全过；`fpsprobe` 100.5Hz。详见 `功能扩展-前端UI重构.md`，并附重构前后对比图。

### 后续探查与优化

重构后又用真浏览器做了布局矩阵与运行时探查，修掉四个只在特定条件下暴露的问题：横屏 844×390 时纵向情报轨 550px 被舞台裁掉三张卡（短视口改横滑紧凑卡）；中等宽度顶栏挤到只看得见一个资源胶囊（收标签后横屏 5 项全露）；检视卡行为 chip 误取 `sel.sub` 首段显示成地形名；离线 `json` 帧源选人后检视卡不出现（补最小面板并明确不拉在线 `/api/agents`，避免串档）。同时把 DOM 无条件写入改为差分 + Web Animations、日志改用节点池，`MutationObserver` 实测 **98 → 40 次/秒**，稳定状态下只剩真实数据变化；交互反馈绕过 90ms 节流，主循环传惰性 getter 不再每帧构造状态。

## 个体 context 机制

处境相同的两个居民不再做同一件事。`AgentContext` = 四项出生人格（谨慎/好社交/恋家/勤勉，随机流派生、终身稳定）+ 记忆经验（最近行为、连续成败、失败目标与回避、已知资源点强度、近期成败倾向、累计完成行为数）。

**真进决策**：人格与记忆只缩放 `s[k]>0` 的效用项，不越过需求/资源/地形门槛；谨慎者夜间少游荡、失败回避更明显，勤勉者偏向劳作，好社交者偏向社交与议事，恋家者偏向回家睡觉休养。协程结束时统一写记忆（到达即成功、寻路失败即失败并短期回避该目标），衰减合并进 `updateNeeds` 已有的 O(cap) 循环，`startWalk` 拦下对刚失败目标的重试。`known > 0.5` 时视野 +1，与个人攒下的经验和别人临时告知的共享视野形成两层。

**完整随档**：新增第四段 CTX（magic/版本/count + 28B 紧凑记录 + CRC），人格与记忆都持久化，热载入后个体经历延续；旧档无段时按 `look+seed` 派生人格、记忆清零；CRC 合法但字段非法的坏档仍被拒。世界段、代理段、COLO 段与帧协议零改动。

**可观测但不加帧通道**：`/api/agents/{id}` 带 `context` 对象，`/api/config`、`/api/diagnostics` 带常量与聚合，帧复用现有 `meta` 通道加 `avgKnown`/`avgExperience`（与 `avgVision` 共用已有遍历），`F3` 加一行。

对照证明：把存档里全员 `sociability` 改成 255 并重算 CRC，两份同状态模拟跑 400 tick 后随机流与行为位和分叉。行为分布有意变化，三组演化指纹重标；12000 tick 长跑 `guardRepairs=0`、食物有界，100fps 底线保住。详见 `功能扩展-个体context机制.md`。

## 分据点独立库存与个体视野

你观察得对：原先所有据点共用一份全局库存，据点只有地理意义没有经济意义；居民对资源的查询也是「据点半径内全知」。本轮两处一起改了。

**每据点一份账**：库存移到 `Colony::stock`，采集/吃粮/建屋/出生损耗/建城消耗/商队结算/议事缺口/效用阈值全按所属或聚焦据点核算；居民吃饭睡觉回自己据点而不再跨大陆跑。COLO 存档段升到 v2（每记录 +12B 库存），v1 与无段旧档按兼容镜像回填，世界段与代理段格式零改动。帧/HUD/API 的库存口径统一为**当前聚焦据点**并显式标注。

**每个居民一双眼睛**：`visionRadius` 基础 9 格，夜间 ×0.70、恶劣天气 ×0.80、年长 ×0.85、低健康 ×0.85，钳到 [4,16]；资源与饮水查询都收进这个 tile 级硬半径（原先 `ResGrid::nearest` 的 `maxRing` 其实是 16×16 桶环，已补 `maxTileR` 收紧）。议事统计圈内可见资源点广播给参与者、社交互相交换，短期视野 +3，纪要记录共享数。视野与共享都是运行态推导，不落盘。

口径与性能：议事仍是全局一次、缺口按聚焦据点算；统计图库存序列切换据点会有台阶。实测 `fpsprobe` 100.5Hz、`perfbench` P95 1.491ms / 10ms 预算，100fps 底线保住；三组演化指纹按新逻辑重新标定。详见 `功能扩展-分据点库存与个体视野.md`。

## 世界生成 / 据点逻辑优化与总审查

**生成更快，地形逐位不变**：高程场与湿度场原先各算一遍域扭曲（`warpX/warpY`，每格 6 次 3-octave 噪声采样），现在阶段 1 缓存、阶段 5 复用，20 次均值 **49.6 → 42.9 ms**（-13.5%）。同种子哈希、营地选址、连通格、资源数全部逐位一致，并把种子 4242 的地形指纹写成回归护栏。试过给营地选址加二维前缀和，实测无收益已回退。

**据点逻辑**：生成期算好的连通陆掩码直接供建城与定居者落点复用，`foundColony` 从 0.466 → **0.022 ms**；仅小屋增删才让掩码失效（篝火不阻挡通行）。定居者落点现在必须可达且在据点半径内，找不到就回退中心格。`colony(id)` 改 O(1) 索引，`coloniesJson` 的人口统计从 O(据点数 × 人口) 降为一次遍历。

**总审查修掉的问题**：
- 开局主篝火不进帧：`findCamp` 直接写 `building[]`，生成末尾漏了建筑索引重建（实测帧内篝火 0 → 1）
- 存档据点段只查 `id < MAX_COLONIES`，未查唯一性与 `id < count`；可构造 CRC 合法的重复/稀疏 id 坏档，且旧建城逻辑 `back().id+1` 可能产出越界 id。现载入加不变量校验，建城取最小未用 id
- WS / HTTP 数值字段的 `static_cast<int>(double)` 与路径 `atoi` 对恶意超大数值是 UB，且校验发生在转换之后。改用先挡 `NaN/Inf/越界` 再转换的安全解析

详见 `审查报告-世界生成与据点.md`，含遗留风险（SDL3 实跑、mock Canvas 口径、WASM 备选路线等）与完整验证清单。

## 议事机制与稳定性

**议事不再是「一人拍板」**：`decreeUrgency()` 按粮食 / 石料 / 木材 / 住房缺口与士气给出六种议题的确定性紧迫度；参与者按空间格序逐个投票（长者 2 票、普通 1 票，叠加外观派生的微小个人偏好），胜出议题须**严格过半**且非「维持现状」才形成 60 秒决议。未形成多数意见也会消耗 45 秒冷却，避免反复空开刷日志。会议理由（粮食短缺 / 石料不足 / …）与票型一起进会议纪要。

**决议真正生效，且不越界**：旧实现在效用评分门槛之后无条件 `+=`，会把饥饿、疲劳、无石可采的居民推进行不通的行为。现在只放大 `s[k] > 0`（本就可行）的目标行为（`×1.8 + 0.06`），并对该行为的资源搜索半径 `+6`，且**评分与执行协程用同一半径口径**，杜绝「选中却找不到资源」的空转。同种子对照：600 人 × 200 tick，无决议采石 0 人·tick，优先采石 101813 人·tick，遵守度 91.7%。

**可观测**：帧 `meta` 带 `decreeAdherence`（当前行为命中决议目标的人口占比）、`decreeReason`、`decreeVoters/WinnerVotes`；新增 `council` 通道（1Hz stats，关键帧必带）输出容量 24 的会议纪要环形缓冲，含每届时间、参与人数、长者数、各议题加权票；`/api/decree` 返回同样结构，`/api/state` / `/api/diagnostics` / `/api/config` 补齐相应字段。议事卡显示遵守度与票数，诊断抽屉显示上届会议与纪要容量。

**运行态，不进存档**：按约定议事状态与纪要都不落盘；`newWorld` / `load` 清空 `decree`、`councilHistory`、冷却，存档格式与 CRC 零改动。

**稳定性**

- **关键帧自包含**：`frameToDeltaJson` 现在对 `pkt->keyframe` 强制输出 `meta` 与 `history/colonies/climate/council`，不再依赖外部降频标志。此前视口变化或 resync 产生的关键帧可能恰好 `meta=null`，新建帧源会合成空骨架；resync 后会议纪要也要等下一个 1Hz 统计帧才回得来。
- **resync 恢复点**：端到端断言锁定 resync **之后**到达的关键帧（历史关键帧会被 `waitFor` 误命中），验证纪要、遵守度、票型立即重建，连续差分期合成帧始终持有纪要。
- **长跑 × 热载入**：4 轮「900 tick + 存 + 载」后议事状态干净、无数值守卫修复；`guardState()` 双次兜底照旧，正常演化 `repairs` 恒为 0。
- **确定性护栏**：议事逻辑有意改变行为分布，三组演化指纹按新逻辑重新标定（两次独立运行逐位一致才写入），仍是「改动不得悄悄改变结果」的护栏。

## 测试

`make test` 运行 **288 项**回归：地形、存档、性能、A*、经济闭环、帧协议、插件与 C ABI，
加命令校验、会话隔离与速率、静态握手与增量帧、事务式载入、跨帧寻路目标覆盖，
以及统一视口钳制、精准缓存失效、Save/Load 对称等本轮新增断言。全部通过。

`make webcheck` 另有 39 项离线帧的 Canvas 渲染校验；
`make uie2e` 自动起后端并用 Chromium 跑 **79 项**真实浏览器 UI 回归（桌面/手机/超窄/横屏/平板/宽屏布局矩阵、抽屉、帧源菜单、检视卡与个体 context、命令与键盘的即时反馈、DOM 运行时卫生、离线帧源降级、无溢出与无脚本错误）；
`make e2e` 自动起后端跑 **145 项**端到端断言（95 项 HTTP 轮询 + 50 项 WebSocket；真实 `RemoteFrameSource` + mock Canvas）：
服务端自走时钟、握手、增量帧合成与渲染、命令生效、会话隔离、非法命令拒绝、
管理员 token、速率限制、带宽、静态托管与路径穿越。

`make wstest` **25 项** WebSocket 协议层回归（RFC 6455 标准 Accept 向量、帧编解码、masked 校验、
半包/粘包/分片、ping/pong）；`make deltatest` **26 项**帧差分算法回归（关键帧、变长记录、
120 帧连续差分零漂移、视口变化/resync 触发关键帧）；`make wse2e` **50 项** WebSocket 端到端
（101 升级、主动推帧、差分合成、命令与会话隔离、限流、原始 TCP 分片、resync + 会议纪要恢复、rehandshake、带宽、断连清理）。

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
- **统计图**：核心 180 点环形历史采样（含 17 种行为分布），`charts.js` 自绘四格/窄屏三图，`G` / `F2` 打开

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

---

## v0.0.1.alpha.1 · 第八轮：单位面积容人限制 / 新增死因 / 生育行为

- **承载量**：`承载量 = πr² / 12 + 每间小屋 +4`（基础 126 人），叠加 5×5 窗口最多 6 人的局部密度约束；每 tick 复用既有 O(cap) 遍历刷新缓存，效用评分 / 生育 / 帧诊断共用同一口径
- **四类新死因**：疫病（超载 × 局部密集）、失温（冬/雪/风暴 + 夜间 + 无屋）、过劳（疲劳 > 92 未休息）、难产（生育时确定性哈希），统一由 `health<=0` 走 `killAgent` 分账统计；拥挤压力钳位 1.5，大人口开局不会瞬间崩盘
- **生育行为**：删掉全局计时器刷人，新增第 15 种行为 `Beh::Mate` 与协程 `behMate`；需成年、有房、粮足、双方冷却结束、伴侣在附近、据点不超载、落点不超密，孕育 90 tick 后再校验一次，诞下 0 岁婴儿并扣 6 粮
- **可观测**：帧 `meta`、`/api/state`、`/api/diagnostics` 同步承载/拥挤/可育人数与七类死因；据点卡显示「人口/承载」与拥挤百分比，`F3` 新增「承载与生育」「死因分布」两组，统计图行为柱扩到 15 项
- **存档兼容**：`birthCd` 与各类缓存均为运行态，不进 AGNT / CTX / COLO 段；旧档载入照常演化

全套回归 `test` 288 / `wstest` 25 / `deltatest` 26 / `webcheck` 39 / `locale2e` 14 / `e2e` 145 / `wse2e` 50 / `uie2e` 79 全过；三组确定性指纹按新机制逐位重标，`fpsprobe` 100Hz 与 `perfbench` 余量不变。
详见 `功能扩展-承载量死因与生育.md`。

---

## v0.0.1.alpha.3 · 稳定性加固

- **服务层**：忽略 SIGPIPE；HTTP 头/正文循环发送（`MSG_NOSIGNAL`）；监听 fd 非阻塞 + 每轮限量接入 8 个；慢连接收包预算 120ms×16 收紧为 25ms×8；`Content-Length` 只在头部区域大小写不敏感解析；超大请求体排空后回 413（不再 RST）；静态文件 8 MiB 上限；所有 `/api/*` 统一进令牌桶。
- **协议层**：拒绝保留 opcode、未 mask 帧、控制帧扩展长度与超 125 字节控制帧、64 位长度最高位置位；`parse` 支持 `offset`/`eraseConsumed`，读缓冲一次 recv 批量解帧、末尾统一擦除（消除 O(n²) 拷贝）；显式 `fragActive` 分片状态机拒绝孤儿续帧与嵌套分片。
- **核心层**：`double→float` 越界转换改由 `jsonFloat` 前置拦截（非法值返回 NaN 交给 `validateCommand` 拒绝）；协程 `unhandled_exception` 不再 terminate，吞掉并计数；`guardState()` 移到空间哈希之前并扩到 `evalT`/`target`/`hut`/`pathState`/`pathAt`；32 处坐标取整统一走 `tileCoord()`；寻路加界内检查、目标范围校验与 `came` 链世代戳/步数上限；坏档 `speed` 拒绝载入。
- **可观测**：`/api/stats` 与 `/api/diagnostics` 新增 `wsRejected`、`coroutineExceptions`（正常恒 0）。

全套回归 650 项 PASS / 0 FAIL（含新增 8 项 WS 协议边界用例）；ASan/UBSan 下 402 项 PASS，无内存错误与未定义行为；同种子长程指纹、帧差分 120 帧零漂移、存档往返一致性均保持通过。
详见 `发布说明-v0.0.1.alpha.3.md`。

---

## v0.0.1.alpha.4 · 继续加固 + 热更新脚本（JS）

- **继续加固**：内部计时改用 `steady_clock`（NTP/改表回拨不再卡住会话过期、限流窗口与推帧网格）；413 排空加下溢保护与 2 MiB 总预算；`poll` 异常与 `EINTR` 显式处理；监听 fd `POLLERR`/`POLLNVAL` 直接收敛退出；热更新连续失败退避，坏脚本/挂死脚本不反复拖慢模拟时钟。
- **热更新脚本**：`scripts/tuning.js` 一份文件两种引擎——默认零依赖内置 JS 对象字面量解析（白名单 8 个字段、硬范围、重复 key/夹带语句/超大输入拒绝、失败保留上一版），`--script-engine node` 时 fork/exec 真实执行 JS 并取 stdout JSON（1.5s 超时、64 KiB 输出上限、SIGKILL 回收）。触发方式：每秒 mtime 检查 / `kill -HUP <pid>` / `POST /api/reload`。
- **参数生效**：`aiEvalInterval`、`aiEvalStagger`、`pathBudgetPerTick`、`pathQueueLimit`、`logCapacity`、`apiTokensPerSec`、`wsOutQueueLimit`、`scriptCheckMs` 由 `TuningParams` 统一进入模拟与服务层；默认值逐项等于加固前常量，确定性指纹不漂移。
- **可观测**：新增 `/api/hotreload`、`POST /api/reload`，`/api/config` 带 `tuning` 段，`/api/stats` 与 `/api/diagnostics` 增加 `hotReloads` / `hotReloadFails` / `tuningVersion`。
- **回归**：新增 `make tuningtest` 24 项（解析、回滚语义、Node 引擎、挂死超时、坏输出）；全套 698 项 PASS / 0 FAIL。

详见 `发布说明-v0.0.1.alpha.4.md`。

---

## v0.0.1.alpha.5 · 内嵌 Lua 沙箱（修正引擎选型）

- **选型纠偏**：实测游戏本体 `.text` 532K，Node 二进制 121M（约 206 倍），QuickJS 0.8.0 `.text` 962K（1.8 倍），完整 Lua 5.4.6 `.text` 229K（43%）；vendor 裁剪后 `.text` 175K，实际链接增量仅 189K。JS 路线要么依赖巨型外部运行时、要么引擎比游戏大；改用 **Lua 进程内沙箱**，是唯一「引擎比游戏小」且能真实执行脚本的方案。
- **vendor 最小化**：`third_party/lua/` 只保留 VM/编译器/状态机、辅助库与 `base`/`math`/`table` 三个安全库；不含 CLI、`luaL_openlibs`、`io`/`os`/`package`/`debug`/`coroutine`、测试与文档。MIT 授权。
- **沙箱约束**：`base` 里 `load`/`loadfile`/`dofile`/`require`/`print`/`setmetatable` 等置 nil；自定义 allocator 限 4 MiB；`LUA_MASKCOUNT` 指令 hook 限 20 万条，死循环在 VM 内毫秒级中断（实测 38ms，Node 模式需 1.5s 超时 + SIGKILL）；每次重载新建/销毁 state，无跨次残留。
- **校验统一**：Lua 表序列化成 `key: value` 文本后仍交给 `parseTuningText` 的白名单 + 硬范围 + 原子替换，不另开一套规则。
- **引擎开关**：`--script-engine lua`（默认）/ `builtin`（零依赖 JS 子集解析）/ `node`（外部可选，明确 121M 体积代价）；默认脚本改为 `scripts/tuning.lua`，`scripts/tuning.js` 保留为 builtin/node 示例。
- **构建**：`Makefile` 与 `CMakeLists.txt` 增加 `colony_lua` 静态库（C99）与 `src/core/LuaTuning.cpp`；`CMake` 项目语言加 `C`。

实测：Lua 计算动态参数热生效、`os/io/require` 全不可见、死循环 38ms 中断、超范围回滚、服务端持续健康。新增 16 项 Lua 沙箱回归，全套 730 项 PASS / 0 FAIL。

详见 `发布说明-v0.0.1.alpha.5.md`。

---

## v0.0.1.alpha.6 · Plugin Loader 统一底座

- **统一对象**：脚本 / 内容加载器（不是功能模块插件）。`Loader` 接口 = `name` / `kind` / `caps` / `quota` / `load`，`load` 失败不得改 `out`，底座据此实现原子替换与回滚。
- **注册方式**：编译期静态注册 + `scripts/loaders.json` 清单，不用 dlopen；官方三加载器（默认 `lua` 沙箱、`builtin` 零依赖解析、可选 `node`）收敛为首批，第三方注册后 `official=false` 明确标记。
- **四项职责**：生命周期与发现（枚举/启停/安全卸载/mtime 热重载/失败退避）、沙箱与配额（每加载器独立 `quota`）、版本与依赖协商（ABI 双端硬校验 + `Cap` 能力位 + `order`）、可观测与 API（`/api/plugins` 全量状态、`/api/hotreload` 兼容口径、`/api/config` 的 `pluginBase`、统计累计计数）。
- **清单**：`abi` / `active` / `script` / `enabled` / `checkMs`；ABI 不匹配拒绝整份清单，未知或禁用 active 明确拒绝；每个加载器有独立 `defaultScript`，按名重载不会串用他人脚本。
- **兼容**：`--script` / `--script-engine` 保留为覆盖，新增 `--manifest`；`/api/hotreload` 口径不变，字段只做加法。

新增 `make loadertest` 48 项回归（含第三方加载器接入示例）；全套 826 项 PASS / 0 FAIL。设计与接入规范见 `Plugin-Loader-底座设计.md`，发布说明见 `发布说明-v0.0.1.alpha.6.md`。

---

## v0.0.1.alpha.7 · 底座审查与增稳

- **异常隔离**：底座 `try/catch` 包住 `load` 与 `apply_`（`loaderExceptions` 计数），主循环加护栏（`loopExceptions` 计数、连续 8 次才收敛退出）；第三方加载器抛错不再终止进程。
- **输出健壮**：`/api/plugins` 的状态 JSON 改动态拼接，长错误裁剪 256 字节，杜绝固定缓冲截断成非法 JSON。
- **冷却补齐**：手动重载改用底座全局冷却，`POST /api/plugins/reload?name=xxx` 无法绕过 200ms 限制反复触发子进程超时。
- **配额生效**：底座按 `quota.maxScriptBytes` 预检；Lua 内存/指令、Node 超时/输出上限由各自 quota 驱动执行原语。
- **单一校验口径**：新增 `validateTuningParams()`（与 `parseTuningText` 共用字段表），底座写入前强制复核候选；NaN 哨兵拦截「返回 true 但未写」。
- **解析与协商收紧**：清单 key 后必须紧跟冒号；`externalBin` 由加载器声明；`MAX_LOADERS` 上限、`abiOk` 标记、禁用/卸载 active 留痕。

新增 18 项审查回归，全套 862 项 PASS / 0 FAIL；ASan/UBSan 下 508 项 PASS 无内存错误与 UB。详见 `审查报告-加载器底座与增稳.md` 与 `发布说明-v0.0.1.alpha.7.md`。

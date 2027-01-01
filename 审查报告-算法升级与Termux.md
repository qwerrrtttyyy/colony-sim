# 审查报告 · 算法升级与 Termux 适配后的全项目复核

审查对象：当前交付的 66 个文件、约 8,300 行（核心库 + SDL 前端 + HTTP/WS 后端 + 浏览器前端 + 4 套回归）。
审查基准：**上一轮「帧差分 + Termux 适配」交付版**，重点看新引入的机制在真实部署路径下是否成立。
本报告为**审查与实证记录**（当时未修改源码）。**后续已按第六节顺序全部修复，版本重置为 `0.0.1.alpha.1`**，
落地实现与验证结果见 `README.md` 末尾「v0.0.1.alpha.1 · 本轮修复」、`插件化架构说明.md`、
`TERMUX.md`、`frontends/web/README.md` 及 `make e2e locale2e`。文中 P0/P1 项均已修复或按设计取舍，
保留此文作为问题复现依据与历史对照。除特别注明外，所有数字均在本机实测得到。

**落地时额外发现并修复的回归**：世界级帧缓存按 tick 缓存，暂停时 tick 不增长会让 `meta.paused` 永远为 0，
现于 `App::apply` 显式让缓存失效；`make locale2e` 的暂停断言即为此新增。

---

## 一、结论

整体架构依然扎实：核心零前端依赖、帧/命令线协议、会话隔离、世界级帧缓存、桶索引、WS 差分，方向都对，且 107 + 26 + 25 + 30 + 43 + 24 项回归全过、`-Wall -Wextra` 无警告。

但**上一轮新加的三处「自适应 / 适配 / 差分配套」逻辑有真实缺陷**，且恰好都集中在手机这条路径上：

| 级别 | 问题 | 实证 |
| --- | --- | --- |
| **P0** | CMake 构建链缺 `Session.cpp`，`colony_server` 必链接失败 | 11 个 undefined reference |
| **P0** | Termux 文档/脚本不处理共享存储 `noexec`，按你当前目录直接跑会「编译成功、启动失败」 | 逻辑 + 路径分析 |
| **P0** | `--fps` 降频公式方向反了，Termux 默认 15Hz 时 HUD 数据刷新慢 3.4 倍 | 2.33Hz vs 目标 8Hz |
| **P0** | WS 部分发送时丢弃剩余字节，破坏流式帧边界，连接静默卡死 | ws.hpp 解析器实证 |
| **P1** | `resync` 绕过限流，单客户端带宽放大 11 倍 | 0.03 → 0.33 MiB/s |
| **P1** | 手机 `make -j$(nproc)` 有 OOM 风险 | 并发编译内存估算 |

**一句话**：桌面 30Hz 路径基本健康；**Termux 15Hz + 从共享存储启动这条真实用户路径，是本次最需要补的**。

---

## 二、P0 阻塞项（4 个）

### P0-1　CMakeLists 漏掉 `src/core/Session.cpp`

`add_library(colony_core STATIC ...)` 列了 7 个 `.cpp`，Makefile 的 `CORE_SRCS` 是 8 个 —— 差的正是后来补会话机制时新增的 `Session.cpp`。

按 CMake 源文件集合模拟链接，实得：

```
App.cpp:              undefined reference to `col::Session::clampViewport()'
NetworkFrontend.cpp:   undefined reference to `col::SessionRegistry::get(...)'
server.cpp:            undefined reference to `col::SessionRegistry::expire/create/get(...)'
server.cpp:            undefined reference to `col::Session::rateOk(...)'
```

`colony_server`、`colony_tests`、`colony_dump` 全部会挂在链接阶段；`colony_ws_protocol_test` 因是 header-only 不受影响。**任何用 CMake 而非 Makefile 的构建（IDE、CI、第三方打包）100% 失败。**

> 修复：在 `add_library` 里补 `src/core/Session.cpp`（一行）。建议同时加一条 CI 用 CMake 构建，避免 Makefile 与 CMake 源文件清单再次漂移。

### P0-2　Termux 路径没处理「共享存储 noexec」（与你当前处境直接相关）

你上一轮问的是 `/storage/emulated/0/colony-sim/` 怎么进 Termux。当前 `TERMUX.md` 写的是：

```
cd <项目根>
bash termux-setup.sh
```

`termux-setup.sh` 里也只有 `cd "$(dirname "$0")"`，**没有任何「是否在 Termux 家目录」的检查或引导**。于是如果把目录留在 `/storage/emulated/0/colony-sim/` 里直接跑：

1. `bash termux-setup.sh` —— 由解释器执行，不受 `noexec` 影响，能跑
2. `pkg install` / `make` —— 工具在 `$PREFIX/bin`，也能跑
3. `make test wstest deltatest` —— 会先执行 `./build/colony_tests` 等产物，**在共享存储 FUSE 挂载上 `noexec`，直接 `Permission denied`**，脚本因 `set -e` 停在这里
4. 即便跳过自检，最后 `exec ./build/colony_server` 同样失败

而且共享存储经 FUSE/sdcardfs 挂载，编译期大量小文件读写会显著变慢，属"能跑但很难受"。

**这与上一轮答复里「复制进家目录才能编译运行」是一致的，但项目自己的 Termux 文档和脚本没有把这条约束固化下来**，用户按字面操作会踩坑。

> 修复建议：脚本开头检测当前路径是否在 `$HOME` 下，若不在则提示/自动 `cp -a` 到 `~/colony-sim` 并切换过去；`TERMUX.md` 明确写"不要在 `/storage/emulated/0` 内直接编译"。

### P0-3　`--fps` 降频公式方向反了

`server.cpp:436`：

```cpp
const int md = std::max(1, 30 / std::max(1, 1000 / frameIntervalMs_) * 4);
fl.meta = first || (seq_ % md == 0);
```

`1000 / frameIntervalMs_` ≈ `fps`，所以 `md = 30 / fps * 4`。要维持固定 **8Hz**，正确应是 `md ≈ fps / 8`；当前是**反比**，帧率越低间隔反而越大：

| 推帧率 | `md` | 实测 meta | 目标 | 实测 dots | 实测 log |
| --- | --- | --- | --- | --- | --- |
| 15Hz（Termux 默认） | 8 | **2.33Hz** | 8Hz | 1.67Hz | 1.00Hz |
| 30Hz（桌面默认） | 4 | 7.5Hz | 8Hz | 5Hz | 2Hz |
| 60Hz | 2 | **55.5Hz** | 8Hz | 37Hz | 13.75Hz |

60Hz 下 meta 每帧都发，每帧多 268 B 纯属浪费；15Hz 下人口/库存/时钟 3.4 秒才跳一次，手机端 HUD 像"卡住了"。HTTP 轮询路径（`:515`）硬编码 `%4/%6/%15`，与 WS 路径还不一致。

> 修复：`md = std::max(1, fps / 8)`，dots/log 用 `fps/5`、`fps/2` 独立算；HTTP 路径共用同一组周期常量。

### P0-4　`wsSend` 部分发送丢弃剩余字节 → 破坏 WebSocket 帧边界

```cpp
const ssize_t n = ::send(c->fd, frame.data(), frame.size(), MSG_NOSIGNAL);
if (n >= 0 && static_cast<size_t>(n) < frame.size()) {
    if (++c->drops > 30) closeClient(c->fd);
    return;   // 剩余字节直接丢弃
}
```

WebSocket 是**流式**协议，帧头与 payload 不能只发一半。一旦内核发送缓冲只剩一点空间，`send` 返回部分写入，剩余被丢，客户端读到的就是一个"声明 27KB、实际只有 100B"的残帧。

用项目自己的 `ws.hpp::parse` 验证后果：

```
截断帧解析 rc=0 (等待更多数据), consumed=0, 缓冲残留=100
后续正常帧拼接后 rc=0, consumed=0     ← 永远凑不满声明长度
```

即连接**静默假死**：浏览器原生 WebSocket 不会因"等待数据"触发 `onclose`，前端 `WebSocketFrameSource` 只在 `onclose` 重连，所以不会自愈，画面定格且无任何报错。这是差分帧变大（关键帧 27KB）后更容易触发的窗口。

> 修复：每连接维护发送缓冲 + `POLLOUT` 续发；或退一步，部分发送时**直接关闭连接**（前端已有 2 秒自动重连，比假死好得多）。当前实现是三种里最差的一种。

---

## 三、P1 重要项（4 个）

### P1-1　`resync` 绕过限流，可被用作带宽放大

`handleWsCommand` 里 `resync` 分支在 `s->rateOk(ms)` **之前**返回；`ping` 分支同样。而每次 `resync` 会 `delta->reset()` + `since=0`，逼服务端下一帧发 27KB 关键帧。

实测（15Hz 后端，每 10ms 发一次 resync）：

```
2s 内: 帧 31, 关键帧 31, resync_ack 180
下行 675.6 KiB = 0.33 MiB/s (单客户端)，相对 0.03 MiB/s 基线放大约 11 倍
```

31 帧**全是关键帧**，差分完全失效。按 256 会话上限外推，出站可到 80 MiB/s 量级，且 `resync_ack` 本身也不受限流。

> 修复：把 `resync`/`ping` 也纳入 `rateOk`；再给 resync 单独加"1 秒最多 1 次"的冷却。前端丢帧检测才有必要发多次，但服务端不需要响应每一次。

### P1-2　客户端 resync 风暴

`WebSocketFrameSource.requestResync()` 调用 `super.requestResync()` 后置 `since=0`、`cachedFrame=null`，但**没有把 `seq` 归零**。`merge()` 的判据 `d.seq !== this.seq + 1` 会对后续每个 delta 再次触发 `requestResync()`，即 keyframe 到达前（约 1~2 帧）重复发 resync 消息。配合 P1-1 会共同放大。

> 修复：`requestResync()` 里同时 `this.seq = 0`，并加"pending resync"标志避免重入。

### P1-3　手机 `make -j"$(nproc)"` 的 OOM 风险

`termux-setup.sh` 无上限并发编译。8 核手机 `-j8` 同时编 `Sim.cpp`/`Frame.cpp` 等 O2 单元，clang++ 单进程常见 100~300MB，峰值可达 1~2GB；中低端机容易被 LMKD 杀掉，报错表现成莫名其妙的编译中断。

> 修复：默认 `-j2`，或 `MIN(2, nproc)`；同时 `make test` 的长测在手机上会明显耗时，建议脚本里用 `make test wstest deltatest` 之外的轻量开关。

### P1-4　Termux 工具链检测的兜底

`TERMUX` 判定用 `$TERMUX_VERSION` 或 `uname -o | grep -qi android`。前者可靠，后者在不同 Termux/内核组合下返回值不一致；`CXX` 切换依赖 `$(origin CXX) == default`，而本沙盒环境里 `CXX` 来自环境变量 `/usr/bin/g++`（`origin=environment`），**不会被切到 clang++** —— 若某用户在 shell 里 export 了 `CXX`，Termux 上会拿 `g++`（Termux 的 `g++` 包可能不存在）去编。

> 修复：Termux 分支下显式判断 `command -v $(CXX)` 是否存在，不存在再回落 clang++；`TMPROOT` 也建议 `$TMPDIR → $PREFIX/tmp → /tmp` 三级兜底（当前只有两级，Termux 若未设 `TMPDIR` 会写 `/tmp`，该目录不存在）。

---

## 四、P2 一致性 / 可维护性（5 个）

1. **Makefile 头部注释过时**：仍写 `make = 原生 SDL2 前端`（Termux 下是 server），且未列 `deltatest`、`termux` 相关目标。
2. **CMake `COLONY_BUILD_SDL` 默认 ON + `find_package(SDL2 REQUIRED)`**：Termux 用 CMake 必须手动 `-DCOLONY_BUILD_SDL=OFF`；且用 `${SDL2_INCLUDE_DIRS}` / `${SDL2_LIBRARIES}` 旧式变量，新版 config 模式更推荐 `SDL2::SDL2`。
3. **`/api/admin` 无限流**：有 token 即可高频 `NewWorld`，每次触发全部会话 `rehandshake`（196KB × N）。属管理员操作，风险可控但建议加最小间隔。
4. **WS 控制帧分片未拒绝**：`ws.hpp::parse` 未校验"控制帧 FIN 必须为 1"（RFC 6455 §5.4）；`decodeSpriteDelta` 的 kind 边界用 `>` 而非 `>=`。都是合规细节，不构成实际崩溃。
5. **历史文档状态**：`审查报告-前后端结构.md` 已明确标注"后续已全部落地"，很好；`优化说明.md` 未标"历史版本"，其中的性能数字容易被误当作当前指标。建议统一加一行版本标记。

---

## 五、做得好的地方（复核确认）

- **差分协议设计**：精灵 key 稳定化（居民 `0x80000000|id`、资源 `tileIdx`、建筑 `0x20000000|tileIdx`）、变长记录（9B/5B/12B）、视口变化与 resync 自动出关键帧、HTTP 轮询**故意不做差分**（无状态跳帧无法累积）—— 这个取舍判断是对的。
- **确定性保障**：`BuildingGrid::collectRect` 与 `ResGrid::collectRectAll` 输出排序，避免桶内追加顺序导致深度排序抖动；`make dump` 两次结果一致（69,820 B / 905 精灵）。
- **世界级帧缓存**：`App::worldFrame()` 按 tick 缓存，多会话只做一次 meta/dots/log；`projectViewport(withMinimap=false)` 跳过 128×128 重采样。是这轮最有价值的架构优化。
- **安全面**：`validateCommand` 的 `isfinite` / 枚举范围 / 视口上界 / Tick 上界、`networkCommandAllowed` 白名单、滑动窗口限流、事务式载入、全段 CRC —— 上一轮实证过的 UBSan 漏洞没有回归。
- **回归覆盖**：`deltatest` 的「120 帧连续差分零漂移」是这类协议最关键的一条断言，做得对；`wse2e` 用真实前端帧源 + mock Canvas 跑完整链路，不是自说自话的单测。

---

## 六、建议修复顺序

| 顺序 | 动作 | 成本 |
| --- | --- | --- |
| 1 | CMakeLists 补 `Session.cpp`；补一条 CMake CI | 1 行 |
| 2 | `termux-setup.sh` 检测并自动把项目复制进 `$HOME`；`TERMUX.md` 写明共享存储 `noexec` | ~20 行 |
| 3 | 降频公式改 `fps/8`、`fps/5`、`fps/2`，HTTP 路径共用 | ~10 行 |
| 4 | `wsSend` 部分发送改为「关闭连接」或加发送缓冲 + POLLOUT | 10~40 行 |
| 5 | `resync`/`ping` 纳入限流 + resync 冷却；前端 `requestResync` 归零 `seq` 并防重入 | ~15 行 |
| 6 | 脚本 `-j2`、`TMPDIR` 三级兜底、Makefile 头部注释、CMake SDL 默认项 | ~20 行 |

前 4 项做完，Termux 手机路径才是真正可交付状态。

---

## 七、审查环境与未验证项

本机：g++ 11.4 / C++20 / -O2 / Node v24.21.0 / Linux x86_64。
已跑：`make test`(107)、`wstest`(26)、`deltatest`(25)、`e2e`(HTTP 30 + WS 43)、`webcheck`(24)、`synthcheck`、JS/shell 语法检查、`make dump` 复现性、三组 fps 实测、resync 放大实测、CMake 源文件集合链接模拟、ws.hpp 截断帧解析模拟。

**未验证**：
- **无 cmake 可执行文件**，CMakeLists 的构建问题通过"按其源文件集合手工编译链接"实证，结论等价但没跑真 CMake。
- **无真机 Termux / clang++ / emcc / SDL2 开发库**，Termux 分支用假 `clang++` + `TERMUX_VERSION=1 make -n` 验证了目标切换与工具链优先级，未做真机编译；共享存储 `noexec` 是基于 Android 挂载特性的路径分析，非真机实测。
- 未编译 WASM、未运行原生窗口；WS 不含 TLS（wss 由反向代理负责），未测反向代理部署。

# 功能扩展 · 个体 context 机制

## 目标

上一轮给了居民"一双眼睛"（视野与信息共享），但居民的决策仍只由全局状态 + 当下需求决定：两个人处境相同就会选同一件事。本轮给每个居民一份 **context**：出生人格（终身稳定）+ 记忆经验（随事件写入、随时间衰减），并让它真正进入效用评分与行为选择。

选择口径：**进效用评分与行为**、**完整随档持久化**、**复用现有通道 + 保 100fps**。

## 一、结构

`AgentContext` 与 Agents 的 SoA 列分离（不改动代理记录长度），每居民一份：

| 类别 | 字段 | 含义 |
| --- | --- | --- |
| 人格 | `caution` / `sociability` / `attachment` / `industry` | 谨慎 / 好社交 / 恋家 / 勤勉，`uint8` 归一到 [0,1]，**出生由 (世界种子, 出生外观种子) 哈希派生、终身不变** |
| 记忆 | `lastBeh`, `successStreak`, `failStreak` | 最近做过的行为与连续成败（饱和 15） |
| 记忆 | `lastGoal`, `goalAvoid` | 最近失败的目标 tile 与剩余回避秒数 |
| 记忆 | `known`, `outcome`, `experience` | 已知资源点强度 [0,1]、近期成败倾向 [-1,1]、累计完成行为数 |

四项人格彼此独立。旧档没有 context 时用**同一个** `look + seed` 纯函数派生人格（与出生同源），不消耗随机流，确定性。刻意不让出生人格额外消费 `rng`，避免新机制把全局随机流基线整体推移、连带影响地形资源与差分协议测试。

## 二、怎么真正改变行为

### 1) 进效用评分（`evaluateOne`）

与决议 boost 用同一套安全口径：**只缩放 `s[k] > 0` 的项**，绝不越过需求 / 资源 / 地形门槛。人格最大相对影响 `CTX_TRAIT_EFFECT=0.45`，记忆最大 `CTX_MEMORY_EFFECT=0.30`。

- 好社交 → 放大 `Socialize` / `Discuss`；恋家 → 放大 `SleepHut` / `SleepGround` / `Rest` / `EatStock`；勤勉 → 放大 `ChopWood` / `GatherStone` / `BuildHut` / `Fish`。
- 谨慎 → 夜间少 `Wander`；连续失败时对"最近那类行为"抑制更强。
- 近期 `outcome` 正向时更愿意探索与劳作，负向时保守；长期 `experience` 与 `known` 小幅强化劳作；连续成功强化、连续失败抑制 `lastBeh`。

### 2) 事件级记忆写入（`resumeTasks`）

协程 done 时统一调用一次 `rememberOutcome`，O(1)、不进每帧渲染热路径：

- 到达目标（`pathState==3`）→ 成功：`successStreak++`、`experience++`、`known += 0.06`、`outcome += 0.20`。
- 寻路失败或没找到目标 → 失败：`failStreak++`、`outcome -= 0.25`，记住 `lastGoal` 并置 `goalAvoid=20s`。

`startWalk` 会在居民想重试刚失败过的目标时直接判失败，避免反复撞同一块不可达资源。`startBehavior` 记录 `lastBeh`。

> 口径说明：这是**事件级**记忆，"走到目标"即记成功，因此"到达了但资源被别人采走"也记成功。要做动作级精确归因需要给每个协程分支埋点，本轮按性能与稳定性取舍未做。

### 3) 随时间衰减（合并进 `updateNeeds` 的已有 O(cap) 循环）

`goalAvoid` 线性归零，`known` 按 180s 尺度衰减、`outcome` 按 90s 尺度衰减；人格与 `experience` 不衰减。每 tick 只做 O(cap) 增量更新，无新增遍历、无堆分配。

### 4) 与上一轮视野的联动

- `known > 0.5` 时视野 `+1`：记得哪里有资源，就看得略远一点。
- 议事 / 社交的信息共享仍走 `sharedVis_`（运行态，不落盘），与长期 `known` 是两套：一个是别人刚告诉你的，一个是你自己攒下的。

## 三、存档：第四段 CTX

用户选了"完整随档持久化"，所以人格与记忆都写进档，热载入后个体经历延续。

- 段布局：`magic "CTXT"`(4) + `version=1`(4) + `count`(4) + `count × 28B` 紧凑记录 + `CRC32`(4)，CRC 覆盖段头与全部记录。
- **28B 逐字段写入**，不依赖结构体 padding，跨平台稳定；3B 保留字节必须为 0。
- 位置在 COLO 段之后；载入按 COLO 段实际长度定位，兼容 v1 / v2 COLO 段。
- **旧档（无 CTX 段）**：按 `look + seed` 派生人格、记忆清零，仍能载入。
- **坏档防御**：magic / 版本 / count==n / 段长度 / CRC 全校验；CRC 合法也要挡住非法枚举、越界 streak、非法目标 tile、非有限或越界的 `known/outcome/goalAvoid`。
- 世界段、代理段、COLO 段格式零改动，帧协议不加通道。

## 四、可观测（复用现有通道）

- `/api/agents/{id}` 新增 `context` 对象：四项人格 + `lastBeh/lastBehName`、两种 streak、`goalAvoid`、`known`、`outcome`、`experience`。
- `/api/config` 新增 `context` 常量组；`/api/diagnostics` 新增 `avgKnown` / `avgExperience` / `ctxRecords`。
- 帧 `meta`（现有 8Hz 通道，关键帧自包含）新增 `avgKnown` / `avgExperience` 聚合；`frameToJson` 与 `frameToDeltaJson` 两条序列化路径都带上。`F3` 面板加一行显示「记忆 / 经验 / 人格与记忆随档持久化」。
- 聚合与 `avgVision` 共用帧构建里已有的 O(cap) 遍历，零额外全人口扫描。

## 五、实测

| 指标 | 结果 |
| --- | --- |
| 12000 tick 长跑（1200 人） | pop 938、food 1003（有界）、`guardRepairs=0`、记忆字段越界 0 |
| 平均经验 / 已知资源记忆 | 716.1 次 / 0.887 |
| `fpsprobe` | 100.9Hz 附近，100Hz 目标达成 |
| `perfbench` | 复用现有通道，前端 P95 仍在 10ms 预算内 |

行为分布有意变化，三组演化确定性指纹按新逻辑重新标定（两次独立运行逐位一致才写入）；世界生成护栏逐位不变。

**对照证明**：把存档 CTX 段里全员 `sociability` 改成 255 并重算 CRC，载入两份同状态模拟各跑 400 tick，随机流状态与行为位和均分叉 —— 人格确实进了评分，不是只做可观测。

## 六、遗留与边界

1. 人格终身不变；没有"经历改变性格"的机制，只有记忆层在变。
2. 议事仍是全局一次，会议纪要不含"谁提了什么"；本轮没做社会关系与身份（按选择范围）。
3. 事件级记忆是"到达即成功"的近似，见上文口径说明。
4. 记忆衰减直接内联在 `updateNeeds` 已有的 O(cap) 循环里，避免又一次全人口遍历；未调用的独立衰减函数已清理。
5. 存档多一段：2400 人时 CTX 段约 67KB，仍在 64MB 载入上限内，且远小于世界段。

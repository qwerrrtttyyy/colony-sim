# Plugin Loader 统一底座设计（v0.0.1.alpha.6）

## 一、定位与边界

统一的是**脚本 / 内容加载器**，不是功能模块插件。底座不加载 `.so`、不定义原生模块 ABI、不碰模拟状态。

```
scripts/loaders.json        清单（声明 active / script / enabled / checkMs）
        │
        ▼
LoaderRegistry              统一底座：注册·发现·生命周期·配额·协商·可观测
        │  Loader 接口（name / kind / caps / quota / load）
        ├── lua      官方，进程内 Lua 5.4.6 沙箱（默认）
        ├── builtin  官方，零依赖 JS 子集解析（声明式，不执行）
        ├── node     官方可选，fork/exec Node（外部 121M）
        └── 任意第三方加载器（编译期注册，official=false）
                │
                ▼
        Tuning.cpp / LuaTuning.cpp 执行原语
                │  parseTuningText 白名单 + 硬范围 + 原子替换
                ▼
        applyTuning 回调（由应用层注入，唯一写入点）
```

**为什么不用 dlopen**：编译期注册 + 清单可以把崩溃隔离、符号版本、ABI 校验全部消掉；第三方加载器仍可自由扩展语言与格式，只是以源码形式编译进来，最贴合项目「零第三方依赖 / 小体积」的约束。

## 二、接口（`include/col/Loader.hpp`）

```cpp
struct Loader {
    std::string name, kind, defaultScript;
    LoaderCaps caps;      // abi / provides / needs / order
    LoaderQuota quota;    // 脚本/输出/内存/指令/超时上限
    std::function<bool(const std::string&, TuningParams&, std::string&)> load;
};
```

`load` 是纯函数式约定：**失败不得修改 `out`**。底座据此实现原子替换——先解析到候选，成功才调用 `apply_`，失败则上一版参数完好并记 `lastError`。

能力位 `Cap`：`FileRead` / `InProcess` / `Subprocess` / `ExternalBin` / `Sandboxed` / `Deterministic`。`provides` 声明自身能力，`needs` 声明依赖，底座在启用与重载时做协商。

## 三、清单（`scripts/loaders.json`）

```json
{ "abi": 1, "active": "lua", "script": "scripts/tuning.lua",
  "enabled": true, "checkMs": 1000 }
```

- `abi` 必须等于 `COLONY_LOADER_ABI`（当前 1），否则**拒绝整个清单**
- `active` 必须已注册、已启用、且能力协商通过
- `script` 只覆盖 active 加载器的路径；其它加载器保留各自 `defaultScript`
- `checkMs` 钳在 100~60000

清单是底座自有格式，用极小标量解析器读取，不引入 JSON 库；非法内容一律拒绝且不影响运行中的参数。

## 四、四项职责如何落实

| 职责 | 实现 |
| --- | --- |
| 生命周期与发现 | `registerLoader` / `names` / `find` / `setEnabled` / `unload`（安全卸载：禁用并清状态，保留实现可再启用）/ `checkMtime` 热重载 |
| 沙箱与配额 | 每个 Loader 声明 `quota`，执行原语自行落实；Lua 用指令 hook + allocator，Node 用超时 + 输出上限，builtin 用语法级拒绝 |
| 版本与依赖协商 | `abi` 双端硬校验；`needs` 与 `provides` 一致性检查；`ExternalBin` 检查 PATH；`caps.order` 决定发现/加载顺序；互斥能力（InProcess ⊕ Subprocess）拒绝 |
| 可观测与 API | `GET /api/plugins` 全量状态、`GET /api/hotreload` 兼容口径、`POST /api/reload`、`POST /api/plugins/reload?name=xxx`、`/api/config` 的 `pluginBase` 段、`stats`/`diagnostics` 的累计计数 |

失败退避：`failedStamp` 记录失败版本，同一版本坏脚本不反复占用执行配额；`SIGHUP` 与 API 显式请求可强制重试。

## 五、第三方加载器接入规范

1. 实现 `load(path, out, err)`：读 `path`，产出 `TuningParams` 候选；失败返回 `false` 且**不改 `out`**。
2. 复用 `parseTuningText(text, out, err)` 做参数校验（白名单 8 字段 + 硬范围 + 重复 key / 夹带语句拒绝），不要另写一套规则。
3. 填 `caps`：`abi = COLONY_LOADER_ABI`，按实际能力设 `provides` / `needs`，`order` 建议 ≥ 50 以排在官方之后。
4. 填 `quota`：脚本/输出/内存/指令/超时上限，声明即被 `/api/plugins` 展示与协商校验。
5. 编译期注册：`loaderRegistry().registerLoader(l, false, err)`，在 `registerOfficial()` 之后调用即可；`official=false` 会在状态里明确标记。
6. 在清单里把 `active` 改成自己的 `name`，或调用 `setScript` + `reload(name, ...)` 单独验证。

最小示例（一个 `key: value` 文本加载器）：

```cpp
Loader l;
l.name = "kv"; l.kind = "kv";
l.defaultScript = "scripts/tuning.kv";
l.caps.abi = COLONY_LOADER_ABI;
l.caps.provides = Cap::InProcess | Cap::Deterministic;
l.caps.needs = Cap::FileRead | Cap::InProcess;
l.caps.order = 50;
l.quota.maxScriptBytes = 4096;
l.load = [](const std::string& path, TuningParams& out, std::string& e) {
    // 读文件 → std::string text → parseTuningText(text, out, e)
};
std::string err;
loaderRegistry().registerLoader(l, false, err);
```

`tests/loader_test.cpp` 的「第三方加载器接入示例」段落就是这段的可运行版本，含注册、独立脚本、按名重载、切换为 active 与可观测校验。

## 六、迁移与兼容

- alpha.5 的三选一 `--script-engine lua|builtin|node` 收敛为清单里的 `active`；命令行 `--script` / `--script-engine` 仍作为覆盖保留，新增 `--manifest <path>`。
- `/api/hotreload` 口径不变（`engine` 现反映清单 active），新增字段只做加法。
- 默认参数逐项等于旧常量，确定性指纹不漂移；存档格式与 `colony/2` 帧协议不变。

## 七、后续可演进方向（本版不做）

- 清单支持每个加载器独立的脚本路径映射，替代 `defaultScript`
- 多加载器协同（按 `order` 依次合并参数）
- 清单签名/校验和，防止误改
- 若将来确需原生模块插件，另起「模块层」并单独定 C ABI 与进程隔离策略

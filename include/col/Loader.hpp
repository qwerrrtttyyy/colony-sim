#pragma once
// ============================================================
// Loader.hpp —— Plugin Loader 统一底座（脚本 / 内容加载器）
//
// 定位：统一「加载器」而不是「功能模块」。任何语言 / 格式的加载器都实现
// 同一个 Loader 接口，编译期注册进 LoaderRegistry，由清单声明启用哪一个。
// 不用 dlopen：官方与第三方加载器都是静态注册，避免 ABI/崩溃隔离问题。
//
// 底座负责四件事：
//   1) 生命周期与发现：注册、枚举、启用/禁用、mtime 热重载、安全卸载、失败回滚
//   2) 沙箱与配额：每个加载器声明 quota 与 capability，执行原语自行落实
//   3) 版本与依赖协商：ABI 版本 + 能力位 + 加载顺序，不兼容明确拒绝
//   4) 可观测与 API：状态、错误、计数、版本、手动 reload 全量导出
//
// 执行原语（Lua 沙箱 / JS 子集 / Node 子进程）留在 Tuning.cpp / LuaTuning.cpp，
// 本层只做注册与调度，不碰模拟状态；应用参数由 applyTuning 回调注入。
// ============================================================
#include <col/Tuning.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace col {

// ABI：加载器接口与清单格式的版本。不兼容时拒绝注册 / 拒绝清单。
inline constexpr uint32_t COLONY_LOADER_ABI = 1;
// 底座自身版本（与游戏版本号独立演进）
inline constexpr const char* COLONY_LOADER_BASE_VERSION = "1.1.0";
inline constexpr size_t MAX_LOADERS = 64;

// 能力位：声明加载器需要底座提供或自身具备的能力，用于依赖协商。
enum class Cap : uint32_t {
    None        = 0,
    FileRead    = 1u << 0,   // 需要读脚本文件
    InProcess   = 1u << 1,   // 进程内执行（VM / 解析器）
    Subprocess  = 1u << 2,   // 需要 fork/exec 外部运行时
    ExternalBin = 1u << 3,   // 依赖外部二进制（体积/部署代价）
    Sandboxed   = 1u << 4,   // 自带指令/内存或语法级配额
    Deterministic = 1u << 5, // 输出只由脚本内容决定
};
inline constexpr Cap operator|(Cap a, Cap b) {
    return static_cast<Cap>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
inline constexpr bool hasCap(Cap v, Cap c) {
    return (static_cast<uint32_t>(v) & static_cast<uint32_t>(c)) != 0;
}

// 每个加载器独立的配额声明（执行原语按此落实，底座只做校验与展示）。
struct LoaderQuota {
    uint64_t maxScriptBytes = MAX_SCRIPT_BYTES;
    uint64_t maxOutputBytes = MAX_SCRIPT_BYTES;
    uint64_t memoryLimitBytes = 0;      // 0 = 不适用
    uint64_t instructionLimit = 0;      // 0 = 不适用
    int timeoutMs = 0;                  // 0 = 不适用（进程内指令 hook 无需超时）
    [[nodiscard]] std::string json() const;
};

struct LoaderCaps {
    uint32_t abi = COLONY_LOADER_ABI;
    Cap provides = Cap::None;           // 自身具备 / 提供的能力
    Cap needs = Cap::None;           // 依赖底座或环境的能力
    int order = 0;                      // 加载顺序（小的先）
    [[nodiscard]] std::string json() const;
};

// 加载器接口：实现方只需给出元信息 + 一个纯函数式 load。
// load 必须满足「失败不改 out」，底座据此实现原子替换与回滚。
struct Loader {
    std::string name;
    std::string kind;                   // "lua" / "builtin" / "node" / 第三方自定义
    std::string defaultScript;          // 该加载器自己的默认脚本（清单可覆盖 active 的）
    std::string externalBin;            // ExternalBin 能力依赖的可执行文件名（如 "node"）
    LoaderCaps caps;
    LoaderQuota quota;
    std::function<bool(const std::string& path, TuningParams& out, std::string& err)> load;
};

// 清单：声明启用哪个加载器、脚本路径、是否启用。
struct LoaderManifest {
    uint32_t abi = 0;
    std::string active;
    std::string script;
    bool enabled = true;
    int checkMs = 1000;
    [[nodiscard]] std::string json() const;
};

// 运行时状态（每个加载器一条）
struct LoaderSlot {
    Loader loader;
    bool enabled = true;
    bool official = false;
    std::string script;          // 当前脚本路径（= defaultScript 或清单指定）
    uint64_t version = 0;        // 成功重载次数
    uint64_t reloads = 0, fails = 0;
    uint64_t mtimeMs = 0, lastReloadMs = 0, failedStamp = 0;
    std::string lastError;
    [[nodiscard]] std::string json() const;
};

class LoaderRegistry {
public:
    using ApplyFn = std::function<void(const TuningParams&)>;

    // ---------- 编译期注册 / 发现 ----------
    // 重复 name 或 ABI 不兼容返回 false；注册顺序不受调用顺序影响（按 caps.order）。
    bool registerLoader(Loader l, bool official, std::string& err);
    // 一次性注册三个官方加载器（lua / builtin / node）；可重复调用，幂等。
    static void registerOfficial(bool includeNode);
    [[nodiscard]] size_t count() const { return slots_.size(); }
    [[nodiscard]] const LoaderSlot* find(const std::string& name) const;
    [[nodiscard]] std::vector<std::string> names() const;
    bool setEnabled(const std::string& name, bool on, std::string& err);
    bool setScript(const std::string& name, const std::string& path, std::string& err);
    // 安全卸载：禁用并清空运行时状态，不移除已注册实现（编译期注册不可撤销）
    bool unload(const std::string& name, std::string& err);

    // ---------- 清单 / 版本与依赖协商 ----------
    // 读 JSON 风格清单，校验 abi、active 存在且已启用、能力位可被满足。
    bool applyManifest(const std::string& text, std::string& err);
    bool applyManifestFile(const std::string& path, std::string& err);
    [[nodiscard]] const LoaderManifest& manifest() const { return manifest_; }
    [[nodiscard]] const std::string& activeName() const { return active_; }

    // ---------- 生命周期 ----------
    void setApply(ApplyFn fn) { apply_ = std::move(fn); }
    // 重载指定加载器：先 load 到候选，成功才 apply_ 并更新计数；失败保留上一版。
    bool reload(const std::string& name, std::string& err, bool force = false);
    bool reloadActive(std::string& err, bool force = false);
    // mtime 检查：仅当 active 加载器脚本变更且非已失败的同一版本时触发。
    // 返回 true 表示发生了一次重载尝试（无论成败）。
    bool checkMtime(uint64_t nowMs);

    // ---------- 可观测 ----------
    [[nodiscard]] std::string json() const;      // 底座全量状态（/api/plugins）
    [[nodiscard]] std::string hotReloadJson() const;  // 兼容 /api/hotreload 口径
    [[nodiscard]] const TuningParams& current() const { return current_; }
    [[nodiscard]] uint64_t totalReloads() const;
    [[nodiscard]] uint64_t totalFails() const;
    [[nodiscard]] uint64_t tuningVersion() const;
    [[nodiscard]] uint64_t lastReloadMs() const;
    [[nodiscard]] uint64_t lastManualReloadMs() const { return lastManualReloadMs_; }
    void noteManualReload(uint64_t nowMs) { lastManualReloadMs_ = nowMs; }
    [[nodiscard]] uint64_t exceptions() const { return exceptions_; }

private:
    std::vector<LoaderSlot> slots_;
    LoaderManifest manifest_;
    std::string active_;
    std::string lastError_;
    uint64_t lastCheckMs_ = 0, lastManualReloadMs_ = 0;
    uint64_t exceptions_ = 0;   // 被底座捕获的加载器回调异常数（正常恒 0）
    TuningParams current_;      // 最后一次成功 apply 的参数（可观测用）
    ApplyFn apply_;
    LoaderSlot* slot(const std::string& name);
    bool dependenciesOk(const LoaderSlot& s, std::string& err) const;
};

// 进程级单例（服务端与测试各取同一个）
LoaderRegistry& loaderRegistry();

} // namespace col

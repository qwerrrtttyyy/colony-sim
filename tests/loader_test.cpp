// ============================================================
// loader_test.cpp —— Plugin Loader 统一底座回归
// 覆盖：编译期注册/发现、清单与版本协商、生命周期与回滚、
//       沙箱配额声明、依赖协商、可观测、第三方加载器接入示例。
// ============================================================
#include <col/Loader.hpp>
#include <cstdio>
#include <string>

using namespace col;

static int g_fail = 0;
#define CHECK(name, cond) do { \
    const bool ok_ = (cond); \
    std::printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); \
    if (!ok_) ++g_fail; \
} while (0)

static bool writeFile(const std::string& p, const std::string& s) {
    FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(s.data(), 1, s.size(), f) == s.size();
    std::fclose(f);
    return ok;
}

int main() {
    auto& r = loaderRegistry();
    std::string err;

    // ---------- 1) 编译期注册与发现 ----------
    LoaderRegistry::registerOfficial(true);
    CHECK("官方加载器注册三个", r.count() == 3);
    CHECK("发现列表完整", r.names() == std::vector<std::string>({"lua", "builtin", "node"}));
    CHECK("按 caps.order 排序", r.find("lua")->loader.caps.order < r.find("builtin")->loader.caps.order
          && r.find("builtin")->loader.caps.order < r.find("node")->loader.caps.order);
    CHECK("官方标记正确", r.find("lua")->official && r.find("node")->official);
    Loader dup;
    dup.name = "lua"; dup.kind = "dup"; dup.defaultScript = "x";
    dup.load = [](const std::string&, TuningParams&, std::string&) { return true; };
    CHECK("重复注册被拒", !r.registerLoader(dup, true, err)
          && err.find("duplicate") != std::string::npos);
    Loader badAbi;
    badAbi.name = "badabi"; badAbi.kind = "test"; badAbi.caps.abi = 999;
    badAbi.load = [](const std::string&, TuningParams&, std::string&) { return true; };
    CHECK("ABI 不匹配加载器可注册但不可启用", r.registerLoader(badAbi, false, err)
          && !r.setEnabled("badabi", true, err) && err.find("abi mismatch") != std::string::npos);
    (void)r.unload("badabi", err);   // 清理，避免影响后续枚举断言

    // ---------- 2) 沙箱与配额声明 ----------
    const LoaderSlot* lua = r.find("lua");
    CHECK("Lua 声明进程内沙箱", hasCap(lua->loader.caps.provides, Cap::Sandboxed)
          && hasCap(lua->loader.caps.provides, Cap::InProcess));
    CHECK("Lua 配额为 4MiB / 20 万指令", lua->loader.quota.memoryLimitBytes == 4ull * 1024 * 1024
          && lua->loader.quota.instructionLimit == 200000);
    CHECK("Node 声明外部二进制与超时", hasCap(r.find("node")->loader.caps.needs, Cap::ExternalBin)
          && r.find("node")->loader.quota.timeoutMs == 1500);
    CHECK("builtin 不声明执行配额", r.find("builtin")->loader.quota.instructionLimit == 0);

    // ---------- 3) 清单与版本/依赖协商 ----------
    CHECK("清单 ABI 不匹配被拒", !r.applyManifest("{\"abi\":99,\"active\":\"lua\",\"script\":\"x\"}", err)
          && err.find("abi mismatch") != std::string::npos);
    CHECK("清单未知 active 被拒", !r.applyManifest("{\"abi\":1,\"active\":\"ghost\",\"script\":\"x\"}", err)
          && err.find("not registered") != std::string::npos);
    CHECK("清单缺 active 被拒", !r.applyManifest("{\"abi\":1,\"script\":\"x\"}", err));
    CHECK("清单合法生效", r.applyManifest(
        "{\"abi\":1,\"active\":\"lua\",\"script\":\"scripts/tuning.lua\",\"enabled\":true,\"checkMs\":1000}", err));
    CHECK("active 与清单一致", r.activeName() == "lua" && r.manifest().script == "scripts/tuning.lua");
    CHECK("清单覆盖 active 的脚本路径", r.find("lua")->script == "scripts/tuning.lua");
    CHECK("非活跃加载器保留自己的脚本", r.find("builtin")->script == "scripts/tuning.js");

    // ---------- 4) 生命周期：成功重载 / apply 回调 / 原子替换 ----------
    int applied = 0;
    TuningParams last;
    r.setApply([&](const TuningParams& p) { ++applied; last = p; });
    CHECK("首次重载成功", r.reloadActive(err, true));
    CHECK("apply 回调被调用一次", applied == 1);
    CHECK("apply 参数等于默认脚本", last.aiEvalInterval == 0.45f && last.pathBudgetPerTick == 6000);
    CHECK("当前参数已缓存", r.current().aiEvalInterval == 0.45f);
    CHECK("计数与版本正确", r.tuningVersion() == 1 && r.totalReloads() >= 1 && r.totalFails() == 0);
    CHECK("无变更不重复执行", r.reloadActive(err, false) && applied == 1);
    CHECK("强制重载再次执行", r.reloadActive(err, true) && applied == 2);

    // ---------- 5) 热重载 / 失败回滚 / 退避 ----------
    const std::string p = "/data/workspace/loader_test.lua";
    CHECK("写动态脚本", writeFile(p, "tuning = { aiEvalInterval = 0.8, logCapacity = 20 }\n"));
    CHECK("设置脚本路径", r.setScript("lua", p, err));
    CHECK("清单指向新脚本", r.applyManifest(
        "{\"abi\":1,\"active\":\"lua\",\"script\":\"" + p + "\",\"enabled\":true,\"checkMs\":100}", err));
    const int appliedBefore = applied;
    CHECK("动态参数热生效", r.reloadActive(err, true) && applied == appliedBefore + 1
          && last.aiEvalInterval == 0.8f && last.logCapacity == 20);
    const TuningParams good = r.current();
    CHECK("写坏脚本", writeFile(p, "tuning = { pathBudgetPerTick = 99999999 }\n"));
    const uint64_t failsBefore = r.totalFails();
    CHECK("坏脚本被拒且计数", !r.reloadActive(err, true) && r.totalFails() == failsBefore + 1
          && err.find("out of range") != std::string::npos);
    CHECK("失败后参数不变（回滚）", applied == appliedBefore + 1 && r.current().json() == good.json());
    CHECK("失败退避：同版本不重试", !r.checkMtime(0));

    // ---------- 6) 启用/禁用与卸载 ----------
    CHECK("禁用加载器", r.setEnabled("builtin", false, err) && !r.find("builtin")->enabled);
    CHECK("禁用后重载被拒", !r.reload("builtin", err, true) && err.find("disabled") != std::string::npos);
    CHECK("重新启用", r.setEnabled("builtin", true, err) && r.find("builtin")->enabled);
    CHECK("卸载清空状态但保留实现", r.unload("builtin", err)
          && r.find("builtin") != nullptr && r.find("builtin")->version == 0
          && !r.find("builtin")->enabled);
    (void)r.setEnabled("builtin", true, err);

    // ---------- 7) 第三方加载器接入示例（编译期注册，非官方） ----------
    Loader third;
    third.name = "kv"; third.kind = "kv";
    third.defaultScript = "/data/workspace/loader_third.kv";
    third.caps.abi = COLONY_LOADER_ABI;
    third.caps.provides = Cap::InProcess | Cap::Deterministic;
    third.caps.needs = Cap::FileRead | Cap::InProcess;
    third.caps.order = 50;
    third.quota.maxScriptBytes = 4096;
    third.load = [](const std::string& path, TuningParams& out, std::string& e) {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) { e = "cannot open kv"; return false; }
        char buf[4096] = {};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        return parseTuningText(std::string(buf, n), out, e);
    };
    CHECK("第三方加载器可静态注册", r.registerLoader(third, false, err));
    CHECK("第三方标记为非官方", !r.find("kv")->official);
    CHECK("第三方带自己的默认脚本", r.find("kv")->script == third.defaultScript);
    CHECK("第三方可用自己的脚本", writeFile(third.defaultScript, "aiEvalInterval: 0.7,\nlogCapacity: 18,\n")
          && r.reload("kv", err, true) && last.aiEvalInterval == 0.7f);
    CHECK("第三方清单可切换为 active", r.applyManifest(
        "{\"abi\":1,\"active\":\"kv\",\"script\":\"" + third.defaultScript
        + "\",\"enabled\":true,\"checkMs\":1000}", err) && r.activeName() == "kv");
    CHECK("第三方 active 重载成功", r.reloadActive(err, true));

    // ---------- 8) 可观测与 API ----------
    const std::string all = r.json();
    CHECK("状态 JSON 含底座版本/ABI", all.find("\"baseVersion\"") != std::string::npos
          && all.find("\"abi\":1") != std::string::npos);
    CHECK("状态 JSON 含清单/active/loaders", all.find("\"manifest\"") != std::string::npos
          && all.find("\"active\"") != std::string::npos && all.find("\"loaders\"") != std::string::npos);
    CHECK("状态 JSON 含第三方加载器", all.find("\"name\":\"kv\"") != std::string::npos);
    CHECK("状态 JSON 含配额与计数", all.find("\"quota\"") != std::string::npos
          && all.find("\"fails\"") != std::string::npos && all.find("\"lastError\"") != std::string::npos);
    const std::string hot = r.hotReloadJson();
    CHECK("热更新兼容口径含 params", hot.find("\"params\"") != std::string::npos
          && hot.find("aiEvalInterval") != std::string::npos);
    CHECK("累计计数可观测", r.totalReloads() >= 6 && r.totalFails() >= 1);

    std::printf("\n%s（失败 %d 项）\n", g_fail ? "存在失败" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}

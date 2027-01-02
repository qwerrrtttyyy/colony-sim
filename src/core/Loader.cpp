// ============================================================
// Loader.cpp —— Plugin Loader 统一底座实现
// ============================================================
#include <col/Loader.hpp>
#include <col/LuaTuning.hpp>
#include <algorithm>
#include <chrono>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace col {
namespace {

uint64_t nowMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string jesc(const std::string& s) {
    std::string o = "\"";
    for (const char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b;
                } else o += c;
        }
    }
    return o + "\"";
}

// 错误信息可能来自 Lua 编译错误（含源码片段），先裁剪再转义，
// 避免长错误把固定缓冲截断成非法 JSON。
std::string clampErr(const std::string& s) {
    constexpr size_t LIMIT = 256;
    return jesc(s.size() > LIMIT ? s.substr(0, LIMIT) + "..." : s);
}

// 极简 JSON 标量读取：只认 "key": value，值允许字符串 / 数字 / true / false。
// 不做完整 JSON 解析，清单是底座自有格式，非法内容一律拒绝。
bool scalarString(const std::string& t, const char* key, std::string& out) {
    const std::string pat = std::string("\"") + key + "\"";
    const size_t k = t.find(pat);
    if (k == std::string::npos) return false;
    size_t p = k + pat.size();
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) ++p;
    if (p >= t.size() || t[p] != ':') return false;   // 冒号必须紧跟 key
    ++p;
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) ++p;
    if (p >= t.size() || t[p] != '"') return false;
    ++p;
    const size_t e = t.find('"', p);
    if (e == std::string::npos) return false;
    out = t.substr(p, e - p);
    return true;
}
bool scalarInt(const std::string& t, const char* key, int64_t& out) {
    const std::string pat = std::string("\"") + key + "\"";
    const size_t k = t.find(pat);
    if (k == std::string::npos) return false;
    size_t p = k + pat.size();
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) ++p;
    if (p >= t.size() || t[p] != ':') return false;
    ++p;
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t')) ++p;
    char* end = nullptr;
    const long long v = std::strtoll(t.c_str() + p, &end, 10);
    if (end == t.c_str() + p) return false;
    out = static_cast<int64_t>(v);
    return true;
}
bool scalarBool(const std::string& t, const char* key, bool& out) {
    const std::string pat = std::string("\"") + key + "\"";
    const size_t k = t.find(pat);
    if (k == std::string::npos) return false;
    size_t p = k + pat.size();
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) ++p;
    if (p >= t.size() || t[p] != ':') return false;
    p = t.find_first_not_of(" \t\n\r", p + 1);
    if (p == std::string::npos) return false;
    if (t.compare(p, 4, "true") == 0) { out = true; return true; }
    if (t.compare(p, 5, "false") == 0) { out = false; return true; }
    return false;
}

bool externalBinaryAvailable(const std::string& name) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::string ps = path;
    size_t pos = 0;
    while (pos <= ps.size()) {
        const size_t e = ps.find(':', pos);
        std::string dir = ps.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (dir.empty()) dir = ".";
        const std::string full = dir + "/" + name;
        if (::access(full.c_str(), X_OK) == 0) return true;
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    return false;
}

} // namespace

std::string LoaderQuota::json() const {
    char b[320];
    std::snprintf(b, sizeof(b),
        "{\"maxScriptBytes\":%llu,\"maxOutputBytes\":%llu,\"memoryLimitBytes\":%llu,"
        "\"instructionLimit\":%llu,\"timeoutMs\":%d}",
        static_cast<unsigned long long>(maxScriptBytes),
        static_cast<unsigned long long>(maxOutputBytes),
        static_cast<unsigned long long>(memoryLimitBytes),
        static_cast<unsigned long long>(instructionLimit), timeoutMs);
    return b;
}
std::string LoaderCaps::json() const {
    char b[192];
    std::snprintf(b, sizeof(b), "{\"abi\":%u,\"provides\":%u,\"requires\":%u,\"order\":%d}",
                  abi, static_cast<unsigned>(provides), static_cast<unsigned>(needs), order);
    return b;
}
std::string LoaderManifest::json() const {
    // 动态拼接：script 上限 512 字节，固定缓冲会被截断成非法 JSON
    return "{\"abi\":" + std::to_string(abi)
        + ",\"active\":" + jesc(active)
        + ",\"script\":" + jesc(script)
        + ",\"enabled\":" + std::string(enabled ? "true" : "false")
        + ",\"checkMs\":" + std::to_string(checkMs) + "}";
}
std::string LoaderSlot::json() const {
    return "{\"name\":" + jesc(loader.name)
        + ",\"kind\":" + jesc(loader.kind)
        + ",\"official\":" + std::string(official ? "true" : "false")
        + ",\"enabled\":" + std::string(enabled ? "true" : "false")
        + ",\"abiOk\":" + std::string(loader.caps.abi == COLONY_LOADER_ABI ? "true" : "false")
        + ",\"script\":" + jesc(script)
        + ",\"caps\":" + loader.caps.json()
        + ",\"quota\":" + loader.quota.json()
        + ",\"version\":" + std::to_string(version)
        + ",\"reloads\":" + std::to_string(reloads)
        + ",\"fails\":" + std::to_string(fails)
        + ",\"mtimeMs\":" + std::to_string(mtimeMs)
        + ",\"lastReloadMs\":" + std::to_string(lastReloadMs)
        + ",\"lastError\":" + clampErr(lastError) + "}";
}

LoaderRegistry& loaderRegistry() { static LoaderRegistry r; return r; }

LoaderSlot* LoaderRegistry::slot(const std::string& name) {
    for (auto& s : slots_) if (s.loader.name == name) return &s;
    return nullptr;
}
const LoaderSlot* LoaderRegistry::find(const std::string& name) const {
    for (const auto& s : slots_) if (s.loader.name == name) return &s;
    return nullptr;
}
std::vector<std::string> LoaderRegistry::names() const {
    std::vector<std::string> v;
    for (const auto& s : slots_) v.push_back(s.loader.name);
    return v;
}

bool LoaderRegistry::dependenciesOk(const LoaderSlot& s, std::string& err) const {
    const LoaderCaps& c = s.loader.caps;
    if (c.abi != COLONY_LOADER_ABI) {
        err = "abi mismatch: " + s.loader.name; return false;
    }
    // 进程内与子进程互斥；要求的能力必须被自身提供或由底座固有能力满足
    if (hasCap(c.needs, Cap::InProcess) && hasCap(c.needs, Cap::Subprocess)) {
        err = "conflicting requires: " + s.loader.name; return false;
    }
    if (hasCap(c.needs, Cap::ExternalBin)) {
        const std::string bin = s.loader.externalBin.empty() ? "node" : s.loader.externalBin;
        if (!externalBinaryAvailable(bin)) {
            err = "external binary unavailable: " + bin; return false;
        }
    }
    if (hasCap(c.needs, Cap::Subprocess) && !hasCap(c.provides, Cap::Subprocess)) {
        err = "subprocess capability not provided: " + s.loader.name; return false;
    }
    if (hasCap(c.needs, Cap::Sandboxed) && !hasCap(c.provides, Cap::Sandboxed)) {
        err = "sandbox capability not provided: " + s.loader.name; return false;
    }
    return true;
}

bool LoaderRegistry::registerLoader(Loader l, bool official, std::string& err) {
    if (l.name.empty() || l.kind.empty() || !l.load) { err = "incomplete loader"; return false; }
    if (l.name.size() > 32 || l.kind.size() > 32) { err = "name/kind too long"; return false; }
    if (slot(l.name)) { err = "duplicate loader: " + l.name; return false; }
    if (slots_.size() >= MAX_LOADERS) { err = "too many loaders"; return false; }
    LoaderSlot s;
    s.loader = std::move(l); s.official = official;
    s.script = s.loader.defaultScript;
    // 禁用外部依赖缺失的加载器不阻断注册，只在 reload / 清单选择时明确拒绝
    if (hasCap(s.loader.caps.needs, Cap::ExternalBin))
        s.enabled = externalBinaryAvailable(s.loader.externalBin.empty() ? "node" : s.loader.externalBin);
    slots_.push_back(std::move(s));
    // 按 caps.order 稳定排序，保证发现顺序与加载顺序不依赖注册调用顺序
    std::stable_sort(slots_.begin(), slots_.end(), [](const LoaderSlot& a, const LoaderSlot& b) {
        return a.loader.caps.order < b.loader.caps.order;
    });
    err.clear();
    return true;
}

void LoaderRegistry::registerOfficial(bool includeNode) {
    auto& r = loaderRegistry();
    std::string err;
    // 官方 1：内嵌 Lua 进程内沙箱（默认）
    if (!r.find("lua")) {
        Loader l;
        l.name = "lua"; l.kind = "lua"; l.defaultScript = "scripts/tuning.lua";
        l.caps.abi = COLONY_LOADER_ABI;
        l.caps.provides = Cap::InProcess | Cap::Sandboxed | Cap::Deterministic;
        l.caps.needs = Cap::FileRead | Cap::InProcess | Cap::Sandboxed;
        l.caps.order = 10;
        l.quota.maxScriptBytes = MAX_SCRIPT_BYTES;
        l.quota.memoryLimitBytes = 4ull * 1024 * 1024;
        l.quota.instructionLimit = 200000;
        const LoaderQuota q = l.quota;
        l.load = [q](const std::string& p, TuningParams& o, std::string& e) {
            return runLuaTuning(p, o, e, q.memoryLimitBytes, q.instructionLimit);
        };
        (void)r.registerLoader(std::move(l), true, err);
    }
    // 官方 2：零依赖 JS 子集解析（声明式，不执行脚本）
    if (!r.find("builtin")) {
        Loader l;
        l.name = "builtin"; l.kind = "builtin"; l.defaultScript = "scripts/tuning.js";
        l.caps.abi = COLONY_LOADER_ABI;
        l.caps.provides = Cap::InProcess | Cap::Deterministic;
        l.caps.needs = Cap::FileRead | Cap::InProcess;
        l.caps.order = 20;
        l.quota.maxScriptBytes = MAX_SCRIPT_BYTES;
        l.load = [](const std::string& p, TuningParams& o, std::string& e) {
            return loadTuningFile(p, o, e);
        };
        (void)r.registerLoader(std::move(l), true, err);
    }
    // 官方 3：外部 Node（可选；121M，默认清单不启用）
    if (includeNode && !r.find("node")) {
        Loader l;
        l.name = "node"; l.kind = "node"; l.defaultScript = "scripts/tuning.js";
        l.externalBin = "node";
        l.caps.abi = COLONY_LOADER_ABI;
        l.caps.provides = Cap::Subprocess | Cap::Sandboxed | Cap::Deterministic;
        l.caps.needs = Cap::FileRead | Cap::Subprocess | Cap::ExternalBin | Cap::Sandboxed;
        l.caps.order = 30;
        l.quota.maxScriptBytes = MAX_SCRIPT_BYTES;
        l.quota.maxOutputBytes = MAX_SCRIPT_BYTES;
        l.quota.timeoutMs = 1500;
        const LoaderQuota q = l.quota;
        l.load = [q](const std::string& p, TuningParams& o, std::string& e) {
            return runNodeTuning(p, o, e, q.timeoutMs, q.maxOutputBytes);
        };
        (void)r.registerLoader(std::move(l), true, err);
    }
}

bool LoaderRegistry::setEnabled(const std::string& name, bool on, std::string& err) {
    LoaderSlot* s = slot(name);
    if (!s) { err = "unknown loader: " + name; return false; }
    if (on) {
        if (!dependenciesOk(*s, err)) return false;
        s->enabled = true;
    } else {
        s->enabled = false;
        // 禁用 active 会让热更新静默失效：留痕便于 /api/plugins 定位
        if (active_ == name) {
            active_.clear();
            lastError_ = "active loader disabled: " + name;
        }
    }
    err.clear();
    return true;
}

bool LoaderRegistry::setScript(const std::string& name, const std::string& path, std::string& err) {
    LoaderSlot* s = slot(name);
    if (!s) { err = "unknown loader: " + name; return false; }
    if (path.empty() || path.size() > 512) { err = "invalid script path"; return false; }
    s->script = path;
    err.clear();
    return true;
}

bool LoaderRegistry::unload(const std::string& name, std::string& err) {
    LoaderSlot* s = slot(name);
    if (!s) { err = "unknown loader: " + name; return false; }
    // 编译期注册不可撤销：只做安全卸载（禁用 + 清状态），实现保留可再次启用
    s->enabled = false;
    s->version = 0; s->reloads = 0; s->fails = 0;
    s->mtimeMs = 0; s->lastReloadMs = 0; s->failedStamp = 0;
    s->lastError.clear();
    if (active_ == name) {
        active_.clear();
        lastError_ = "active loader unloaded: " + name;
    }
    err.clear();
    return true;
}

bool LoaderRegistry::applyManifest(const std::string& text, std::string& err) {
    if (text.size() > MAX_SCRIPT_BYTES) { err = "manifest too large"; return false; }
    LoaderManifest m;
    int64_t abi = 0, check = 0;
    if (!scalarInt(text, "abi", abi)) { err = "manifest missing abi"; return false; }
    if (abi != static_cast<int64_t>(COLONY_LOADER_ABI)) {
        err = "manifest abi mismatch"; return false;   // 版本协商硬门槛
    }
    if (!scalarString(text, "active", m.active) || m.active.empty()) {
        err = "manifest missing active"; return false;
    }
    if (!scalarString(text, "script", m.script) || m.script.empty()) {
        err = "manifest missing script"; return false;
    }
    if (m.script.size() > 512) { err = "script path too long"; return false; }
    (void)scalarBool(text, "enabled", m.enabled);
    if (scalarInt(text, "checkMs", check)) m.checkMs = static_cast<int>(std::clamp<int64_t>(check, 100, 60000));
    m.abi = static_cast<uint32_t>(abi);

    // 依赖协商：active 必须已注册、已启用、且能力可满足
    const LoaderSlot* s = find(m.active);
    if (!s) { err = "active loader not registered: " + m.active; return false; }
    if (!dependenciesOk(*s, err)) return false;
    if (m.enabled && !s->enabled) { err = "active loader disabled: " + m.active; return false; }

    manifest_ = std::move(m);
    active_ = manifest_.enabled ? manifest_.active : std::string();
    if (!active_.empty()) {
        LoaderSlot* a = slot(active_);
        if (a) a->script = manifest_.script;   // 清单只覆盖 active 的路径
    }
    lastError_.clear();
    err.clear();
    return true;
}

bool LoaderRegistry::applyManifestFile(const std::string& path, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open manifest"; return false; }
    std::string text; char buf[4096]; size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        if (text.size() + n > MAX_SCRIPT_BYTES) { std::fclose(f); err = "manifest too large"; return false; }
        text.append(buf, n);
    }
    std::fclose(f);
    return applyManifest(text, err);
}

bool LoaderRegistry::reload(const std::string& name, std::string& err, bool force) {
    LoaderSlot* s = slot(name);
    if (!s) { err = "unknown loader: " + name; return false; }
    if (!s->enabled) { err = "loader disabled: " + name; return false; }
    if (!dependenciesOk(*s, err)) { ++s->fails; s->lastError = err; return false; }
    const std::string path = s->script.empty() ? manifest_.script : s->script;
    const uint64_t stamp = scriptMtimeMs(path);
    if (!force && stamp && stamp == s->mtimeMs && s->version > 0) {
        err.clear(); return true;    // 无变更：不重复执行
    }
    ++s->reloads;
    s->mtimeMs = stamp;
    s->lastReloadMs = nowMs();
    auto fail = [&](const std::string& e) {
        ++s->fails; s->lastError = e; s->failedStamp = stamp;
        lastError_ = e; err = e;
        return false;               // 候选未写入，上一版完好
    };
    // 配额由底座落实一部分：脚本大小预检，避免执行原语面对超限文件
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0
        && static_cast<uint64_t>(st.st_size) > s->loader.quota.maxScriptBytes) {
        return fail("script exceeds loader quota");
    }
    TuningParams cand;
    // 哨兵：第三方 load 若「返回 true 却没写 out」，不得把默认值当成功结果写入
    cand.aiEvalInterval = std::numeric_limits<float>::quiet_NaN();
    std::string e;
    bool ok = false;
    try {
        ok = s->loader.load(path, cand, e);
    } catch (...) {           // 加载器回调是编译期注册的 C++ 代码，异常必须收敛在底座内
        ++exceptions_;
        return fail("loader threw exception");
    }
    if (!ok) return fail(e.empty() ? "loader failed" : e);
    // 统一复核：无论加载器是否走 parseTuningText，候选都必须通过同一套白名单/范围/语义
    if (!validateTuningParams(cand, e)) return fail(e);
    try {
        if (apply_) apply_(cand);   // 唯一的原子替换点，由应用层注入
    } catch (...) {
        ++exceptions_;
        return fail("apply callback threw exception");
    }
    current_ = cand;
    ++s->version;
    s->lastError.clear(); s->failedStamp = 0;
    lastError_.clear(); err.clear();
    return true;
}

bool LoaderRegistry::reloadActive(std::string& err, bool force) {
    if (active_.empty()) { err = "no active loader"; return false; }
    return reload(active_, err, force);
}

bool LoaderRegistry::checkMtime(uint64_t nowMs) {
    if (active_.empty()) return false;
    if (nowMs - lastCheckMs_ < static_cast<uint64_t>(manifest_.checkMs)) return false;
    lastCheckMs_ = nowMs;
    LoaderSlot* s = slot(active_);
    if (!s || !s->enabled) {
        if (lastError_.empty()) lastError_ = "active loader not available";
        return false;
    }
    const uint64_t stamp = scriptMtimeMs(s->script.empty() ? manifest_.script : s->script);
    // 失败退避：同一版本坏脚本不反复占用执行配额
    if (!stamp || (stamp == s->mtimeMs && s->version > 0) || stamp == s->failedStamp) return false;
    std::string err;
    try { (void)reload(active_, err, false); }
    catch (...) { ++exceptions_; lastError_ = "mtime check threw exception"; }
    return true;
}

std::string LoaderRegistry::json() const {
    std::string o = "{\"baseVersion\":" + jesc(COLONY_LOADER_BASE_VERSION)
        + ",\"abi\":" + std::to_string(COLONY_LOADER_ABI)
        + ",\"manifest\":" + manifest_.json()
        + ",\"active\":" + jesc(active_)
        + ",\"lastError\":" + clampErr(lastError_)
        + ",\"exceptions\":" + std::to_string(exceptions_)
        + ",\"lastManualReloadMs\":" + std::to_string(lastManualReloadMs_)
        + ",\"loaders\":[";
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (i) o += ',';
        o += slots_[i].json();
    }
    o += "]}";
    return o;
}

std::string LoaderRegistry::hotReloadJson() const {
    const LoaderSlot* s = active_.empty() ? nullptr : find(active_);
    std::string o = "{\"engine\":" + jesc(active_.empty() ? "none" : active_)
        + ",\"path\":" + jesc(manifest_.script)
        + ",\"version\":" + std::to_string(s ? s->version : 0)
        + ",\"reloads\":" + std::to_string(s ? s->reloads : 0)
        + ",\"fails\":" + std::to_string(s ? s->fails : 0)
        + ",\"lastError\":" + jesc(s ? s->lastError : lastError_)
        + ",\"mtimeMs\":" + std::to_string(s ? s->mtimeMs : 0)
        + ",\"params\":" + current_.json();
    return o + "}";
}

uint64_t LoaderRegistry::totalReloads() const {
    uint64_t n = 0; for (const auto& s : slots_) n += s.reloads; return n;
}
uint64_t LoaderRegistry::totalFails() const {
    uint64_t n = 0; for (const auto& s : slots_) n += s.fails; return n;
}
uint64_t LoaderRegistry::tuningVersion() const {
    const LoaderSlot* s = active_.empty() ? nullptr : find(active_);
    return s ? s->version : 0;
}
uint64_t LoaderRegistry::lastReloadMs() const {
    const LoaderSlot* s = active_.empty() ? nullptr : find(active_);
    return s ? s->lastReloadMs : 0;
}

} // namespace col

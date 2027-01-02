// ============================================================
// server.cpp —— 前后端结构的 C++ 后端服务（零第三方依赖）
//
// 双通道：
//   WebSocket /ws —— 主路径：单连接双向，服务端 30Hz 主动推增量帧，
//                     客户端上行命令，无需轮询握手开销。
//   HTTP  /api/* —— 兼容/回退路径：轮询帧、健康检查、管理员、静态托管。
//
// 职责：
//   - 服务端自走时钟（App::advance），客户端帧率不参与模拟
//   - 会话隔离（SessionRegistry）与命令限流
//   - 静态握手（全图地形/小地图）+ 增量帧
//   - 托管浏览器静态文件，一个端口即可完整游玩
//
// 仅依赖 POSIX socket（Linux / macOS）；Windows 需换用 Winsock。
// ============================================================
#include "NetworkFrontend.hpp"
#include "ws.hpp"
#include <col/App.hpp>
#include <col/Frontend.hpp>
#include <col/FrameDelta.hpp>
#include <col/capi.h>
#include <col/Version.hpp>
#include <col/Tuning.hpp>
#include <col/LuaTuning.hpp>
#include <col/Loader.hpp>
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <chrono>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // 部分 bionic 老版本未定义
#endif
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace col;

namespace {

volatile sig_atomic_t g_running = 1;
volatile sig_atomic_t g_reload = 0;    // SIGHUP：请求重载热更新脚本
void onSig(int) { g_running = 0; }
void onHup(int) { g_reload = 1; }

// 内部计时一律用 steady_clock：system_clock 被 NTP / 手动改表回拨时，
// 会话过期、限流窗口、推帧网格都不会卡死或出现负的 uptime。
// 对外绝对时间仍由 App 侧 frame.serverTimeMs 提供，互不影响。
uint64_t wallMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Request {
    std::string method, path, query, body, rawHead;
    std::string adminToken;
};
struct Response {
    int code = 200;
    std::string type = "application/json; charset=utf-8";
    std::string body = "{}";
};

// 轻量 JSON 数值提取：只解析 body 里的 "key":number，避免引入 JSON 库
double jsonNum(const std::string& s, const char* key, double def = 0) {
    const std::string pat = std::string("\"") + key + "\"";
    const size_t p = s.find(pat);
    if (p == std::string::npos) return def;
    size_t q = s.find(':', p + pat.size());
    if (q == std::string::npos) return def;
    ++q;
    while (q < s.size() && (s[q] == ' ' || s[q] == '\t')) ++q;
    char* end = nullptr;
    const double v = std::strtod(s.c_str() + q, &end);
    return end == s.c_str() + q ? def : v;
}
// JSON 数值 → int / uint64：先挡 NaN/Inf/越界再转换。
// static_cast<int>(double) 对超出 int 范围的值是未定义行为，而 WS/HTTP 的
// 数值字段完全来自客户端；validateCommand 只能在转换之后检查，来不及兜底。
int jsonInt(const std::string& s, const char* key, int def = 0) {
    const double v = jsonNum(s, key, static_cast<double>(def));
    if (!std::isfinite(v) || v < -100000.0 || v > 100000.0) return def;
    return static_cast<int>(v);
}
uint64_t jsonUint(const std::string& s, const char* key) {
    const double v = jsonNum(s, key, 0);
    if (!std::isfinite(v) || v < 0.0 || v > 1.8e19) return 0;
    return static_cast<uint64_t>(v);
}
// double → float 越界转换属未定义行为（UBSan: float-cast-overflow）。
// 客户端可任意构造 1e300，必须在转换前挡住，而不是依赖下游 isfinite 兜底。
float jsonFloat(const std::string& s, const char* key, float def = 0.f) {
    if (s.find(std::string("\"") + key + "\"") == std::string::npos) return def;  // 字段缺失
    const double v = jsonNum(s, key, static_cast<double>(def));
    // 非法值返回 NaN（float 合法值，转换无 UB），由 validateCommand 统一拒绝；
    // 不能回落成 def，否则 1e30 会被静默当成 0 变成合法命令。
    if (!std::isfinite(v) || v < -1e6 || v > 1e6)
        return std::numeric_limits<float>::quiet_NaN();
    return static_cast<float>(v);
}
// 路径/查询串的整数：strtol 有定义行为，越界统一当无效 id
int pathInt(const char* p) {
    char* end = nullptr;
    const long v = std::strtol(p, &end, 10);
    if (v < -100000 || v > 100000) return -1;
    return static_cast<int>(v);
}
std::string qval(const std::string& q, const char* key) {
    const std::string pat = std::string(key) + "=";
    size_t p = q.find(pat);
    if (p == std::string::npos) return "";
    p += pat.size();
    const size_t e = q.find('&', p);
    return q.substr(p, e == std::string::npos ? std::string::npos : e - p);
}
// 在 JSON 对象开头插入 "type":"xxx",（复用 handshakeToJson / frameToDeltaJson 的输出）
std::string tagJson(const std::string& json, const char* type) {
    if (json.size() < 2 || json.front() != '{') return json;
    return std::string("{\"type\":\"") + type + "\"," + json.substr(1);
}

// 降频字段周期：按推帧率换算成固定 Hz（meta 8 / dots 5 / log 2 / stats 1）
struct FieldPeriods { int meta = 4, dots = 6, log = 15, stats = 30; };
static FieldPeriods periodsFor(int fps) {
    FieldPeriods p;
    p.meta = std::max(1, (fps + 4) / 8);
    p.dots = std::max(1, (fps + 2) / 5);
    p.log  = std::max(1, (fps + 1) / 2);
    p.stats = fps;   // 统计通道约 1Hz（历史采样本身 0.5Hz）
    return p;
}

// ---------- 开放 API 的 JSON 构造 ----------
std::string jesc(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += static_cast<char>(c);
        }
    }
    return o + "\"";
}
template <class T> void kv(std::string& o, const char* k, T v, bool first = false) {
    if (!first) o += ',';
    o += jesc(k); o += ':';
    if constexpr (std::is_same_v<T, bool>) o += v ? "true" : "false";
    else o += std::to_string(v);
}
void kvs(std::string& o, const char* k, const std::string& v, bool first = false) {
    if (!first) o += ',';
    o += jesc(k); o += ':'; o += jesc(v);
}

// 单个居民详情
std::string agentJson(const Sim& sim, int id) {
    if (id < 0 || id >= sim.ag.cap) return "null";
    std::string o = "{";
    kv(o, "id", id, true);
    kv(o, "alive", sim.ag.alive[id] != 0);
    kv(o, "x", sim.ag.x[id]); kv(o, "y", sim.ag.y[id]);
    kv(o, "age", sim.ageOf(id));
    kv(o, "ageDays", sim.ageOf(id) / DAY_LEN);
    kv(o, "elder", sim.isElder(id));
    kv(o, "lifeSpanDays", sim.lifeSpanOf(id) / DAY_LEN);
    kv(o, "model", sim.ag.look[id] % 8);
    kv(o, "beh", static_cast<int>(sim.ag.beh[id]));
    kvs(o, "behName", behName(static_cast<Beh>(sim.ag.beh[id])));
    kv(o, "hunger", sim.ag.hunger[id]); kv(o, "thirst", sim.ag.thirst[id]);
    kv(o, "fatigue", sim.ag.fatigue[id]); kv(o, "health", sim.ag.health[id]);
    kv(o, "happiness", sim.ag.happiness[id]);
    kv(o, "hut", sim.ag.hut[id]);
    kv(o, "colony", sim.colonyOf(id));
    kvs(o, "name", sim.agentName(id));
    kvs(o, "nameStyle", nameStyleName(sim.nameStyle()));
    kv(o, "parentA", sim.parentOf(id, 0));
    kv(o, "parentB", sim.parentOf(id, 1));
    kv(o, "isLeader", sim.isLeader(id));
    kv(o, "isSteward", sim.isSteward(id));
    kv(o, "vision", sim.visionRadius(id));
    kv(o, "sharedVision", sim.sharedVision(id));
    const AgentContext& c = sim.agentContext(id);
    o += ",\"context\":{\"traits\":{";
    const char* traitKeys[4] = {"caution", "sociability", "attachment", "industry"};
    for (int k = 0; k < 4; ++k) {
        if (k) o += ',';
        o += "\"" + std::string(traitKeys[k]) + "\":" + std::to_string(sim.contextTrait(id, k));
    }
    o += "},\"lastBeh\":" + std::to_string(c.lastBeh)
       + ",\"lastBehName\":" + std::string("\"") + behName(static_cast<Beh>(c.lastBeh)) + "\""
       + ",\"successStreak\":" + std::to_string(c.successStreak)
       + ",\"failStreak\":" + std::to_string(c.failStreak)
       + ",\"goalAvoid\":" + std::to_string(c.goalAvoid)
       + ",\"known\":" + std::to_string(c.known)
       + ",\"outcome\":" + std::to_string(c.outcome)
       + ",\"experience\":" + std::to_string(c.experience) + "}";
    return o + "}";
}

// 已开放的 HTTP 接口清单（自描述，供 /api/openapi.json）
std::string openApiJson() {
    static const char* eps[] = {
        "/api/health", "/api/version", "/api/config", "/api/commands", "/api/openapi.json",
        "/api/state", "/api/stats", "/api/diagnostics", "/api/decree", "/api/log",
        "/api/agents", "/api/agents/{id}", "/api/history", "/api/snapshot",
        "/api/terrain", "/api/colonies", "/api/colonies/{id}", "/api/climate",
        "/api/plan", "/api/names", "/api/regime", "/api/hotreload", "/api/reload", "/api/plugins", "/api/plugins/reload",
        "/api/join", "/api/handshake", "/api/frame", "/api/command", "/api/admin"
    };
    std::string o = "{\"service\":\"colony-sim\",\"protocol\":\"colony/2\",";
    o += "\"version\":" + jesc(COLONY_VERSION) + ",\"endpoints\":[";
    for (size_t i = 0; i < sizeof(eps) / sizeof(eps[0]); ++i) {
        if (i) o += ',';
        o += jesc(eps[i]);
    }
    o += "],\"websocket\":\"/ws\",\"notes\":\"GET 只读；POST /api/command 与 /api/admin 为写操作\"}";
    return o;
}

struct Client {
    int fd = -1;
    uint64_t sid = 0;
    uint64_t since = 0;             // 上次已推帧序号
    bool ready = false;             // 101 握手完成
    std::string inBuf;              // 未完成解析的字节
    std::string fragBuf;            // 分片消息累积
    uint8_t fragOp = 0;
    bool fragActive = false;        // 是否存在未完成的分片消息
    std::string outBuf;             // 未完成发送的 WS 帧字节（保持帧边界完整）
    size_t outOff = 0;              // 已发送偏移，避免每次 erase(0,n) 的 O(n²) 拷贝
    uint64_t lastResyncMs = 0;
};

class Server {
public:
    bool start(int port, const AppOptions& opt, const std::string& webRoot,
               const std::string& adminToken, int fps = 30, bool allowLan = false,
               const std::string& manifestPath = "scripts/loaders.json",
               const std::string& scriptOverride = "", const std::string& engineOverride = "") {
        webRoot_ = webRoot;
        adminToken_ = adminToken;
        // 上限 120Hz：移动端 100fps 目标需要推帧节奏跟得上渲染节拍
        // （100Hz→10ms / 120Hz→8ms，poll 5ms 超时足以保证时钟精度）
        const int clamped = std::clamp(fps, 1, 120);
        frameIntervalMs_ = std::max(1, 1000 / clamped);
        periods_ = periodsFor(clamped);
        // 无 admin token = 本地/单用户模式（Termux 默认）：开放管理员命令；
        // 设置了 token = 多用户/公网模式：WS 侧只放行观赛型白名单。
        openAdmin_ = adminToken_.empty();
        AppOptions o = opt;
        o.frontend = "net";
        o.networkMode = true;
        o.headless = true;
        if (!app_.init(o)) {
            std::fprintf(stderr, "核心初始化失败%s%s\n",
                         o.loadPath.empty() ? "" : "（载入存档失败: ",
                         o.loadPath.empty() ? "" : (o.loadPath + "）").c_str());
            return false;
        }
        net_ = dynamic_cast<NetworkFrontend*>(app_.frontend.get());
        if (!net_) { std::fprintf(stderr, "net 前端未注册\n"); return false; }
        net_->setSessions(&sessions_);

        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
        int on = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(port));
        // 无 token 的本地单用户模式默认只听回环，避免同网段任意设备取得管理员权限；
        // 需要局域网访问时显式给 --allow-lan（建议同时配 --admin-token）。
        addr.sin_addr.s_addr = htonl((adminToken_.empty() && !allowLan)
                                     ? INADDR_LOOPBACK : INADDR_ANY);
        bindAddr_ = (addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK))
                    ? "127.0.0.1 (仅本机)" : "0.0.0.0 (所有接口)";
        if (::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            std::perror("bind"); return false;
        }
        // 统一底座：注册官方加载器 → 注入 apply 回调 → 读清单 → 首次加载。
        // 失败不阻断启动（沿用内置默认参数，计数与错误留痕）。
        auto& reg = loaderRegistry();
        LoaderRegistry::registerOfficial(true);
        reg.setApply([this](const TuningParams& p) { applyTuning(p); });
        std::string merr;
        if (!reg.applyManifestFile(manifestPath, merr)) {
            std::fprintf(stderr, "loader manifest: %s\n", merr.c_str());
        }
        // 命令行覆盖：--script / --script-engine 仍兼容 alpha.4/5 用法
        if (!engineOverride.empty()) {
            std::string e;
            if (!reg.setEnabled(engineOverride, true, e))
                std::fprintf(stderr, "loader engine override: %s\n", e.c_str());
            else {
                LoaderManifest m = reg.manifest(); m.active = engineOverride;
                const LoaderSlot* ov = reg.find(engineOverride);
                const std::string sp = !scriptOverride.empty() ? scriptOverride
                    : (ov && !ov->loader.defaultScript.empty() ? ov->loader.defaultScript : m.script);
                std::string txt = "{\"abi\":1,\"active\":" + jesc(engineOverride)
                    + ",\"script\":" + jesc(sp)
                    + ",\"enabled\":true,\"checkMs\":" + std::to_string(m.checkMs) + "}";
                if (!reg.applyManifest(txt, e)) std::fprintf(stderr, "loader override: %s\n", e.c_str());
            }
        } else if (!scriptOverride.empty()) {
            LoaderManifest m = reg.manifest();
            std::string e;
            std::string txt = "{\"abi\":1,\"active\":" + jesc(m.active)
                + ",\"script\":" + jesc(scriptOverride) + ",\"enabled\":true,\"checkMs\":"
                + std::to_string(m.checkMs) + "}";
            if (!reg.applyManifest(txt, e)) std::fprintf(stderr, "loader script override: %s\n", e.c_str());
        }
        (void)reg.reloadActive(merr, true);
        if (::listen(fd_, 64) < 0) { std::perror("listen"); return false; }
        setNonBlocking(fd_);   // accept 不阻塞：一轮可把积压连接接完
        port_ = port;
        return true;
    }

    void run() {
        std::printf("殖民地模拟 %s 后端已启动: http://127.0.0.1:%d  (WebSocket /ws, 会话上限 %d, 帧 %dHz, 差分传输)\n"
                    "  监听 %s · %s\n",
                    COLONY_VERSION, port_, MAX_SESSIONS, 1000 / frameIntervalMs_,
                    bindAddr_.c_str(),
                    openAdmin_ ? "本地单用户模式（管理员命令无需 token）" : "多用户模式(管理员需 token)");
        std::fflush(stdout);
        auto last = std::chrono::steady_clock::now();
        // 推帧走绝对时间网格：原先 lastFrameMs_ = 实际触发时刻会把每轮循环
        // 的 ~2ms 开销累积进周期，100Hz 配置实测只有 ~83Hz。
        uint64_t nextFrameMs = wallMs() + static_cast<uint64_t>(frameIntervalMs_);
        while (g_running) {
          try {
            // 监听 fd + 所有 WS 连接；超时按「距下一帧」动态收敛，
            // 上限 5ms 保证命令/连接事件不被帧节拍饿死。
            const uint64_t beforeMs = wallMs();
            int waitMs = (nextFrameMs > beforeMs)
                ? static_cast<int>(std::min<uint64_t>(5, nextFrameMs - beforeMs)) : 0;
            if (waitMs < 0) waitMs = 0;
            std::vector<pollfd> pfds;
            pfds.push_back(pollfd{fd_, POLLIN, 0});
            for (const auto& c : clients_) pfds.push_back(pollfd{c.fd, POLLIN, 0});
            const int pr = ::poll(pfds.data(), pfds.size(), waitMs);
            if (pr < 0 && errno != EINTR) {
                // 监听 fd 异常时不空转烧 CPU，也不静默继续用坏掉的 pfds
                std::perror("poll"); g_running = 0; break;
            }
            if (pfds[0].revents & (POLLERR | POLLNVAL)) { g_running = 0; break; }
            if (pfds[0].revents & POLLIN) acceptAll();
            for (size_t i = 1; i < pfds.size(); ++i)
                if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                    if (pfds[i].revents & POLLIN) readClient(pfds[i].fd);
                    if (pfds[i].revents & (POLLHUP | POLLERR)) closeClient(pfds[i].fd);
                }

            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.1f, std::chrono::duration<float>(now - last).count());
            last = now;
            const uint64_t ms = wallMs();
            net_->setNowMs(ms);
            app_.poll();          // 消费各会话上行命令（App::apply 唯一执行点）
            app_.advance(dt);     // 服务端时钟自走，与客户端帧率无关
            if (ms >= nextFrameMs) {
                ++seq_; pushFrames(ms);
                nextFrameMs += static_cast<uint64_t>(frameIntervalMs_);
                // 落后超过 4 帧时重新对齐，不做补偿式连推（避免 CPU 雪崩）
                if (ms > nextFrameMs + static_cast<uint64_t>(frameIntervalMs_) * 4)
                    nextFrameMs = ms + static_cast<uint64_t>(frameIntervalMs_);
            }
            if (ms - lastExpire_ >= 5000) { sessions_.expire(ms); lastExpire_ = ms; dropStaleClients(ms); }
            // 统一底座：SIGHUP 强制重载；否则由 registry 按清单周期查 mtime
            if (g_reload) { g_reload = 0; (void)loaderRegistry().reloadActive(merr_, true); }
            else (void)loaderRegistry().checkMtime(ms);
            flushAll();   // 续发上一轮 EAGAIN 残留的字节
            consecutiveCatch_ = 0;   // 正常走完一轮即清零
          } catch (...) {
            // 单轮异常（含第三方加载器回调 / 帧构造 / 内存分配）不再终止进程。
            // 连续异常说明状态已不可信，累计到阈值才收敛退出，避免无限刷屏。
            ++loopExceptions_;
            if (++consecutiveCatch_ >= 8) {
                std::fprintf(stderr, "loop exception storm, stopping\n");
                g_running = 0; break;
            }
            nextFrameMs = wallMs() + static_cast<uint64_t>(frameIntervalMs_);
          }
        }
    }

    void stop() {
        for (auto& c : clients_) if (c.fd >= 0) ::close(c.fd);
        clients_.clear();
        if (fd_ >= 0) ::close(fd_);
        app_.shutdown();
    }

private:
    App app_;
    SessionRegistry sessions_;
    NetworkFrontend* net_ = nullptr;
    int fd_ = -1, port_ = 0;
    uint64_t seq_ = 0;
    uint64_t lastFrameMs_ = 0, lastExpire_ = 0, startMs_ = wallMs();
    std::string webRoot_, adminToken_, bindAddr_;
    std::vector<Client> clients_;
    int frameIntervalMs_ = 33;      // 推帧间隔（--fps 可调，Termux 默认 15）
    FieldPeriods periods_;
    bool openAdmin_ = false;
    uint64_t lastAdminMs_ = 0, lastColonyMs_ = 0;
    // 只读 API 的轻量令牌桶：防止刷接口拖慢模拟时钟，阈值远高于正常前端用量
    uint64_t apiWindowMs_ = 0;
    int apiTokens_ = 240;
    uint64_t wsRejected_ = 0;       // 被协议校验拒绝的 WS 连接数（可观测性）
    uint64_t loopExceptions_ = 0;   // 主循环捕获并恢复的异常数（正常恒 0）
    int consecutiveCatch_ = 0;
    // ---------- 热更新：统一加载器底座 ----------
    int apiTokensPerSec_ = 240, wsOutLimit_ = 512 * 1024;
    std::string merr_;                 // run() 里 SIGHUP 重载的错误暂存
    void applyTuning(const TuningParams& p) {
        app_.sim.tuning = p;
        app_.sim.pf.budgetPerTick = p.pathBudgetPerTick;
        app_.sim.pf.queueLimit = p.pathQueueLimit;
        apiTokensPerSec_ = p.apiTokensPerSec;
        wsOutLimit_ = p.wsOutQueueLimit;
    }
    bool apiRateOk(uint64_t ms) {
        if (ms - apiWindowMs_ >= 1000) { apiWindowMs_ = ms; apiTokens_ = apiTokensPerSec_; }
        if (apiTokens_ <= 0) return false;
        --apiTokens_;
        return true;
    }

    static void sendAll(int fd, const std::string& s) {
        size_t off = 0;
        while (off < s.size()) {
            const ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n > 0) { off += static_cast<size_t>(n); continue; }
            if (n < 0 && (errno == EINTR)) continue;
            break;   // EAGAIN / EPIPE：交给上层按丢弃处理
        }
    }
    static void setNonBlocking(int fd) {
        const int fl = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }

    // ---------- 连接建立 ----------
    void acceptAll() {
        // 每轮限量接入：连接风暴时分摊到后续 poll 周期，模拟时钟不被 accept 饿死。
        for (int k = 0; k < 8 && g_running; ++k) {
            const int c = ::accept(fd_, nullptr, nullptr);
            if (c < 0) return;   // EAGAIN / EWOULDBLOCK：本轮已无待接连接
            handleAccepted(c);
        }
    }
    void handleAccepted(int c) {
        timeval tv{0, 25000};  // 25ms 单次收包上限：慢连接不再独占 120ms×16
        ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        std::string raw;
        char buf[8192];
        size_t headerEnd = std::string::npos;
        size_t needBody = 0;
        for (int tries = 0; tries < 8; ++tries) {
            const ssize_t n = ::recv(c, buf, sizeof(buf), 0);
            if (n <= 0) break;
            raw.append(buf, static_cast<size_t>(n));
            if (raw.size() > MAX_HTTP_RAW) {   // 累积收包硬上限，防慢速膨胀
                Response big; big.code = 413; big.body = "{\"error\":\"payload too large\"}";
                sendResponse(c, big); ::close(c); return;
            }
            if (headerEnd == std::string::npos) {
                headerEnd = raw.find("\r\n\r\n");
                if (headerEnd != std::string::npos) {
                    headerEnd += 4;
                    // 只在头部区域查、且字段名大小写不敏感：旧实现会漏掉
                    // "Content-length" 之类写法导致 POST body 被截断，还可能被
                    // body 内文本里的 "content-length:" 骗到。
                    const std::string low = colony_ws::lowerAscii(raw.substr(0, headerEnd));
                    const size_t cl = low.find("content-length:");
                    if (cl != std::string::npos)
                        needBody = std::strtoul(raw.c_str() + cl + 15, nullptr, 10);
                }
            }
            if (needBody > MAX_HTTP_BODY) break;   // 尽早交给 413，不必再等收包
            if (headerEnd != std::string::npos && raw.size() >= headerEnd + needBody) break;
        }
        if (headerEnd == std::string::npos) { ::close(c); return; }
        if (needBody > MAX_HTTP_BODY) {
            // 排空已声明的请求体再回 413：直接 close 时接收缓冲仍有未读字节，
            // 内核会发 RST，客户端看到 write ECONNRESET 而非干净的 413。
            // 丢弃式读取不进 raw，内存不随 body 增长；带次数上限防慢速拖死。
            const size_t have = raw.size() > headerEnd ? raw.size() - headerEnd : 0;
            // 客户端多发时 have 可能 > needBody：无符号减法会下溢成天文数字，
            // 让丢弃循环空转到次数上限。这里显式夹到 0。
            size_t left = have < needBody ? needBody - have : 0;
            constexpr size_t DRAIN_LIMIT = 256ull * 8192;   // 2 MiB 总排空预算
            char sink[8192];
            size_t drained = 0;
            for (int k = 0; k < 256 && left > 0 && drained < DRAIN_LIMIT; ++k) {
                const size_t want = std::min<size_t>({left, sizeof(sink), DRAIN_LIMIT - drained});
                const ssize_t n = ::recv(c, sink, want, 0);
                if (n <= 0) break;
                left -= static_cast<size_t>(n); drained += static_cast<size_t>(n);
            }
            Response big; big.code = 413; big.body = "{\"error\":\"body too large\"}";
            sendResponse(c, big); ::close(c); return;
        }
        const std::string head = raw.substr(0, headerEnd);
        const std::string body = raw.substr(headerEnd, std::min(needBody, raw.size() - headerEnd));
        const Request req = parse(head, body);

        if (req.path == "/ws" && colony_ws::isUpgrade(head)) {
            const std::string resp = colony_ws::upgradeResponse(head);
            if (resp.empty()) { ::close(c); return; }
            sendAll(c, resp);
            setNonBlocking(c);
            Client cl;
            cl.fd = c; cl.ready = true;
            // WS 连接即会话：自动 join 并推送 hello + 静态握手
            Session* s = sessions_.create(wallMs());
            if (!s) {
                sendAll(c, colony_ws::encode(colony_ws::Text, "{\"type\":\"error\",\"code\":\"session_limit\"}"));
                ::close(c); return;
            }
            s->viewport.camX = app_.sim.world.camp.x;
            s->viewport.camY = app_.sim.world.camp.y;
            s->viewport.zoom = 2;
            s->viewport.hx = 24; s->viewport.hy = 24;
            s->clampViewport();
            cl.sid = s->id;
            clients_.push_back(cl);
            sendAll(c, colony_ws::encode(colony_ws::Text,
                "{\"type\":\"hello\",\"sid\":" + std::to_string(s->id)
                + ",\"seq\":" + std::to_string(seq_)
                + ",\"tick\":" + std::to_string(app_.tickCount())
                + ",\"terrainRevision\":" + std::to_string(app_.terrainRevision()) + "}"));
            s->terrainRevision = app_.terrainRevision();
            sendAll(c, colony_ws::encode(colony_ws::Text,
                tagJson(handshakeToJson(app_.sim, app_.terrainRevision()), "handshake")));
            return;
        }
        if (req.method == "OPTIONS" || req.path == "/ws") {
            Response r;
            if (req.method == "OPTIONS") r.code = 204;
            else { r.code = 400; r.body = "{\"error\":\"expected websocket upgrade\"}"; }
            sendResponse(c, r);
            ::close(c);
            return;
        }
        sendResponse(c, route(req));
        ::close(c);
    }

    static Request parse(const std::string& head, const std::string& body) {
        Request r;
        r.body = body;
        r.rawHead = head;
        const size_t eol = head.find("\r\n");
        const std::string line = eol == std::string::npos ? head : head.substr(0, eol);
        size_t p = 0;
        auto word = [&](std::string& out) {
            const size_t q = line.find(' ', p);
            out = q == std::string::npos ? line.substr(p) : line.substr(p, q - p);
            p = q == std::string::npos ? line.size() : q + 1;
        };
        word(r.method); word(r.path);
        const size_t q = r.path.find('?');
        if (q != std::string::npos) { r.query = r.path.substr(q + 1); r.path.resize(q); }
        r.adminToken = colony_ws::headerValue(head, "X-Admin-Token");
        return r;
    }

    void sendResponse(int c, const Response& r) {
        const char* reason = "Bad Request";
        switch (r.code) {
            case 200: reason = "OK"; break;
            case 204: reason = "No Content"; break;
            case 400: reason = "Bad Request"; break;
            case 403: reason = "Forbidden"; break;
            case 404: reason = "Not Found"; break;
            case 405: reason = "Method Not Allowed"; break;
            case 413: reason = "Payload Too Large"; break;
            case 429: reason = "Too Many Requests"; break;
            case 500: reason = "Internal Server Error"; break;
            case 503: reason = "Service Unavailable"; break;
            default: break;
        }
        std::string h = "HTTP/1.1 " + std::to_string(r.code) + " " + reason + "\r\n";
        h += "Content-Type: " + r.type + "\r\n";
        h += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
        h += "Access-Control-Allow-Origin: *\r\n";
        h += "Access-Control-Allow-Headers: Content-Type, X-Admin-Token\r\n";
        h += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
        h += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
        // 单次 send 不保证写完：大响应（/api/snapshot、/api/agents、静态 js）
        // 被截断会让前端偶发 JSON 解析失败。走循环发送 + MSG_NOSIGNAL。
        sendAll(c, h);
        if (!r.body.empty()) sendAll(c, r.body);
    }

    // ---------- WebSocket 读 ----------
    Client* findClient(int fd) {
        for (auto& c : clients_) if (c.fd == fd) return &c;
        return nullptr;
    }
    void closeClient(int fd) {
        for (auto it = clients_.begin(); it != clients_.end(); ++it)
            if (it->fd == fd) { ::close(fd); clients_.erase(it); return; }
    }
    void readClient(int fd) {
        Client* c = findClient(fd);
        if (!c) return;
        char buf[16384];
        for (int guard = 0; guard < 32; ++guard) {
            const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                if (n == 0) closeClient(fd);
                return;
            }
            c->inBuf.append(buf, static_cast<size_t>(n));
            if (c->inBuf.size() > MAX_WS_MESSAGE * 2) { ++wsRejected_; closeClient(fd); return; }
            size_t off = 0;
            int rc = 0;
            while (true) {
                colony_ws::Message m;
                size_t used = 0;
                rc = colony_ws::parse(c->inBuf, m, used, off, false);
                if (rc != 1) break;
                off += used;
                if (!onWsMessage(c, m)) { ++wsRejected_; closeClient(fd); return; }
                c = findClient(fd);            // 回调可能已关闭连接
                if (!c) return;
            }
            if (off) c->inBuf.erase(0, off);   // 一次 recv 只擦一次
            if (rc < 0) { ++wsRejected_; closeClient(fd); return; }
        }
    }

    bool onWsMessage(Client* c, const colony_ws::Message& m) {
        switch (m.opcode) {
            case colony_ws::Ping:
                sendAll(c->fd, colony_ws::encode(colony_ws::Pong, m.payload));
                return true;
            case colony_ws::Pong:  return true;
            case colony_ws::Close: return false;
            case colony_ws::Binary: return true;   // 命令一律走文本帧
            case colony_ws::Text:
            case colony_ws::Continuation:
                break;
            default: return true;
        }
        // 分片状态机：控制帧允许夹在分片中（RFC 6455 §5.4），但不改分片状态。
        // 拒绝「无起始帧的 continuation」与「分片未结束又开新数据帧」，
        // 否则残留 fragBuf 会与下一条消息串接，或制造无界的消息拼接。
        if (m.opcode == colony_ws::Continuation && !c->fragActive) return false;
        if (m.opcode != colony_ws::Continuation && c->fragActive) return false;
        if (!m.fin) {
            if (m.opcode != colony_ws::Continuation) {
                c->fragOp = m.opcode; c->fragBuf.clear(); c->fragActive = true;
            }
            c->fragBuf += m.payload;
            if (c->fragBuf.size() > MAX_WS_MESSAGE) return false;
            return true;
        }
        std::string payload = m.payload;
        if (m.opcode == colony_ws::Continuation) {
            const uint8_t fragOp = c->fragOp;
            payload = c->fragBuf + payload;
            c->fragBuf.clear();
            c->fragOp = 0; c->fragActive = false;   // 结束即复位，避免状态残留
            if (fragOp != colony_ws::Text) return true;
        }
        if (payload.size() > MAX_WS_MESSAGE) return false;
        handleWsCommand(c, payload);
        return true;
    }

    void wsSend(Client* c, const std::string& json) {
        // WebSocket 是流式协议：帧头+payload 绝不能只发一半。
        // 用每连接有界发送队列保存未发完的字节，下一轮 POLL 周期续发；
        // 队列超上限说明客户端太慢，直接断开（前端 2 秒自动重连，好过静默假死）。
        const std::string frame = colony_ws::encode(colony_ws::Text, json);
        if (c->outBuf.size() - c->outOff + frame.size() > static_cast<size_t>(wsOutLimit_)) { closeClient(c->fd); return; }
        if (c->outOff > 0 && c->outOff == c->outBuf.size()) { c->outBuf.clear(); c->outOff = 0; }
        else if (c->outOff > 64 * 1024) { c->outBuf.erase(0, c->outOff); c->outOff = 0; }
        c->outBuf += frame;
        flushClient(c->fd);
    }
    void flushClient(int fd) {
        Client* c = findClient(fd);
        if (!c || c->outOff >= c->outBuf.size()) {
            if (c) { c->outBuf.clear(); c->outOff = 0; }
            return;
        }
        size_t budget = 256 * 1024;   // 单次循环上限，避免饿死模拟时钟
        while (c->outOff < c->outBuf.size() && budget > 0) {
            const size_t rest = c->outBuf.size() - c->outOff;
            const size_t chunk = std::min(budget, rest);
            const ssize_t n = ::send(fd, c->outBuf.data() + c->outOff, chunk, MSG_NOSIGNAL);
            if (n > 0) { c->outOff += static_cast<size_t>(n); budget -= static_cast<size_t>(n); continue; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            closeClient(fd); return;
        }
    }
    void flushAll() {
        std::vector<int> fds;
        for (const auto& c : clients_) fds.push_back(c.fd);
        for (int fd : fds) flushClient(fd);
    }

    void handleWsCommand(Client* c, const std::string& payload) {
        const uint64_t ms = wallMs();
        Session* s = sessions_.get(c->sid, ms);
        if (!s) { wsSend(c, "{\"type\":\"error\",\"code\":\"bad_session\"}"); return; }
        // resync 是差分流的恢复信号，不占用常规命令额度（丢帧时往往正在高频操作），
        // 但用独立的 1 秒冷却防止被当作关键帧放大器。
        const double tp = jsonNum(payload, "type", 0);
        if (jsonNum(payload, "resync", 0) == 1) {
            if (ms - s->lastResyncMs < 1000) {
                wsSend(c, "{\"type\":\"error\",\"code\":\"resync_cooldown\"}"); return;
            }
            s->lastResyncMs = ms;
            if (s->delta) s->delta->reset();
            c->since = 0;
            wsSend(c, "{\"type\":\"resync_ack\"}");
            return;
        }
        if (tp == 0 && payload.find("\"type\":\"ping\"") != std::string::npos) {
            wsSend(c, "{\"type\":\"pong\"}"); return;
        }
        if (!s->rateOk(ms)) { wsSend(c, "{\"type\":\"error\",\"code\":\"rate_limit\"}"); return; }
        Command cmd;
        cmd.type = static_cast<Cmd>(jsonInt(payload, "type", 0));
        cmd.a = jsonFloat(payload, "a");
        cmd.b = jsonFloat(payload, "b");
        cmd.i = jsonInt(payload, "i", 0);
        cmd.j = jsonInt(payload, "j", 0);
        cmd.k = jsonInt(payload, "k", 0);
        if (!validateCommand(cmd, openAdmin_)) {
            wsSend(c, "{\"type\":\"error\",\"code\":\"invalid_command\"}"); return;
        }
        // 本地单用户模式（无 token）放行管理员命令；多用户模式须走 /api/admin + token
        net_->enqueue(c->sid, cmd, openAdmin_);
    }

    // ---------- 服务端主动推帧 ----------
    void pushFrames(uint64_t ms) {
        // fd 快照：wsSend 可能因背压关闭连接，不能持有容器引用/迭代器
        std::vector<int> fds;
        for (const auto& c : clients_) fds.push_back(c.fd);
        for (int fd : fds) {
            Client* c = findClient(fd);
            if (!c || !c->ready) continue;
            Session* s = sessions_.get(c->sid, ms);   // 顺带 touch lastSeenMs
            if (!s) { closeClient(fd); continue; }
            if (s->terrainRevision != app_.terrainRevision()) {
                s->terrainRevision = app_.terrainRevision();
                c->since = 0;
                wsSend(c, "{\"type\":\"rehandshake\",\"terrainRevision\":"
                       + std::to_string(app_.terrainRevision()) + "}");
                c = findClient(fd);
                if (!c) continue;
                wsSend(c, tagJson(handshakeToJson(app_.sim, app_.terrainRevision()), "handshake"));
                c = findClient(fd);
                if (!c) continue;
            }
            // 新连接 / 重握手后的首帧强制全量，避免前端合成出空 meta 骨架
            const bool first = (c->since == 0);
            // 周期由 --fps 换算，保证 meta≈8Hz / dots≈5Hz / log≈2Hz
            DeltaFlags fl;
            fl.meta = first || (seq_ % periods_.meta == 0);
            fl.dots = first || (seq_ % periods_.dots == 0);
            fl.log  = first || (seq_ % periods_.log == 0);
            fl.stats = first || (seq_ % periods_.stats == 0);
            Frame f = app_.makeFrame(*s, seq_);
            if (!s->delta) s->delta = std::make_shared<DeltaFrameState>();
            if (first) s->delta->reset();
            const DeltaPacket pkt = computeDelta(f, *s->delta);
            wsSend(c, tagJson(frameToDeltaJson(f, fl, &pkt), "frame"));
            c = findClient(fd);
            if (!c) continue;
            c->since = seq_;
            s->lastSeq = seq_;
        }
    }
    void dropStaleClients(uint64_t ms) {
        std::vector<int> fds;
        for (const auto& c : clients_) fds.push_back(c.fd);
        for (int fd : fds) {
            Client* c = findClient(fd);
            if (c && !sessions_.get(c->sid, ms)) closeClient(fd);
        }
    }

    // ---------- HTTP 兼容路径 ----------
    Response route(const Request& req) {
        Response res;
        if (req.method == "OPTIONS") { res.code = 204; res.body.clear(); return res; }
        const uint64_t ms = wallMs();
        const std::string& path = req.path;

        // ---------- 开放 API（只读查询面） ----------
        if (path.rfind("/api/", 0) == 0 && !apiRateOk(ms)) {
            res.code = 429; res.body = "{\"error\":\"api rate limit\"}"; return res;
        }
        if (path == "/api/openapi.json") {
            res.body = openApiJson(); return res;
        }
        if (path == "/api/version") {
            res.body = "{\"version\":" + jesc(COLONY_VERSION)
                + ",\"protocol\":\"colony/2\",\"frameVersion\":"
                + std::to_string(FRAME_PROTOCOL_VERSION) + ",\"service\":\"colony_server\"}";
            return res;
        }
        if (path == "/api/config") {
            char b[1024];
            std::snprintf(b, sizeof(b),
                "{\"world\":{\"w\":%d,\"h\":%d},\"tile\":{\"w\":%d,\"h\":%d,\"elevPx\":%d},"
                "\"agents\":{\"max\":%d,\"capDefault\":%d},\"tick\":{\"dt\":%.5f,\"dayLen\":%.1f},"
                "\"history\":{\"sampleTicks\":%d,\"capacity\":%d},"
                "\"council\":{\"cooldown\":%.1f,\"decreeDuration\":%.1f,\"minParticipants\":%d,"
                "\"elderVoteWeight\":%d,\"voteQuorum\":%.2f,\"historyCapacity\":%d,"
                "\"boostMul\":%.2f,\"searchBonus\":%d},"
                "\"vision\":{\"base\":%d,\"min\":%d,\"max\":%d,\"shareBonus\":%d,"
                "\"shareDuration\":%.1f},"
                "\"context\":{\"knownDecay\":%.1f,\"outcomeDecay\":%.1f,\"goalAvoid\":%.1f,"
                "\"traitEffect\":%.2f,\"memoryEffect\":%.2f,\"recordSize\":%zu},"
                "\"limits\":{\"viewportHalf\":%d,\"ticksPerCommand\":%d,\"wsMessage\":%zu}}",
                WORLD_W, WORLD_H, TILE_W, TILE_H, ELEV_PX,
                MAX_AGENTS, AGENT_CAP_DEFAULT, SIM_DT, DAY_LEN,
                HISTORY_SAMPLE_TICKS, HISTORY_CAPACITY,
                COUNCIL_COOLDOWN, DECREE_DURATION, COUNCIL_MIN_PARTICIPANTS,
                COUNCIL_ELDER_VOTE_WEIGHT, COUNCIL_VOTE_QUORUM, COUNCIL_HISTORY_CAPACITY,
                DECREE_BOOST_MUL, DECREE_SEARCH_BONUS,
                VISION_BASE, VISION_MIN, VISION_MAX, VISION_SHARE_BONUS,
                COUNCIL_SHARE_DURATION,
                CTX_KNOWN_DECAY, CTX_OUTCOME_DECAY, CTX_GOAL_AVOID,
                CTX_TRAIT_EFFECT, CTX_MEMORY_EFFECT, AGCTX_REC,
                MAX_VIEWPORT_HALF, MAX_TICKS_PER_COMMAND, MAX_WS_MESSAGE);
            std::string cfg(b);
            cfg.pop_back();   // 去掉结尾 '}'，追加政体与名称常量
            cfg += std::string(",\"government\":{\"defaultRegime\":0,\"regimes\":[\"世袭首领制\",\"据点选举制\"]")
                 + ",\"planDuration\":" + std::to_string(PLAN_DURATION)
                 + ",\"electionInterval\":" + std::to_string(ELECTION_INTERVAL)
                 + ",\"historyCapacity\":" + std::to_string(GOV_HISTORY_CAPACITY)
                 + "},\"names\":{\"defaultStyle\":0,\"styles\":[\"中文姓名\",\"西式名+代号\"]"
                 + ",\"recordSize\":" + std::to_string(AGID_REC) + "}}";
            cfg.pop_back();   // 去掉根闭合，追加当前热更新参数
            cfg += ",\"tuning\":" + app_.sim.tuning.json()
                + ",\"pluginBase\":" + loaderRegistry().json() + "}";
            res.body = cfg; return res;
        }
        if (path == "/api/commands") {
            std::string o = "{\"count\":" + std::to_string(static_cast<int>(Cmd::COUNT))
                + ",\"commands\":[";
            for (int i = 0; i < static_cast<int>(Cmd::COUNT); ++i) {
                if (i) o += ',';
                o += "{\"id\":" + std::to_string(i) + ",\"name\":"
                   + jesc(cmdName(static_cast<Cmd>(i))) + ",\"networkAllowed\":"
                   + (networkCommandAllowed(static_cast<Cmd>(i)) ? "true" : "false") + "}";
            }
            res.body = o + "]}"; return res;
        }
        if (path == "/api/state") {
            const Sim& s = app_.sim;
            std::string o = "{";
            kv(o, "day", s.day, true);
            kv(o, "time", s.time); kv(o, "dayFrac", s.dayFrac());
            kvs(o, "clock", s.clockStr());
            kvs(o, "dateLabel", "第 " + std::to_string(s.day) + " 天 · " + s.clockStr());
            kv(o, "elapsedDays", s.time / DAY_LEN);
            kv(o, "paused", s.paused); kv(o, "speed", s.speedMul);
            kv(o, "pop", s.stats.pop); kv(o, "elders", s.stats.elders);
            kv(o, "births", s.stats.births); kv(o, "deaths", s.stats.deaths);
            kv(o, "deathsHunger", s.stats.deathsHunger);
            kv(o, "deathsThirst", s.stats.deathsThirst);
            kv(o, "deathsAge", s.stats.deathsAge);
            kv(o, "deathsDisease", s.stats.deathsDisease);
            kv(o, "deathsCold", s.stats.deathsCold);
            kv(o, "deathsExhaustion", s.stats.deathsExhaustion);
            kv(o, "deathsBirth", s.stats.deathsBirth);
            kv(o, "carrying", s.colonyCapacity(s.world.activeColony));
            kv(o, "crowd", s.crowdOf(s.world.activeColony));
            kv(o, "huts", s.hutCount); kv(o, "happy", s.stats.avgHappy);
            const Stockpile& st = s.colonyStock(s.world.activeColony);
            kv(o, "food", st.food); kv(o, "wood", st.wood); kv(o, "stone", st.stone);
            kv(o, "stockColony", s.world.activeColony);   // 口径：当前聚焦据点的库存
            kv(o, "decree", static_cast<int>(s.decree.type));
            kvs(o, "decreeName", decreeName(s.decree.type));
            kv(o, "decreeRemain", s.decree.remain);
            kv(o, "meetings", s.decree.meetings);
            kv(o, "decreeAdherence", s.decree.adherence);
            kvs(o, "decreeReason", councilReasonName(s.decree.reason));
            kv(o, "decreeVoters", s.decree.voters);
            kv(o, "decreeWinnerVotes", s.decree.winnerVotes);
            const auto& gv = s.gov(s.world.activeColony);
            kv(o, "regime", static_cast<int>(gv.regime));
            kvs(o, "regimeName", regimeName(gv.regime));
            kv(o, "leader", gv.leader);
            kvs(o, "leaderName", gv.leader >= 0 ? s.agentName(gv.leader) : std::string("空缺"));
            kv(o, "dynasty", gv.dynasty); kv(o, "elections", gv.elections);
            kv(o, "plan", static_cast<int>(gv.plan.type));
            kvs(o, "planName", planName(gv.plan.type));
            kv(o, "planTarget", gv.plan.target); kv(o, "planProgress", gv.plan.progress);
            kv(o, "planRatio", gv.plan.ratio()); kv(o, "planRemain", gv.plan.remain);
            kv(o, "appointments", gv.appointments);
            kv(o, "steward", gv.steward);
            kvs(o, "stewardName", gv.steward >= 0 ? s.agentName(gv.steward) : std::string("空缺"));
            kv(o, "ceremonyFor", gv.ceremonyFor);
            kv(o, "ceremonyKind", gv.ceremonyKind);
            kv(o, "planPending", gv.planPending);
            o += ",\"behaviors\":{";
            for (size_t k = 0; k < s.stats.behCounts.size(); ++k) {
                if (k) o += ',';
                o += jesc(behName(static_cast<Beh>(k))) + ":"
                   + std::to_string(s.stats.behCounts[k]);
            }
            o += "}}";
            res.body = o; return res;
        }
        if (path == "/api/stats") {
            const Sim& s = app_.sim;
            char b[1024];
            std::snprintf(b, sizeof(b),
                "{\"tick\":%llu,\"seq\":%llu,\"tickMs\":%.4f,\"evals\":%d,"
                "\"pathQueue\":%zu,\"expansions\":%lld,\"fps\":%d,"
                "\"sessions\":%zu,\"wsClients\":%zu,\"uptimeMs\":%llu,"
                "\"historySamples\":%zu,\"historyCapacity\":%d,\"repairs\":%llu,"
                "\"coroutineExceptions\":%llu,\"wsRejected\":%llu,"
                "\"hotReloads\":%llu,\"hotReloadFails\":%llu,\"tuningVersion\":%llu,"
                "\"loaderExceptions\":%llu,\"loopExceptions\":%llu,"
                "\"terrainRevision\":%llu}",
                static_cast<unsigned long long>(app_.tickCount()),
                static_cast<unsigned long long>(seq_), s.stats.tickMs, s.stats.evals,
                s.pf.queue.size(), static_cast<long long>(s.pf.expansions),
                1000 / frameIntervalMs_, sessions_.size(), clients_.size(),
                static_cast<unsigned long long>(ms - startMs_),
                s.history.size(), HISTORY_CAPACITY,
                static_cast<unsigned long long>(s.guardRepairs),
                static_cast<unsigned long long>(coroutineExceptions()),
                static_cast<unsigned long long>(wsRejected_),
                static_cast<unsigned long long>(loaderRegistry().totalReloads()),
                static_cast<unsigned long long>(loaderRegistry().totalFails()),
                static_cast<unsigned long long>(loaderRegistry().tuningVersion()),
                static_cast<unsigned long long>(loaderRegistry().exceptions()),
                static_cast<unsigned long long>(loopExceptions_),
                static_cast<unsigned long long>(app_.terrainRevision()));
            res.body = b; return res;
        }
        if (path == "/api/diagnostics") {
            const Sim& s = app_.sim;
            std::string o = "{\"healthy\":true,";
            kv(o, "repairs", s.guardRepairs, true);
            kv(o, "coroutineExceptions", coroutineExceptions());
            kv(o, "hotReloads", loaderRegistry().totalReloads());
            kv(o, "hotReloadFails", loaderRegistry().totalFails());
            kv(o, "tuningVersion", loaderRegistry().tuningVersion());
            kv(o, "loaderExceptions", loaderRegistry().exceptions());
            kv(o, "loopExceptions", loopExceptions_);
            kv(o, "pop", s.stats.pop);
            kv(o, "cap", s.ag.cap);
            kv(o, "freeSlots", s.freeSlotCount());
            kv(o, "historySamples", s.history.size());
            kv(o, "councilCooldown", s.councilCooldown());
            kv(o, "councilRecords", s.councilHistory.size());
            kv(o, "decreeAdherence", s.decree.adherence);
            kv(o, "councilShared", s.decree.shared);
            kv(o, "carrying", s.colonyCapacity(s.world.activeColony));
            kv(o, "crowd", s.crowdOf(s.world.activeColony));
            kv(o, "deathsDisease", s.stats.deathsDisease);
            kv(o, "deathsCold", s.stats.deathsCold);
            kv(o, "deathsExhaustion", s.stats.deathsExhaustion);
            kv(o, "deathsBirth", s.stats.deathsBirth);
            float vs = 0; int vn = 0;
            for (int i = 0; i < s.ag.cap; ++i)
                if (s.ag.alive[i]) { vs += static_cast<float>(s.visionRadius(i)); ++vn; }
            kv(o, "avgVision", vn ? vs / vn : 0.f);
            float kn = 0, ex = 0; int cn = 0;
            for (int i = 0; i < s.ag.cap; ++i) {
                if (!s.ag.alive[i]) continue;
                const AgentContext& c = s.agentContext(i);
                kn += c.known; ex += static_cast<float>(c.experience); ++cn;
            }
            kv(o, "avgKnown", cn ? kn / cn : 0.f);
            kv(o, "avgExperience", cn ? ex / cn : 0.f);
            kv(o, "ctxRecords", s.ag.cap);
            kv(o, "animPhase", s.animPhase());
            kv(o, "sessions", sessions_.size());
            kv(o, "wsClients", clients_.size());
            kv(o, "uptimeMs", ms - startMs_);
            kvs(o, "engineVersion", COLONY_VERSION);
            res.body = o + "}"; return res;
        }
        if (path == "/api/decree") {
            const Sim& s = app_.sim;
            std::string o = "{";
            kv(o, "type", static_cast<int>(s.decree.type), true);
            kvs(o, "name", decreeName(s.decree.type));
            kv(o, "remain", s.decree.remain);
            kv(o, "participants", s.decree.participants);
            kv(o, "meetings", s.decree.meetings);
            kv(o, "cooldown", s.councilCooldown());
            kv(o, "elders", s.decree.elders);
            kv(o, "adherence", s.decree.adherence);
            kvs(o, "reason", councilReasonName(s.decree.reason));
            kv(o, "voters", s.decree.voters);
            kv(o, "winnerVotes", s.decree.winnerVotes);
            kv(o, "shared", s.decree.shared);
            o += ",\"votes\":[";
            for (size_t k = 0; k < s.decree.votes.size(); ++k) {
                if (k) o += ',';
                o += std::to_string(s.decree.votes[k]);
            }
            o += "]";
            res.body = o + ",\"history\":" + s.councilJson() + "}"; return res;
        }
        if (path == "/api/plan") {
            res.body = app_.sim.planJson(); return res;
        }
        if (path == "/api/hotreload") {
            res.body = loaderRegistry().hotReloadJson(); return res;
        }
        if (path == "/api/plugins") {
            res.body = loaderRegistry().json(); return res;
        }
        // 手动重载：/api/reload 与 /api/plugins/reload 同一入口，后者可带 ?name=xxx
        if ((path == "/api/reload" || path == "/api/plugins/reload") && req.method == "POST") {
            if (!adminToken_.empty() && req.adminToken != adminToken_) {
                res.code = 403; res.body = "{\"ok\":false,\"error\":\"forbidden\"}"; return res;
            }
            if (ms - loaderRegistry().lastManualReloadMs() < 200) {
                res.code = 429; res.body = "{\"ok\":false,\"error\":\"too frequent\"}"; return res;
            }
            const std::string name = qval(req.query, "name");
            loaderRegistry().noteManualReload(ms);   // 全局冷却：按名重载也受保护
            std::string e;
            const bool ok = name.empty()
                ? loaderRegistry().reloadActive(e, true)
                : loaderRegistry().reload(name, e, true);
            res.code = ok ? 200 : 500;
            res.body = std::string("{\"ok\":") + (ok ? "true" : "false")
                + ",\"error\":" + jesc(e)
                + ",\"state\":" + loaderRegistry().json() + "}";
            return res;
        }
        if (path == "/api/names" && req.method == "POST") {
            const int style = jsonInt(req.body, "style", -1);
            if (style < 0 || style >= static_cast<int>(NameStyle::COUNT)) {
                res.code = 400; res.body = "{\"ok\":false,\"error\":\"invalid style\"}"; return res;
            }
            app_.sim.setNameStyle(static_cast<NameStyle>(style));
            res.body = "{\"ok\":true,\"style\":" + std::to_string(style)
                + ",\"name\":" + jesc(nameStyleName(static_cast<NameStyle>(style))) + "}";
            return res;
        }
        if (path == "/api/names") {
            const Sim& s = app_.sim;
            std::string o = "{\"style\":" + jesc(nameStyleName(s.nameStyle()))
                + ",\"count\":" + std::to_string(s.stats.pop) + ",\"roster\":[";
            bool first = true;
            for (int i = 0; i < s.ag.cap; ++i) {
                if (!s.ag.alive[i]) continue;
                if (!first) o += ',';
                first = false;
                o += "{\"id\":" + std::to_string(i)
                   + ",\"name\":" + jesc(s.agentName(i))
                   + ",\"ageDays\":" + std::to_string(s.ageOf(i) / DAY_LEN)
                   + ",\"beh\":" + jesc(behName(static_cast<Beh>(s.ag.beh[i])))
                   + ",\"colony\":" + std::to_string(s.colonyOf(i))
                   + ",\"leader\":" + (s.isLeader(i) ? "true" : "false")
                   + ",\"steward\":" + (s.isSteward(i) ? "true" : "false") + "}";
            }
            res.body = o + "]}"; return res;
        }
        if (path == "/api/regime" && req.method == "POST") {
            const int cid = jsonInt(req.body, "colony", app_.sim.world.activeColony);
            const int value = jsonInt(req.body, "value", 0);
            const bool ok = app_.sim.setRegime(cid, static_cast<Regime>(value));
            if (!ok) { res.code = 400; res.body = "{\"ok\":false,\"error\":\"invalid colony or regime\"}"; return res; }
            res.body = "{\"ok\":true,\"colony\":" + std::to_string(cid)
                + ",\"regime\":" + std::to_string(value)
                + ",\"name\":" + jesc(regimeName(static_cast<Regime>(value))) + "}";
            return res;
        }
        if (path == "/api/log") {
            const int lim = std::clamp(pathInt(qval(req.query, "limit").c_str()), 1, 200);
            const Sim& s = app_.sim;
            std::string o = "{\"count\":" + std::to_string(s.log.size()) + ",\"log\":[";
            int first = 0;
            for (auto it = s.log.rbegin(); it != s.log.rend() && first < lim; ++it, ++first) {
                if (first) o += ',';
                o += jesc(*it);
            }
            res.body = o + "]}"; return res;
        }
        if (path == "/api/history") {
            const int lim = std::clamp(pathInt(qval(req.query, "limit").c_str()), 0, HISTORY_CAPACITY);
            res.body = historyToJson(app_.sim, lim); return res;
        }
        if (path == "/api/agents" || path.rfind("/api/agents/", 0) == 0) {
            const Sim& s = app_.sim;
            if (path.size() > 12) {
                const int id = pathInt(path.c_str() + 12);
                if (id < 0 || id >= s.ag.cap) { res.code = 404; res.body = "{\"error\":\"no such agent\"}"; return res; }
                res.body = agentJson(s, id); return res;
            }
            const int off = std::clamp(pathInt(qval(req.query, "offset").c_str()), 0, MAX_AGENTS);
            const int lim = std::clamp(pathInt(qval(req.query, "limit").c_str()), 1, 200);
            std::string o = "{\"cap\":" + std::to_string(s.ag.cap)
                + ",\"pop\":" + std::to_string(s.stats.pop)
                + ",\"offset\":" + std::to_string(off)
                + ",\"limit\":" + std::to_string(lim) + ",\"agents\":[";
            int n = 0;
            for (int i = off; i < s.ag.cap && n < lim; ++i, ++n) {
                if (n) o += ',';
                o += agentJson(s, i);
            }
            res.body = o + "]}"; return res;
        }
        if (path == "/api/terrain") {
            const auto& t = app_.sim.world.terrain;
            std::string o = "{\"genVersion\":" + std::to_string(t.genVersion)
                + ",\"world\":{\"w\":" + std::to_string(WORLD_W) + ",\"h\":"
                + std::to_string(WORLD_H) + "}";
            kv(o, "landFraction", t.landFraction);
            kv(o, "meanElevation", t.meanElevation);
            kv(o, "riverTiles", t.riverTiles); kv(o, "riverSources", t.riverSources);
            kv(o, "coastTiles", t.coastTiles); kv(o, "orphanTiles", t.orphanTiles);
            kv(o, "landComponents", t.landComponents); kv(o, "connectedLand", t.connectedLand);
            kv(o, "colonyCount", t.colonyCount);
            kv(o, "colonyRadius", static_cast<int>(COLONY_RADIUS));
            kv(o, "areaPerPerson", COLONY_AREA_PER_PERSON);
            kv(o, "hutCapacityBonus", HUT_CAPACITY_BONUS);
            kv(o, "localDensityMax", LOCAL_DENSITY_MAX);
            kv(o, "birthCooldown", BIRTH_COOLDOWN);
            kv(o, "birthFoodCost", BIRTH_FOOD_COST);
            kv(o, "colonyMinGap", static_cast<int>(COLONY_MIN_GAP));
            kv(o, "trees", t.trees); kv(o, "berries", t.berries); kv(o, "stones", t.stones);
            o += ",\"biomes\":{";
            for (size_t k = 0; k < t.biomeCounts.size(); ++k) {
                if (k) o += ',';
                o += jesc(biomeName(static_cast<Biome>(k))) + ":" + std::to_string(t.biomeCounts[k]);
            }
            res.body = o + "}}"; return res;
        }
        if (path == "/api/climate") {
            res.body = app_.sim.climateJson(); return res;
        }
        if (path == "/api/colonies") {
            if (req.method == "POST") {
                if (ms - lastColonyMs_ < 500) {
                    res.code = 429; res.body = "{\"ok\":false,\"error\":\"too frequent\"}"; return res;
                }
                const int x = jsonInt(req.body, "x", -1);
                const int y = jsonInt(req.body, "y", -1);
                Command c; c.type = Cmd::FoundColony;
                c.a = static_cast<float>(x); c.b = static_cast<float>(y);
                if (!validateCommand(c, true)) {
                    res.code = 400; res.body = "{\"ok\":false,\"error\":\"invalid coordinates\"}"; return res;
                }
                const int before = app_.sim.world.colonyCount();
                app_.apply(c, nullptr, true);
                const int after = app_.sim.world.colonyCount();
                lastColonyMs_ = ms;
                if (after <= before) {
                    res.code = 400;
                    res.body = "{\"ok\":false,\"error\":\"site rejected\",\"reason\":"
                        "\"需为可行走陆地、距已有据点足够远、与主殖民地连通、库存充足且原据点人数足够\"}";
                    return res;
                }
                res.body = "{\"ok\":true,\"id\":" + std::to_string(app_.sim.world.activeColony)
                    + ",\"count\":" + std::to_string(after) + "}";
                return res;
            }
            res.body = app_.sim.coloniesJson(); return res;
        }
        if (path.rfind("/api/colonies/", 0) == 0) {
            const int id = pathInt(path.c_str() + 14);
            const Colony* c = app_.sim.world.colony(id);
            if (!c) { res.code = 404; res.body = "{\"error\":\"no such colony\"}"; return res; }
            const Sim& s = app_.sim;
            std::string o = "{\"id\":" + std::to_string(c->id);
            kvs(o, "name", s.world.colonyName(c->id));
            kv(o, "x", static_cast<int>(c->center.x)); kv(o, "y", static_cast<int>(c->center.y));
            kv(o, "foundedDay", c->foundedDay); kv(o, "foundedTime", c->foundedTime);
            kv(o, "tint", c->tint); kv(o, "pop", s.colonyPop(c->id));
            kv(o, "active", s.world.activeColony == c->id);
            // 据点范围内的资源与房屋（半径 = COLONY_RADIUS）
            int trees = 0, berries = 0, stones = 0, huts = 0;
            const int cx = static_cast<int>(c->center.x), cy = static_cast<int>(c->center.y);
            for (int dy = -static_cast<int>(COLONY_RADIUS); dy <= static_cast<int>(COLONY_RADIUS); ++dy)
                for (int dx = -static_cast<int>(COLONY_RADIUS); dx <= static_cast<int>(COLONY_RADIUS); ++dx) {
                    const int nx = cx + dx, ny = cy + dy;
                    if (!inWorld(nx, ny) || dx * dx + dy * dy > COLONY_RADIUS * COLONY_RADIUS) continue;
                    const int t = tileIdx(nx, ny);
                    if (s.world.res[t] == static_cast<uint8_t>(Res::Tree)) ++trees;
                    else if (s.world.res[t] == static_cast<uint8_t>(Res::Berry)) ++berries;
                    else if (s.world.res[t] == static_cast<uint8_t>(Res::Stone)) ++stones;
                    if (s.world.building[t] == static_cast<uint8_t>(Building::Hut)) ++huts;
                }
            kv(o, "trees", trees); kv(o, "berries", berries);
            kv(o, "stones", stones); kv(o, "huts", huts);
            const Stockpile& st = s.colonyStock(c->id);
            kv(o, "food", st.food); kv(o, "wood", st.wood); kv(o, "stone", st.stone);
            const auto& g = s.gov(c->id);
            kv(o, "regime", static_cast<int>(g.regime));
            kvs(o, "regimeName", regimeName(g.regime));
            kv(o, "leader", g.leader);
            kvs(o, "leaderName", g.leader >= 0 ? s.agentName(g.leader) : std::string("空缺"));
            kv(o, "dynasty", g.dynasty); kv(o, "elections", g.elections);
            kv(o, "plan", static_cast<int>(g.plan.type));
            kvs(o, "planName", planName(g.plan.type));
            kv(o, "planTarget", g.plan.target); kv(o, "planProgress", g.plan.progress);
            kv(o, "planRemain", g.plan.remain);
            kv(o, "steward", g.steward);
            kvs(o, "stewardName", g.steward >= 0 ? s.agentName(g.steward) : std::string("空缺"));
            kv(o, "appointments", g.appointments);
            res.body = o + "}"; return res;
        }
        if (path == "/api/snapshot") {
            // 完整离线帧格式（含静态地形/小地图），便于第三方直接可视化
            Viewport vp;
            vp.camX = app_.sim.world.camp.x; vp.camY = app_.sim.world.camp.y;
            vp.zoom = 2; vp.hx = 24; vp.hy = 24;
            clampViewport(vp);
            res.body = frameToJson(buildFrame(app_.sim, vp));
            return res;
        }
        if (path == "/api/health") {
            char b[512];
            std::snprintf(b, sizeof(b),
                "{\"ok\":true,\"pop\":%d,\"tick\":%llu,\"seq\":%llu,\"tickMs\":%.3f,"
                "\"version\":\"%s\",\"sessions\":%zu,\"wsClients\":%zu,\"fps\":%d,\"terrainRevision\":%llu,\"uptimeMs\":%llu}",
                app_.sim.stats.pop, static_cast<unsigned long long>(app_.tickCount()),
                static_cast<unsigned long long>(seq_), app_.sim.stats.tickMs,
                COLONY_VERSION, sessions_.size(), clients_.size(), 1000 / frameIntervalMs_,
                static_cast<unsigned long long>(app_.terrainRevision()),
                static_cast<unsigned long long>(ms - startMs_));
            res.body = b;
            return res;
        }
        if (path == "/api/join") {
            Session* s = sessions_.create(ms);
            if (!s) { res.code = 503; res.body = "{\"error\":\"session limit\"}"; return res; }
            s->viewport.camX = app_.sim.world.camp.x;
            s->viewport.camY = app_.sim.world.camp.y;
            s->viewport.zoom = 2;
            s->viewport.hx = 24; s->viewport.hy = 24;
            s->clampViewport();
            res.body = "{\"sid\":" + std::to_string(s->id)
                + ",\"seq\":" + std::to_string(seq_)
                + ",\"tick\":" + std::to_string(app_.tickCount())
                + ",\"terrainRevision\":" + std::to_string(app_.terrainRevision()) + "}";
            return res;
        }
        if (path == "/api/handshake") {
            Session* s = findSession(req, ms);
            if (!s) { res.code = 400; res.body = "{\"error\":\"bad session\"}"; return res; }
            s->terrainRevision = app_.terrainRevision();
            res.body = handshakeToJson(app_.sim, app_.terrainRevision());
            return res;
        }
        if (path == "/api/frame") {
            Session* s = findSession(req, ms);
            if (!s) { res.code = 400; res.body = "{\"error\":\"bad session\"}"; return res; }
            const uint64_t since = std::strtoull(qval(req.query, "since").c_str(), nullptr, 10);
            if (s->terrainRevision != app_.terrainRevision()) {
                res.body = "{\"seq\":" + std::to_string(seq_)
                    + ",\"rehandshake\":true,\"terrainRevision\":"
                    + std::to_string(app_.terrainRevision()) + "}";
                return res;
            }
            if (since == seq_) { res.body = "{\"seq\":" + std::to_string(seq_) + ",\"unchanged\":true}"; return res; }
            const bool first = s->lastSeq == 0 || since == 0;
            DeltaFlags fl;
            fl.meta = first || (seq_ % periods_.meta == 0);
            fl.dots = first || (seq_ % periods_.dots == 0);
            fl.log  = first || (seq_ % periods_.log == 0);
            fl.stats = first || (seq_ % periods_.stats == 0);
            Frame f = app_.makeFrame(*s, seq_);
            // HTTP 轮询是无状态请求-响应，客户端可能跳过任意多帧，
            // 故始终返回全量快照；差分只用于有序连续的 WebSocket 流。
            res.body = frameToDeltaJson(f, fl);
            s->lastSeq = seq_;
            return res;
        }
        if (path == "/api/command" && req.method == "POST") {
            const uint64_t sid = jsonUint(req.body, "sid");
            Session* s = sessions_.get(sid, ms);
            if (!s) { res.code = 400; res.body = "{\"ok\":false,\"error\":\"bad session\"}"; return res; }
            if (!s->rateOk(ms)) { res.code = 429; res.body = "{\"ok\":false,\"error\":\"rate limit\"}"; return res; }
            Command c;
            c.type = static_cast<Cmd>(jsonInt(req.body, "type", 0));
            c.a = jsonFloat(req.body, "a");
            c.b = jsonFloat(req.body, "b");
            c.i = jsonInt(req.body, "i", 0);
            c.j = jsonInt(req.body, "j", 0);
            c.k = jsonInt(req.body, "k", 0);
            if (!validateCommand(c, openAdmin_)) {
                res.code = 400; res.body = "{\"ok\":false,\"error\":\"invalid command\"}"; return res;
            }
            net_->enqueue(sid, c, openAdmin_);
            res.body = "{\"ok\":true}";
            return res;
        }
        if (path == "/api/admin" && req.method == "POST") {
            if (adminToken_.empty() || req.adminToken != adminToken_) {
                res.code = 403; res.body = "{\"ok\":false,\"error\":\"forbidden\"}"; return res;
            }
            if (ms - lastAdminMs_ < 200) {
                res.code = 429; res.body = "{\"ok\":false,\"error\":\"too frequent\"}"; return res;
            }
            Command c;
            c.type = static_cast<Cmd>(jsonInt(req.body, "type", 0));
            c.i = jsonInt(req.body, "i", 0);
            if (!validateCommand(c, true)) {
                res.code = 400; res.body = "{\"ok\":false,\"error\":\"invalid command\"}"; return res;
            }
            app_.apply(c, nullptr, true);
            lastAdminMs_ = ms;
            res.body = "{\"ok\":true}";
            return res;
        }
        if (path.rfind("/api/", 0) == 0) {
            res.code = req.method == "GET" ? 404 : 405;
            res.body = "{\"error\":\"unknown api endpoint\"}"; return res;
        }
        if (req.method == "GET") return staticFile(path, res);
        res.code = req.method == "POST" ? 405 : 404;
        res.body = "{\"error\":\"not found\"}";
        return res;
    }

    Session* findSession(const Request& req, uint64_t ms) {
        const uint64_t sid = std::strtoull(qval(req.query, "sid").c_str(), nullptr, 10);
        return sid ? sessions_.get(sid, ms) : nullptr;
    }

    Response staticFile(const std::string& path, Response& res) {
        std::string name = path == "/" ? "index.html" : path.substr(path[0] == '/' ? 1 : 0);
        if (name.find("..") != std::string::npos || name.find('/') != std::string::npos
            || name.find('\\') != std::string::npos) {
            res.code = 404; res.body = "{\"error\":\"not found\"}"; return res;
        }
        const std::string full = webRoot_ + "/" + name;
        FILE* f = std::fopen(full.c_str(), "rb");
        if (!f) { res.code = 404; res.body = "{\"error\":\"not found\"}"; return res; }
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        // 误把 --webroot 指到大目录时，单个巨型文件不应把服务内存打满
        constexpr size_t MAX_STATIC_FILE = 8ull * 1024 * 1024;
        if (n < 0 || static_cast<size_t>(n) > MAX_STATIC_FILE) {
            std::fclose(f);
            res.code = 413; res.body = "{\"error\":\"static file too large\"}"; return res;
        }
        res.body.resize(n > 0 ? static_cast<size_t>(n) : 0);
        if (!res.body.empty() && std::fread(res.body.data(), 1, res.body.size(), f) != res.body.size())
            res.body.clear();
        std::fclose(f);
        if (name.size() >= 3 && name.substr(name.size() - 3) == ".js") res.type = "text/javascript; charset=utf-8";
        else if (name.size() >= 4 && name.substr(name.size() - 4) == ".css") res.type = "text/css; charset=utf-8";
        else if (name.size() >= 5 && name.substr(name.size() - 5) == ".html") res.type = "text/html; charset=utf-8";
        else if (name.size() >= 5 && name.substr(name.size() - 5) == ".json") res.type = "application/json; charset=utf-8";
        return res;
    }
};

} // namespace

int main(int argc, char** argv) {
    (void)col_frontend_names();   // 保证 net 前端注册器被链入
    int port = 8088, fps = 30;
    bool allowLan = false;
    AppOptions opt;
    std::string webRoot = "frontends/web", adminToken;
    std::string manifestPath = "scripts/loaders.json";
    std::string scriptOverride, engineOverride;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--port")) port = std::atoi(next());
        else if (!std::strcmp(argv[i], "--seed")) opt.seed = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--agents")) opt.agents = std::atoi(next());
        else if (!std::strcmp(argv[i], "--webroot")) webRoot = next();
        else if (!std::strcmp(argv[i], "--admin-token")) adminToken = next();
        else if (!std::strcmp(argv[i], "--save")) opt.savePath = next();
        else if (!std::strcmp(argv[i], "--load")) opt.loadPath = next();
        else if (!std::strcmp(argv[i], "--fps")) fps = std::atoi(next());
        else if (!std::strcmp(argv[i], "--allow-lan")) allowLan = true;
        else if (!std::strcmp(argv[i], "--manifest")) manifestPath = next();
        else if (!std::strcmp(argv[i], "--script")) scriptOverride = next();
        else if (!std::strcmp(argv[i], "--script-engine")) engineOverride = next();
        else if (!std::strcmp(argv[i], "--version")) {
            std::printf("colony_server %s (协议 colony/2)\n", COLONY_VERSION); return 0;
        }
    }
    std::signal(SIGINT, onSig);
    std::signal(SIGTERM, onSig);
    std::signal(SIGHUP, onHup);   // 热更新脚本：kill -HUP <pid> 立即重载
    // 客户端提前断开时，阻塞 socket 上的 send 会触发 SIGPIPE，默认动作直接结束进程。
    // 单线程服务端不能被单个连接的关闭牵连；写路径统一按 EPIPE 处理。
    std::signal(SIGPIPE, SIG_IGN);
    Server s;
    if (!s.start(port, opt, webRoot, adminToken, fps, allowLan,
                 manifestPath, scriptOverride, engineOverride)) return 1;
    s.run();
    s.stop();
    return 0;
}

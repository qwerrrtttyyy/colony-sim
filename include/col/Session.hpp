#pragma once
// ============================================================
// Session.hpp —— 服务端会话状态（前后端结构的核心隔离单位）
//
// 一个世界（Sim/App）对应多个会话；每个会话独立持有
// 视口、选中、跟随、帧序号、速率计数，互不影响。
// ============================================================
#include <col/Frame.hpp>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace col {

struct DeltaFrameState;   // 前向声明：会话持有帧差分状态，核心不依赖其实现

constexpr uint64_t SESSION_TTL_MS = 120000;   // 2 分钟无请求则回收
constexpr int MAX_SESSIONS = 256;
constexpr int CMD_RATE_PER_SEC = 60;         // 每会话命令速率上限

struct Session {
    uint64_t id = 0;
    Viewport viewport;
    int selected = -1;
    bool follow = false;
    bool showHelp = false, showDebug = false;  // 纯前端状态，服务端仅透传
    uint64_t lastSeq = 0;                     // 已收到的最后一帧序号
    uint64_t terrainRevision = 0;             // 已握手的地形版本
    uint64_t createdMs = 0, lastSeenMs = 0;
    int rateWindow = 0;                       // 当前 1 秒滑动窗口内的命令数
    uint64_t rateStartMs = 0;                 // 窗口起点
    uint64_t lastResyncMs = 0;                // resync 冷却（1 秒一次）
    std::shared_ptr<DeltaFrameState> delta;    // 帧差分状态（按会话隔离）

    void clampViewport();
    bool rateOk(uint64_t nowMs);              // 速率检查并计数
};

// 上行命令带会话归属，服务端据此选择作用对象
struct TaggedCommand {
    uint64_t sid = 0;
    Command cmd;
    bool privileged = false;   // 本地单用户模式放行管理员命令（仍受 validateCommand 约束）
};

class SessionRegistry {
public:
    Session* create(uint64_t nowMs);
    Session* get(uint64_t sid, uint64_t nowMs);
    void expire(uint64_t nowMs);
    size_t size() const { return sessions_.size(); }
    std::vector<uint64_t> ids() const;
    void clear() { sessions_.clear(); }

private:
    std::deque<Session> sessions_;
    uint64_t nextId_ = 1;
};

} // namespace col

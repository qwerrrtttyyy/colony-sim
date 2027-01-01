// ============================================================
// Session.cpp —— 会话状态实现
// ============================================================
#include <col/Session.hpp>
#include <algorithm>
#include <ranges>

namespace col {

void Session::clampViewport() { col::clampViewport(viewport); }

bool Session::rateOk(uint64_t nowMs) {
    // 滑动窗口：避免自然秒分桶在边界处允许 2 倍突发
    if (nowMs < rateStartMs || nowMs - rateStartMs >= 1000) {
        rateStartMs = nowMs;
        rateWindow = 0;
    }
    if (rateWindow >= CMD_RATE_PER_SEC) return false;
    ++rateWindow;
    return true;
}

Session* SessionRegistry::create(uint64_t nowMs) {
    if (sessions_.size() >= MAX_SESSIONS) return nullptr;
    Session s;
    s.id = nextId_++;
    s.createdMs = nowMs;
    s.lastSeenMs = nowMs;
    s.viewport.camX = WORLD_W / 2.f;
    s.viewport.camY = WORLD_H / 2.f;
    s.viewport.hx = 24; s.viewport.hy = 24;
    s.clampViewport();
    sessions_.push_back(s);
    return &sessions_.back();
}

Session* SessionRegistry::get(uint64_t sid, uint64_t nowMs) {
    const auto it = std::ranges::find_if(sessions_, [sid](const Session& s) { return s.id == sid; });
    if (it == sessions_.end()) return nullptr;
    it->lastSeenMs = nowMs;
    return &*it;
}

void SessionRegistry::expire(uint64_t nowMs) {
    std::erase_if(sessions_, [nowMs](const Session& s) {
        return nowMs - s.lastSeenMs > SESSION_TTL_MS;
    });
}

std::vector<uint64_t> SessionRegistry::ids() const {
    std::vector<uint64_t> v;
    v.reserve(sessions_.size());
    for (const auto& s : sessions_ | std::views::transform(&Session::id)) v.push_back(s);
    return v;
}

} // namespace col

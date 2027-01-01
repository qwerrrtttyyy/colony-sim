// ============================================================
// NetworkFrontend.cpp
// ============================================================
#include "NetworkFrontend.hpp"
#include <col/App.hpp>

namespace col {

COLONY_REGISTER_FRONTEND(g_netFrontend, "net",
    "网络后端：会话隔离 + 静态握手 + WS 差分帧（前后端结构）",
    FrontendOutput::FrameJson, NetworkFrontend);

void NetworkFrontend::poll(App& app, std::vector<Command>& out) {
    (void)out;  // 带会话的命令需要 session 上下文，故直接走唯一的执行点 app.apply
    // 限流统一在入队前完成（HTTP 与 WebSocket 共用），此处只做会话定位与执行
    for (const auto& t : pending_) {
        Session* s = sessions_ ? sessions_->get(t.sid, nowMs_) : nullptr;
        if (s) app.apply(t.cmd, s, t.privileged);
    }
    pending_.clear();
}

} // namespace col

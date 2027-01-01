#pragma once
// ============================================================
// NetworkFrontend.hpp —— 前后端结构的服务端前端插件
//
// 与 sdl / web 前端对等：实现 Frontend 接口，注册为 "net"。
// 差别在于它的「输入」是各会话的上行命令，「输出」由 HTTP 按会话出帧，
// 因此 present() 是空操作（帧不经过全局单例通道）。
// ============================================================
#include <col/Frontend.hpp>
#include <col/Session.hpp>
#include <cstdint>
#include <vector>

namespace col {

class NetworkFrontend final : public Frontend {
public:
    std::string_view name() const override { return "net"; }
    std::string_view description() const override {
        return "网络后端：会话隔离 + 静态握手 + WS 差分帧（前后端结构）";
    }
    FrontendOutput output() const override { return FrontendOutput::FrameJson; }
    bool init(App&, int, int, bool) override { return true; }

    // 从 HTTP 层接收一条带会话归属的命令；在 App::poll 中统一执行
    void enqueue(uint64_t sid, const Command& c, bool privileged = false) {
        pending_.push_back(TaggedCommand{sid, c, privileged});
    }
    void setSessions(SessionRegistry* r) { sessions_ = r; }
    void setNowMs(uint64_t ms) { nowMs_ = ms; }

    void poll(App& app, std::vector<Command>& out) override;
    void present(App&, const Frame&) override {}   // 帧由 Server::handleFrame 按会话生成
    void invalidate() override {}
    void shutdown() override { pending_.clear(); }
    size_t pendingCount() const { return pending_.size(); }

private:
    SessionRegistry* sessions_ = nullptr;
    uint64_t nowMs_ = 0;
    std::vector<TaggedCommand> pending_;
};

} // namespace col

#pragma once
// ============================================================
// SDLFrontend.hpp —— 自带渲染前端插件
// ============================================================
#include <col/Frontend.hpp>
#include "Render.hpp"

namespace col {

class App;

class SDLFrontend final : public Frontend {
public:
    std::string_view name() const override { return "sdl"; }
    std::string_view description() const override { return "原生 SDL2 等距像素渲染"; }
    FrontendOutput output() const override { return FrontendOutput::Pixels; }

    bool init(App& app, int w, int h, bool headless) override;
    void poll(App& app, std::vector<Command>& out) override;
    void present(App& app, const Frame& frame) override;
    void invalidate() override;
    void onCommand(const Command& c) override;
    void shutdown() override;

    bool running() const { return running_; }
    Renderer& renderer() { return renderer_; }

private:
    Renderer renderer_;
    bool running_ = true;
    bool midDrag_ = false;
    bool shotPending_ = false;
    Viewport lastViewport_;
};

} // namespace col

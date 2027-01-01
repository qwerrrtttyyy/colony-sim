// ============================================================
// SDLFrontend.cpp —— SDL3 事件 → Command，Frame → 像素
// ============================================================
#include "SDLFrontend.hpp"
#include <col/App.hpp>
#include <cstdio>
#include <string>

namespace col::sdl3 {

COLONY_REGISTER_FRONTEND(g_sdl3Frontend, "sdl3", "原生 SDL3 等距像素渲染",
                         FrontendOutput::Pixels, SDLFrontend);

// SDL_INIT_VIDEO 隐含事件子系统（SDL3 3.2+ 一致）
constexpr SDL_InitFlags kSubsystems = SDL_INIT_VIDEO;

namespace {
std::string g_preferredRenderer;
bool g_noVsync = false;
}

void setPreferredRenderer(const char* name) { g_preferredRenderer = name ? name : ""; }
const char* preferredRenderer() {
    return g_preferredRenderer.empty() ? nullptr : g_preferredRenderer.c_str();
}
void setNoVsync(bool v) { g_noVsync = v; }
bool noVsync() { return g_noVsync; }

bool SDLFrontend::init(App&, int w, int h, bool headless) {
    if (headless) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    if (!SDL_InitSubSystem(kSubsystems)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_InitSubSystem 失败: %s", SDL_GetError());
        return false;
    }
    if (!renderer_.init(headless, w, h, preferredRenderer(), !noVsync())) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "渲染器初始化失败: %s", SDL_GetError());
        SDL_QuitSubSystem(kSubsystems);
        return false;
    }
    return true;
}

void SDLFrontend::poll(App& app, std::vector<Command>& out) {
    SDL_Event e;
    auto emit = [&](Cmd t, float a = 0, float b = 0, int i = 0, int j = 0, int k = 0) {
        out.push_back(Command{t, a, b, i, j, k});
    };
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_EVENT_QUIT: running_ = false; break;
            case SDL_EVENT_KEY_DOWN:
                switch (e.key.key) {
                    case SDLK_SPACE: emit(Cmd::Pause); break;
                    case SDLK_1: emit(Cmd::Speed1); break;
                    case SDLK_2: emit(Cmd::Speed2); break;
                    case SDLK_3: emit(Cmd::Speed4); break;
                    case SDLK_PLUS: case SDLK_EQUALS: emit(Cmd::ZoomIn); break;
                    case SDLK_MINUS: emit(Cmd::ZoomOut); break;
                    case SDLK_F5: emit(Cmd::Save); break;
                    case SDLK_F9: emit(Cmd::Load); break;
                    case SDLK_N: emit(Cmd::NewWorld); break;
                    case SDLK_H: case SDLK_F1: emit(Cmd::ToggleHelp); break;
                    case SDLK_F3: emit(Cmd::ToggleDebug); break;
                    case SDLK_F: emit(Cmd::Follow); break;
                    case SDLK_F12: emit(Cmd::Screenshot); break;
                    case SDLK_ESCAPE: emit(Cmd::Escape); break;
                    default: break;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL: emit(e.wheel.y > 0 ? Cmd::ZoomIn : Cmd::ZoomOut); break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    Frame f; f.viewport = lastViewport_;
                    const Vec2 t = renderer_.screenToTile(static_cast<int>(e.button.x), static_cast<int>(e.button.y), f);
                    emit(Cmd::Select, t.x, t.y);
                } else if (e.button.button == SDL_BUTTON_MIDDLE) midDrag_ = true;
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_MIDDLE) midDrag_ = false;
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (midDrag_) emit(Cmd::PanPixels,
                                  -e.motion.xrel,
                                  -e.motion.yrel, lastViewport_.zoom);
                break;
            default: break;
        }
    }
    // 键盘平移（每帧持续）
    const bool* ks = SDL_GetKeyboardState(nullptr);
    const float pan = 16.f / 60.f / std::max(1, lastViewport_.zoom);
    float px = 0, py = 0;
    if (ks[SDL_SCANCODE_W] || ks[SDL_SCANCODE_UP]) py -= pan;
    if (ks[SDL_SCANCODE_S] || ks[SDL_SCANCODE_DOWN]) py += pan;
    if (ks[SDL_SCANCODE_A] || ks[SDL_SCANCODE_LEFT]) px -= pan;
    if (ks[SDL_SCANCODE_D] || ks[SDL_SCANCODE_RIGHT]) px += pan;
    if (px || py) emit(Cmd::Pan,
                       (px / TILE_W + py / TILE_H) * TILE_W / 2,
                       (py / TILE_H - px / TILE_W) * TILE_H / 2);
    (void)app;
}

void SDLFrontend::present(App&, const Frame& frame) {
    lastViewport_ = frame.viewport;
    renderer_.draw(frame);
    if (shotPending_) {
        renderer_.saveScreenshot("screenshot.bmp");
        shotPending_ = false;
    }
}

void SDLFrontend::invalidate() { renderer_.invalidate(); }

void SDLFrontend::onCommand(const Command& c) {
    if (c.type == Cmd::Screenshot) shotPending_ = true;
}

void SDLFrontend::shutdown() {
    renderer_.shutdown();
    SDL_QuitSubSystem(kSubsystems);
}

} // namespace col::sdl3

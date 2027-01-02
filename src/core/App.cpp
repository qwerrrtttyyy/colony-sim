// ============================================================
// App.cpp —— 引擎实现（本地 / 服务端共用）
// ============================================================
#include <col/App.hpp>
#include <col/Frontend.hpp>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace col {

namespace {
uint64_t nowMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

// 只有这些命令会改变 worldFrame() 缓存的世界级字段（paused / speedMul / 时间 / 库存 / pop / log）。
// 视口、选中、帮助等命令不该让缓存失效，否则拖拽时每 50ms 重算一次 meta/dots/log。
constexpr bool affectsWorldState(Cmd c) {
    switch (c) {
        case Cmd::Pause: case Cmd::Speed1: case Cmd::Speed2: case Cmd::Speed4:
        case Cmd::Load:  case Cmd::NewWorld:
        case Cmd::FoundColony: case Cmd::FocusColony:
            return true;
        default: return false;
    }
}
}

bool App::init(const AppOptions& opt) {
    opt_ = opt;
    // 服务端不需要 SDL 前端插件，用一个空前端保持 App::poll 的行为一致
    if (opt.frontend != "none") {
        frontend = FrontendRegistry::instance().create(opt.frontend);
        if (!frontend) return false;
        if (!frontend->init(*this, opt.w, opt.h, opt.headless)) return false;
    }
    if (!opt.loadPath.empty()) {
        if (!sim.load(opt.loadPath.c_str())) return false;
    } else {
        sim.newWorld(opt.seed ? opt.seed
                     : static_cast<uint64_t>(std::time(nullptr)) * 2654435761ull,
                     opt.agents, opt.agents);
    }
    viewport_.camX = sim.world.camp.x;
    viewport_.camY = sim.world.camp.y;
    viewport_.zoom = 2;
    viewport_.hx = 24; viewport_.hy = 24;
    clampViewport();
    refreshTerrain();
    return true;
}

void App::refreshTerrain() {
    terrain_ = makeTerrainSnapshot(sim);
    ++terrainRevision_;
}

void App::shutdown() {
    if (frontend) frontend->shutdown();
}

void App::push(const Command& c) { injected_.push_back(c); }

void App::poll() {
    std::vector<Command> cmds;
    if (frontend) frontend->poll(*this, cmds);
    for (const auto& c : cmds) apply(c);
    for (const auto& c : injected_) apply(c);
    injected_.clear();
}

void App::clampViewport() { col::clampViewport(viewport_); }

// 唯一的命令执行点：本地与网络路径共用，差别只在作用对象与权限
void App::apply(const Command& c, Session* s, bool privilegedOverride) {
    const bool privileged = !opt_.networkMode || privilegedOverride;
    if (!validateCommand(c, privileged)) return;

    Viewport& vp = s ? s->viewport : viewport_;
    int& selected = s ? s->selected : sim.selected;
    bool& follow = s ? s->follow : followSelected;
    bool& help = s ? s->showHelp : showHelp;
    bool& debug = s ? s->showDebug : showDebug;
    const auto clampVp = [&] { if (s) s->clampViewport(); else clampViewport(); };
    // F5 / F9 共用同一路径：显式 --save 优先，否则沿用载入路径，最后才回退默认名。
    const auto savePath = [&]() -> std::string {
        if (!opt_.savePath.empty()) return opt_.savePath;
        if (!opt_.loadPath.empty()) return opt_.loadPath;
        return "world.colony";
    };

    switch (c.type) {
        case Cmd::None: break;
        case Cmd::Pause:       sim.paused = !sim.paused; break;
        case Cmd::Speed1:      sim.speedMul = 1; break;
        case Cmd::Speed2:      sim.speedMul = 2; break;
        case Cmd::Speed4:      sim.speedMul = 4; break;
        case Cmd::Save:        sim.save(savePath().c_str()); break;
        case Cmd::Load: {
            const std::string p = savePath();
            if (sim.load(p.c_str())) {
                vp.camX = sim.world.camp.x; vp.camY = sim.world.camp.y;
                clampVp();
                refreshTerrain();
                if (frontend) frontend->invalidate();
            } else sim.addLog("未找到存档 " + p);
            break;
        }
        case Cmd::NewWorld: {
            ++worldGen_;
            const uint64_t seed = (c.i > 0) ? static_cast<uint64_t>(c.i)
                : static_cast<uint64_t>(std::time(nullptr)) * 2654435761ull
                  + worldGen_ * 0x9E3779B97F4A7C15ull + 1;
            sim.newWorld(seed, opt_.agents, opt_.agents);
            vp.camX = sim.world.camp.x; vp.camY = sim.world.camp.y;
            selected = -1;
            clampVp();
            refreshTerrain();
            if (frontend) frontend->invalidate();
            break;
        }
        case Cmd::ZoomIn:
        case Cmd::ZoomOut: {
            vp.zoom = std::clamp(vp.zoom + (c.type == Cmd::ZoomIn ? 1 : -1), 1, 2);
            clampVp();
            break;
        }
        case Cmd::Pan:
            vp.camX = clampf(vp.camX + c.a, 4.f, WORLD_W - 4.f);
            vp.camY = clampf(vp.camY + c.b, 4.f, WORLD_H - 4.f);
            clampVp();
            break;
        case Cmd::PanPixels: {
            const int z = c.i > 0 ? c.i : vp.zoom;
            const float dx = c.a / TILE_W, dy = c.b / TILE_H;
            vp.camX -= (dx + dy) / z;
            vp.camY -= (dy - dx) / z;
            vp.camX = clampf(vp.camX, 4.f, WORLD_W - 4.f);
            vp.camY = clampf(vp.camY, 4.f, WORLD_H - 4.f);
            clampVp();
            break;
        }
        case Cmd::Select:      selected = sim.agentNear({c.a, c.b}, 0.9f); follow = false; break;
        case Cmd::Follow:      follow = !follow; break;
        case Cmd::ToggleHelp:  help = !help; break;
        case Cmd::ToggleDebug: debug = !debug; break;
        case Cmd::Escape:
            if (help) help = false;
            else { selected = -1; follow = false; }
            break;
        case Cmd::Screenshot:  break;   // 由前端在 onCommand 里处理
        case Cmd::SetViewport:
            vp.camX = clampf(c.a, 4.f, WORLD_W - 4.f);
            vp.camY = clampf(c.b, 4.f, WORLD_H - 4.f);
            vp.zoom = std::clamp(c.i, 1, 2);
            vp.hx = c.j > 0 ? c.j : 24 / std::max(1, vp.zoom) + 8;
            vp.hy = c.k > 0 ? c.k : vp.hx;
            clampVp();
            break;
        case Cmd::Tick:        step(c.i > 0 ? c.i : 1); break;
        case Cmd::FoundColony: {
            const int id = sim.foundColony(static_cast<int>(c.a), static_cast<int>(c.b));
            if (id >= 0 && s) {
                // 建殖民地者自动把镜头带过去；其它会话保持各自的观察点
                vp.camX = sim.world.camp.x; vp.camY = sim.world.camp.y;
                clampVp();
            }
            break;
        }
        case Cmd::SetRegime:
            sim.setRegime(c.i, static_cast<Regime>(c.j));
            break;
        case Cmd::SetNameStyle:
            sim.setNameStyle(static_cast<NameStyle>(c.i));
            break;
        case Cmd::FocusColony: {
            if (sim.focusColony(c.i) && s) {
                vp.camX = sim.world.camp.x; vp.camY = sim.world.camp.y;
                clampVp();
            }
            break;
        }
        case Cmd::COUNT: break;
    }
    // 暂停时 tick 不增长，仅按 tick 缓存的 worldFrame() 必须被世界级命令显式失效；
    // 视口类命令不影响缓存内容，不清空即可保留多会话共享收益。
    if (affectsWorldState(c.type)) worldCacheTick_ = UINT64_MAX;
    if (frontend) frontend->onCommand(c);
}

void App::step(int n) {
    for (int i = 0; i < n; ++i) { sim.tick(); ++tickCount_; }
}

void App::doAdvance(float frameDt) {
    if (sim.paused) return;
    acc_ += frameDt * sim.speedMul;
    int steps = 0;
    while (acc_ >= SIM_DT && steps < 10) { sim.tick(); ++tickCount_; acc_ -= SIM_DT; ++steps; }
    if (acc_ > SIM_DT * 10) acc_ = 0;
}

void App::advance(float frameDt) { doAdvance(frameDt); }

void App::pump(float frameDt) {
    poll();
    if (followSelected && sim.selected >= 0 && sim.selected < sim.ag.cap && sim.ag.alive[sim.selected]) {
        viewport_.camX = lerpf(viewport_.camX, sim.ag.x[sim.selected], 0.08f);
        viewport_.camY = lerpf(viewport_.camY, sim.ag.y[sim.selected], 0.08f);
        clampViewport();
    }
    doAdvance(frameDt);
    present();
}

const Frame& App::worldFrame() const {
    if (worldCacheTick_ != tickCount_) {
        worldCache_ = Frame{};
        fillWorldFrame(sim, worldCache_);
        worldCacheTick_ = tickCount_;
    }
    return worldCache_;
}

Frame App::makeFrame() const {
    Frame f = worldFrame();
    projectViewport(sim, viewport_, f, std::nullopt, true);
    f.terrain = terrain_;
    f.showHelp = showHelp;
    f.showDebug = showDebug;
    f.fps = fps;
    f.frameMs = frameMs;
    f.terrainRevision = terrainRevision_;
    f.tick = tickCount_;
    f.seq = ++seq_;
    f.serverTimeMs = nowMs();
    return f;
}

Frame App::makeFrame(const Session& s, uint64_t seq) const {
    Frame f = worldFrame();
    projectViewport(sim, s.viewport, f, s.selected, false);
    f.terrain = terrain_;
    f.showHelp = s.showHelp;
    f.showDebug = s.showDebug;
    f.seq = seq;
    f.tick = tickCount_;
    f.serverTimeMs = nowMs();
    f.sessionId = s.id;
    f.terrainRevision = terrainRevision_;
    return f;
}

void App::present() {
    if (!frontend) return;
    frontend->present(*this, makeFrame());
}

} // namespace col

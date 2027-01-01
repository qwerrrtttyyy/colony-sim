// ============================================================
// main.cpp —— 原生可执行入口：装配插件，跑通用引擎循环
//
// 这里不再有任何模拟/绘制逻辑，只有「选哪个前端 + 循环驱动」。
// ============================================================
#include "SDLFrontend.hpp"
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_timer.h>
#include <col/App.hpp>
#include <col/Frontend.hpp>
#include <col/capi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

using namespace col;

namespace {
struct CliResult {
    AppOptions opt;
    bool rendererInfo = false;
    int targetFps = 100;
};

CliResult parseArgs(int argc, char** argv) {
    CliResult r;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--seed")) r.opt.seed = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--agents")) r.opt.agents = std::atoi(next());
        else if (!std::strcmp(argv[i], "--ticks")) r.opt.ticks = std::atoi(next());
        else if (!std::strcmp(argv[i], "--headless")) r.opt.headless = true;
        else if (!std::strcmp(argv[i], "--frontend")) r.opt.frontend = next();
        else if (!std::strcmp(argv[i], "--save")) r.opt.savePath = next();
        else if (!std::strcmp(argv[i], "--load")) r.opt.loadPath = next();
        else if (!std::strcmp(argv[i], "--shot")) r.opt.shotPath = next();
        else if (!std::strcmp(argv[i], "--w")) r.opt.w = std::atoi(next());
        else if (!std::strcmp(argv[i], "--h")) r.opt.h = std::atoi(next());
        else if (!std::strcmp(argv[i], "--renderer")) col::sdl3::setPreferredRenderer(next());
        else if (!std::strcmp(argv[i], "--renderer-info")) r.rendererInfo = true;
        else if (!std::strcmp(argv[i], "--fps")) r.targetFps = std::clamp(std::atoi(next()), 30, 120);
        else if (!std::strcmp(argv[i], "--no-vsync")) col::sdl3::setNoVsync(true);
        else if (!std::strcmp(argv[i], "--list-frontends")) {
            std::printf("%s\n", FrontendRegistry::instance().describe().c_str());
            std::exit(0);
        }
    }
    return r;
}
} // namespace

int main(int argc, char** argv) {
    (void)col_frontend_names();   // 强制链入内置前端注册器所在的目标文件
    const CliResult cli = parseArgs(argc, argv);
    const AppOptions& opt = cli.opt;
    App app;
    if (!app.init(opt)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "初始化失败（前端 %s 未注册或 SDL 初始化失败）",
                     opt.frontend.c_str());
        return 1;
    }
    auto* sdl = dynamic_cast<col::sdl3::SDLFrontend*>(app.frontend.get());
    if (cli.rendererInfo && sdl) {
        std::printf("%s\n", sdl->renderer().describe().c_str());
        app.shutdown();
        return 0;
    }

    // ---------- 无头 / 命令行模式 ----------
    if (opt.ticks > 0) {
        app.step(opt.ticks);
        app.present();
        if (!opt.savePath.empty() && !app.sim.save(opt.savePath.c_str()))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "保存失败");
        if (!opt.shotPath.empty() && sdl && !sdl->renderer().saveScreenshot(opt.shotPath.c_str()))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "截图失败");
        std::printf("ticks=%d pop=%d avgHappy=%.1f births=%d deaths=%d tickMs=%.2f\n",
                    opt.ticks, app.sim.stats.pop, app.sim.stats.avgHappy,
                    app.sim.stats.births, app.sim.stats.deaths, app.sim.stats.tickMs);
        std::printf("行为分布:");
        for (size_t k = 0; k < app.sim.stats.behCounts.size(); ++k)
            if (app.sim.stats.behCounts[k]) std::printf(" %s=%d", behName(static_cast<Beh>(k)), app.sim.stats.behCounts[k]);
        std::printf("\n");
        app.shutdown();
        return 0;
    }

    // ---------- 交互模式：时间源属于前端，模拟节奏属于 App ----------
    // SDL3 纳秒单调时钟：与 SDL_Event::timestamp 同一时间域，无需频率换算
    Uint64 prev = SDL_GetTicksNS();
    double fpsAcc = 0; int fpsCnt = 0; float fps = 60;
    // 关 VSync 后需要自己限帧，否则会全速空转烧毁移动端电量
    const Uint64 frameNs = 1000000000ull / static_cast<Uint64>(cli.targetFps);
    while (sdl && sdl->running()) {
        const Uint64 start = SDL_GetTicksNS();
        if (start - prev < frameNs) SDL_DelayPrecise(frameNs - (start - prev));
        const Uint64 now = SDL_GetTicksNS();
        constexpr double kNsToSec = 1e-9;
        const float frameDt = std::min(0.1f,
            static_cast<float>(static_cast<double>(now - prev) * kNsToSec));
        prev = now;
        fpsAcc += frameDt; ++fpsCnt;
        if (fpsAcc >= 0.5) { fps = fpsCnt / fpsAcc; fpsAcc = 0; fpsCnt = 0; }
        app.fps = fps;
        const auto t0 = SDL_GetTicksNS();
        app.pump(frameDt);
        const auto t1 = SDL_GetTicksNS();
        app.frameMs = static_cast<float>(static_cast<double>(t1 - t0) * 1e-6);
    }
    app.shutdown();
    return 0;
}

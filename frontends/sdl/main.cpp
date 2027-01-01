// ============================================================
// main.cpp —— 原生可执行入口：装配插件，跑通用引擎循环
//
// 这里不再有任何模拟/绘制逻辑，只有「选哪个前端 + 循环驱动」。
// ============================================================
#include "SDLFrontend.hpp"
#include <col/App.hpp>
#include <col/Frontend.hpp>
#include <col/capi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

using namespace col;

namespace {
AppOptions parseArgs(int argc, char** argv) {
    AppOptions o;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--seed")) o.seed = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--agents")) o.agents = std::atoi(next());
        else if (!std::strcmp(argv[i], "--ticks")) o.ticks = std::atoi(next());
        else if (!std::strcmp(argv[i], "--headless")) o.headless = true;
        else if (!std::strcmp(argv[i], "--frontend")) o.frontend = next();
        else if (!std::strcmp(argv[i], "--save")) o.savePath = next();
        else if (!std::strcmp(argv[i], "--load")) o.loadPath = next();
        else if (!std::strcmp(argv[i], "--shot")) o.shotPath = next();
        else if (!std::strcmp(argv[i], "--w")) o.w = std::atoi(next());
        else if (!std::strcmp(argv[i], "--h")) o.h = std::atoi(next());
        else if (!std::strcmp(argv[i], "--list-frontends")) {
            std::printf("%s\n", FrontendRegistry::instance().describe().c_str());
            std::exit(0);
        }
    }
    return o;
}
} // namespace

int main(int argc, char** argv) {
    (void)col_frontend_names();   // 强制链入内置前端注册器所在的目标文件
    const AppOptions opt = parseArgs(argc, argv);
    App app;
    if (!app.init(opt)) {
        std::fprintf(stderr, "初始化失败（前端 %s 未注册或 SDL 初始化失败）\n", opt.frontend.c_str());
        return 1;
    }
    auto* sdl = dynamic_cast<SDLFrontend*>(app.frontend.get());

    // ---------- 无头 / 命令行模式 ----------
    if (opt.ticks > 0) {
        app.step(opt.ticks);
        app.present();
        if (!opt.savePath.empty() && !app.sim.save(opt.savePath.c_str()))
            std::fprintf(stderr, "保存失败\n");
        if (!opt.shotPath.empty() && sdl && !sdl->renderer().saveScreenshot(opt.shotPath.c_str()))
            std::fprintf(stderr, "截图失败\n");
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
    Uint64 prev = SDL_GetPerformanceCounter();
    double fpsAcc = 0; int fpsCnt = 0; float fps = 60;
    while (sdl && sdl->running()) {
        const Uint64 now = SDL_GetPerformanceCounter();
        const float frameDt = std::min(0.1f, static_cast<float>(
            static_cast<double>(now - prev) / SDL_GetPerformanceFrequency()));
        prev = now;
        fpsAcc += frameDt; ++fpsCnt;
        if (fpsAcc >= 0.5) { fps = fpsCnt / fpsAcc; fpsAcc = 0; fpsCnt = 0; }
        app.fps = fps;
        const auto t0 = SDL_GetPerformanceCounter();
        app.pump(frameDt);
        const auto t1 = SDL_GetPerformanceCounter();
        app.frameMs = static_cast<float>(
            static_cast<double>(t1 - t0) / SDL_GetPerformanceFrequency() * 1000.0);
    }
    app.shutdown();
    return 0;
}

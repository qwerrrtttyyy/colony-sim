// ============================================================
// dump_frame.cpp —— 把核心帧快照导出为 JSON
//
// 用途：导出离线帧快照，可在不启动后端时驱动浏览器前端，
// 验证「核心 → Frame → JSON → Canvas 插件」这条契约。
// ============================================================
#include <col/App.hpp>
#include <col/Frontend.hpp>
#include <col/capi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace col;

int main(int argc, char** argv) {
    uint64_t seed = 2026;
    int agents = 800, ticks = 600, half = 24;
    const char* out = "frontends/web/frame.json";
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(next(), nullptr, 10);
        else if (!std::strcmp(argv[i], "--agents")) agents = std::atoi(next());
        else if (!std::strcmp(argv[i], "--ticks")) ticks = std::atoi(next());
        else if (!std::strcmp(argv[i], "--half")) half = std::atoi(next());
        else if (!std::strcmp(argv[i], "--out")) out = next();
    }
    // 引用 C API 以确保 WebFrontend 注册器所在 TU 被链入
    (void)col_frontend_names();

    AppOptions o;
    o.seed = seed; o.agents = agents; o.frontend = "web"; o.headless = true;
    App app;
    if (!app.init(o)) { std::fprintf(stderr, "init 失败\n"); return 1; }
    app.push(Command{Cmd::SetViewport, app.sim.world.camp.x, app.sim.world.camp.y, 2, half, half});
    app.poll();
    app.step(ticks);
    const Frame f = app.makeFrame();
    const std::string json = frameToJson(f);

    FILE* fp = std::fopen(out, "wb");
    if (!fp) { std::fprintf(stderr, "无法写入 %s\n", out); return 1; }
    const bool ok = std::fwrite(json.data(), 1, json.size(), fp) == json.size();
    std::fclose(fp);
    app.shutdown();
    if (!ok) { std::fprintf(stderr, "写入失败\n"); return 1; }
    std::printf("帧快照已导出: %s (%zu 字节, %d 精灵, 视口 %d×%d, pop=%d)\n",
                out, json.size(), static_cast<int>(f.sprites.size()),
                f.viewport.w(), f.viewport.h(), f.pop);
    return 0;
}

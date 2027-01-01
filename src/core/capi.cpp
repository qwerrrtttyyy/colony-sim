// ============================================================
// capi.cpp —— WebFrontend 插件（离线 / 嵌入用）+ 稳定 C ABI
//
// WebFrontend 与其它前端对等：poll 收命令、present 消费 Frame，
// 只是它的「画面」是一份 JSON 快照，真正的像素由 JS 插件绘制。
// ============================================================
#include <col/capi.h>
#include <string_view>
#include <col/App.hpp>
#include <col/Frame.hpp>
#include <col/Frontend.hpp>
#include <string>
#include <vector>

namespace col {

class WebFrontend final : public Frontend {
public:
    std::string_view name() const override { return "web"; }
    std::string_view description() const override { return "嵌入宿主 / 离线工具用帧 JSON 输出"; }
    FrontendOutput output() const override { return FrontendOutput::FrameJson; }
    bool init(App&, int, int, bool) override { ready_ = true; return true; }
    void poll(App&, std::vector<Command>& out) override {
        out.insert(out.end(), pending_.begin(), pending_.end());
        pending_.clear();
    }
    void present(App&, const Frame& frame) override {
        lastJson_ = frameToJson(frame);
    }
    void shutdown() override { ready_ = false; pending_.clear(); }
    void invalidate() override { /* JSON 无状态缓存 */ }
    void pushCommand(const Command& c) override { pending_.push_back(c); }
    const std::string& json() const { return lastJson_; }

private:
    bool ready_ = false;
    std::vector<Command> pending_;
    std::string lastJson_;
};

namespace {
COLONY_REGISTER_FRONTEND(g_webFrontend, "web",
    "嵌入宿主 / 离线工具用帧 JSON 输出", FrontendOutput::FrameJson, WebFrontend);

App* g_app = nullptr;
std::string g_names;
}

} // namespace col

using namespace col;

extern "C" {

int col_init(int seed, int agents, const char* frontend) {
    col_shutdown();
    AppOptions o;
    o.seed = seed > 0 ? static_cast<uint64_t>(seed) : 0;
    o.agents = agents > 0 ? agents : 800;
    o.frontend = frontend ? frontend : "web";
    o.headless = true;
    g_app = new App();
    if (!g_app->init(o)) { delete g_app; g_app = nullptr; return 0; }
    g_names = FrontendRegistry::instance().describe();
    return 1;
}

void col_tick(int n) {
    if (!g_app) return;
    g_app->poll();
    g_app->step(n > 0 ? n : 1);
    g_app->present();
}

const char* col_frame_json(void) {
    if (!g_app) return "{}";
    g_app->poll();
    g_app->present();
    const auto* web = dynamic_cast<const WebFrontend*>(g_app->frontend.get());
    return web ? web->json().c_str() : "{}";
}

void col_push_command(int type, float a, float b, int i, int j, int k) {
    if (!g_app || type <= 0 || type >= static_cast<int>(Cmd::COUNT)) return;
    Command c;
    c.type = static_cast<Cmd>(type); c.a = a; c.b = b; c.i = i; c.j = j; c.k = k;
    g_app->push(c);
}

void col_set_view(float camX, float camY, int zoom, int halfW, int halfH) {
    Command c;
    c.type = Cmd::SetViewport; c.a = camX; c.b = camY; c.i = zoom; c.j = halfW; c.k = halfH;
    if (g_app) g_app->push(c);
}

void col_select(float tx, float ty) {
    if (!g_app) return;
    Command c; c.type = Cmd::Select; c.a = tx; c.b = ty;
    g_app->push(c);
}

void col_pan(float dx, float dy) {
    if (!g_app) return;
    Command c; c.type = Cmd::Pan; c.a = dx; c.b = dy;
    g_app->push(c);
}

void col_zoom(int dir) {
    if (!g_app) return;
    g_app->push(Command{dir > 0 ? Cmd::ZoomIn : Cmd::ZoomOut});
}

const char* col_frontend_names(void) {
    if (g_names.empty()) g_names = FrontendRegistry::instance().describe();
    return g_names.c_str();
}

void col_shutdown(void) {
    if (g_app) { g_app->shutdown(); delete g_app; g_app = nullptr; }
}

} // extern "C"

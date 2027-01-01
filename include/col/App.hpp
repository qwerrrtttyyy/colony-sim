#pragma once
// ============================================================
// App.hpp —— 前端无关的引擎外壳
//
// 负责：插件装载、命令归一化执行、固定步长模拟、帧快照分发。
// 前后端结构下，服务端调用 advance()（自走时钟）与 makeFrame(Session)，
// 原生前端仍可走 pump()（本地时间源）。
// ============================================================
#include <col/Sim.hpp>
#include <col/Frame.hpp>
#include <col/Frontend.hpp>
#include <col/Session.hpp>
#include <memory>
#include <string>
#include <vector>

namespace col {

struct AppOptions {
    uint64_t seed = 0;
    int agents = 800;
    int w = 1280, h = 760;
    bool headless = false;
    std::string frontend = "sdl";
    std::string loadPath;
    std::string savePath;
    std::string shotPath;
    int ticks = 0;
    // 服务端模式：只接受白名单命令，路径由服务端配置注入
    bool networkMode = false;
};

class App {
public:
    Sim sim;
    std::unique_ptr<Frontend> frontend;

    bool init(const AppOptions& opt);
    void shutdown();

    // 输入：从前端收集命令并统一执行
    void poll();
    // s 非空时作用于该会话（视口/选中），否则作用于本地全局状态
    void apply(const Command& c, Session* s = nullptr, bool privilegedOverride = false);
    void push(const Command& c);          // 外部（C API / 测试）直接注入

    // 模拟：固定步长
    void pump(float frameDt);            // 本地交互循环用（poll + 跟随 + advance + present）
    void advance(float frameDt);         // 服务端自走时钟：只推进模拟，不 poll / 不 present
    void step(int n);                    // 无头 / 精确推进用

    // 输出
    [[nodiscard]] Frame makeFrame() const;                                  // 本地完整帧
    [[nodiscard]] Frame makeFrame(const Session& s, uint64_t seq) const;   // 按会话出帧（带网络语义）
    void present();
    void refreshTerrain();

    // 视口与展示状态（本地路径）
    void setViewport(const Viewport& vp) { viewport_ = vp; }
    [[nodiscard]] const Viewport& viewport() const { return viewport_; }
    void clampViewport();
    bool showHelp = false, showDebug = false, followSelected = false;
    float fps = 0, frameMs = 0;
    const AppOptions& options() const { return opt_; }
    [[nodiscard]] uint64_t terrainRevision() const { return terrainRevision_; }
    [[nodiscard]] uint64_t tickCount() const { return tickCount_; }
    uint64_t seqCounter() const { return seq_; }

private:
    AppOptions opt_;
    Viewport viewport_;
    float acc_ = 0;
    uint64_t worldGen_ = 0;
    uint64_t terrainRevision_ = 1;
    uint64_t tickCount_ = 0;
    mutable uint64_t seq_ = 0;
    std::shared_ptr<const TerrainSnapshot> terrain_;
    std::vector<Command> injected_;
    // 世界级帧数据按 tick 缓存：多会话共享一次 fillWorldFrame，
    // 每会话只做视口投影（瓦片 + 精灵裁剪），不再重复 meta/dots/log/小地图采样。
    mutable Frame worldCache_;
    mutable uint64_t worldCacheTick_ = UINT64_MAX;
    const Frame& worldFrame() const;
    void doAdvance(float frameDt);
};

} // namespace col

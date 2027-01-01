#pragma once
// ============================================================
// Frontend.hpp —— 前端插件契约 + 注册表
//
// 一个前端 = 输入归一化器(poll) + 帧消费者(present)。
// 核心 App 只认 Frontend 接口，不知道 SDL、Canvas 或 HTTP 的存在。
// ============================================================
#include <col/Frame.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <string_view>

namespace col {

class App;

enum class FrontendOutput : uint8_t {
    Pixels = 0,    // 自己画到窗口/纹理（SDL2）
    FrameJson = 1  // 把帧快照交给宿主（浏览器 / 无头导出）
};

class Frontend {
public:
    virtual ~Frontend() = default;
    [[nodiscard]] virtual std::string_view name() const = 0;
    [[nodiscard]] virtual std::string_view description() const = 0;
    [[nodiscard]] virtual FrontendOutput output() const = 0;
    virtual bool init(App& app, int w, int h, bool headless) = 0;
    // 输入 → 命令队列（由 App::apply 统一执行，两端行为不分叉）
    virtual void poll(App& app, std::vector<Command>& out) = 0;
    // 核心 → 前端：唯一的帧数据出口
    virtual void present(App& app, const Frame& frame) = 0;
    virtual void shutdown() = 0;
    // 换世界 / 载入存档后，前端可重建自己的纹理缓存
    virtual void invalidate() {}
    // App 执行完命令后的通知（截图等前端本地副作用）
    virtual void onCommand(const Command&) {}
    // 可选：前端保存的视口（SDL 由相机推出，Web 由 JS 推入）
    [[nodiscard]] virtual Viewport viewport() const { return Viewport{}; }
    // 可选：外部注入的命令（Web C API 用）
    virtual void pushCommand(const Command&) {}
};

using FrontendFactory = std::unique_ptr<Frontend> (*)();

class FrontendRegistry {
public:
    static FrontendRegistry& instance();
    void add(std::string_view name, std::string_view desc, FrontendOutput out, FrontendFactory f);
    [[nodiscard]] std::unique_ptr<Frontend> create(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] std::string describe() const;   // "sdl:Pixels:...|web:FrameJson:..."

private:
    struct Entry { std::string name, desc; FrontendOutput out; FrontendFactory factory; };
    std::vector<Entry> entries_;
};

// 编译期自动注册辅助
struct FrontendRegistrar {
    FrontendRegistrar(std::string_view name, std::string_view desc, FrontendOutput out, FrontendFactory f) {
        FrontendRegistry::instance().add(name, desc, out, f);
    }
};

#define COLONY_REGISTER_FRONTEND(varname, name, desc, out, cls) \
    static ::col::FrontendRegistrar varname(name, desc, out, \
        []() -> std::unique_ptr<::col::Frontend> { return std::make_unique<cls>(); })

} // namespace col

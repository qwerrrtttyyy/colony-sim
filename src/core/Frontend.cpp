// ============================================================
// Frontend.cpp —— 插件注册表
// ============================================================
#include <col/Frontend.hpp>
#include <algorithm>
#include <ranges>

namespace col {

FrontendRegistry& FrontendRegistry::instance() {
    static FrontendRegistry r;
    return r;
}

void FrontendRegistry::add(std::string_view name, std::string_view desc,
                           FrontendOutput out, FrontendFactory f) {
    if (auto it = std::ranges::find(entries_, name, &Entry::name); it != entries_.end()) {
        *it = Entry{std::string(name), std::string(desc), out, f};
        return;
    }
    entries_.emplace_back(std::string(name), std::string(desc), out, f);
}

std::unique_ptr<Frontend> FrontendRegistry::create(std::string_view name) const {
    const auto it = std::ranges::find(entries_, name, &Entry::name);
    return (it != entries_.end() && it->factory) ? it->factory() : nullptr;
}

std::vector<std::string> FrontendRegistry::names() const {
    std::vector<std::string> v;
    v.reserve(entries_.size());
    for (const auto& e : entries_ | std::views::transform(&Entry::name)) v.push_back(e);
    return v;
}

bool FrontendRegistry::has(std::string_view name) const {
    return std::ranges::find(entries_, name, &Entry::name) != entries_.end();
}

std::string FrontendRegistry::describe() const {
    std::string s;
    for (const auto& e : entries_) {
        if (!s.empty()) s += "|";
        s += e.name + ":" + (e.out == FrontendOutput::Pixels ? "Pixels" : "FrameJson") + ":" + e.desc;
    }
    return s;
}

} // namespace col

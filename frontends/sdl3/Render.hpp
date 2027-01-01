#pragma once
// ============================================================
// Render.hpp —— SDL3 像素前端（Frontend 插件的绘制实现）
//
// 只认 col::Frame，不认 Sim / World；相机、视口、精灵全部来自快照。
// ============================================================
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <col/Frame.hpp>
#include <col/Frontend.hpp>
#include <string>
#include <unordered_map>
#include <vector>
#include "Art.hpp"

namespace col::sdl3 {

class Renderer {
public:
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    Art art;
    TTF_Font* font14 = nullptr;
    TTF_Font* font12 = nullptr;
    int screenW = 1280, screenH = 760;

    // driver 为 SDL3 渲染驱动名（SDL_CreateRenderer 按名选择，nullptr 自动）
    bool init(bool headless, int w, int h, const char* driver = nullptr, bool vsync = true);
    // SDL3 属性系统 / 驱动枚举的诊断信息
    std::string describe() const;
    void shutdown();
    void invalidate();
    void draw(const Frame& f);
    Vec2 screenToTile(int mx, int my, const Frame& f) const;
    bool saveScreenshot(const char* path);

private:
    static constexpr int CW = WORLD_W / CHUNK, CH = WORLD_H / CHUNK;
    static constexpr int CTX_W = 512, CTX_H = 300;
    struct ChunkTex { SDL_Texture* tex = nullptr; const void* src = nullptr; };
    std::vector<ChunkTex> chunks_;
    SDL_Texture* minimap_ = nullptr;
    const void* minimapSrc_ = nullptr;
    std::unordered_map<std::string, SDL_Texture*> textCache_;

    float isoCamX(const Frame& f) const { return (f.viewport.camX - f.viewport.camY) * (TILE_W / 2); }
    float isoCamY(const Frame& f) const { return (f.viewport.camX + f.viewport.camY) * (TILE_H / 2); }
    void worldToScreen(const Frame& f, float isoX, float isoY, float& sx, float& sy) const {
        sx = (isoX - isoCamX(f)) * f.viewport.zoom + screenW / 2.f;
        sy = (isoY - isoCamY(f)) * f.viewport.zoom + screenH / 2.f;
    }
    void entityScreen(const Frame& f, float x, float y, int elev, float& sx, float& sy) const {
        worldToScreen(f, (x - y) * (TILE_W / 2),
                      (x + y) * (TILE_H / 2) + TILE_H / 2.f - elev * ELEV_PX, sx, sy);
    }
    void rebuildChunk(const Frame& f, int ci);
    void rebuildMinimap(const Frame& f);
    void clearTextCache();
    void text(TTF_Font* f, const char* s, int x, int y, SDL_Color c, bool shadow = true);
    void bar(int x, int y, int w, int h, float v01, SDL_Color c, const char* label);
};

} // namespace col::sdl3

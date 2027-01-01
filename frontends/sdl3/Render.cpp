// ============================================================
// Render.cpp —— SDL3 像素前端：消费 Frame 快照
// ============================================================
#include "Render.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <limits>

namespace col::sdl3 {

namespace {
constexpr int TREE_W = 22, TREE_H = 28;
constexpr int BUSH_W = 16, BUSH_H = 12;
constexpr int STONE_W = 16, STONE_H = 11;
constexpr int HUT_W = 28, HUT_H = 26;
constexpr int FIRE_W = 16, FIRE_H = 14;
constexpr int AG_W = 10, AG_H = 16;

inline SDL_FRect fr(float x, float y, float w, float h) {
    return SDL_FRect{x, y, w, h};
}

SDL_Color c(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return {r, g, b, a}; }

uint32_t minimapColor(uint8_t b) {
    switch (static_cast<Biome>(b)) {
        case Biome::DeepWater: return 0x16305c;
        case Biome::Water:     return 0x2a5fa8;
        case Biome::Sand:      return 0xd0b870;
        case Biome::Grass:     return 0x55923a;
        case Biome::Forest:    return 0x3f7a2c;
        case Biome::Hill:      return 0x7a8648;
        case Biome::Mountain:  return 0x8a8a92;
        default:               return 0xe8eef2;
    }
}

struct SprSize { int w, h; };
SprSize sprSize(SprKind k) {
    switch (k) {
        case SprKind::TreeA: case SprKind::TreeB: return {TREE_W, TREE_H};
        case SprKind::BushRipe: case SprKind::BushEmpty: return {BUSH_W, BUSH_H};
        case SprKind::Stone: return {STONE_W, STONE_H};
        case SprKind::Hut: return {HUT_W, HUT_H};
        case SprKind::FireA: case SprKind::FireB: return {FIRE_W, FIRE_H};
        default: return {AG_W, AG_H};
    }
}
} // namespace

bool Renderer::init(bool headless, int w, int h, const char* driver, bool vsync) {
    screenW = w; screenH = h;
    SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE;
    if (!headless) flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    win = SDL_CreateWindow("殖民地 · Colony Sim (C++20 + SDL3)", w, h, flags);
    if (!win) return false;
    // SDL3 用「驱动名」而非 SDL2 的 index 选择渲染后端；nullptr 为自动选择
    ren = SDL_CreateRenderer(win, driver);
    if (!ren && driver) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "渲染驱动 %s 不可用，回退自动选择: %s",
                    driver, SDL_GetError());
        ren = SDL_CreateRenderer(win, nullptr);
    }
    if (!ren) ren = SDL_CreateRenderer(win, "software");
    if (!ren) return false;
    // VSync 会把帧率锁在屏幕刷新率（多数手机 60Hz）；--no-vsync 解锁到目标帧率
    SDL_SetRenderVSync(ren, vsync ? 1 : 0);
    // SDL3 默认纹理缩放是 LINEAR（SDL2 是 NEAREST），会把像素风糊掉。
    // 3.4+ 用渲染器级默认值一次覆盖所有新建纹理；3.2 则在各创建点逐个设置。
#if SDL_VERSION_ATLEAST(3, 4, 0)
    if (SDL_GetVersion() >= SDL_VERSIONNUM(3, 4, 0))
        SDL_SetDefaultTextureScaleMode(ren, SDL_SCALEMODE_PIXELART);
#endif
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    if (!art.init(ren)) return false;

    if (TTF_Init()) {
        const char* paths[] = {
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "C:/Windows/Fonts/msyh.ttc",
            "/System/Library/Fonts/PingFang.ttc",
        };
        for (const char* p : paths) {
            font14 = TTF_OpenFont(p, 16.f);
            if (font14) { font12 = TTF_OpenFont(p, 13.f); break; }
        }
    }
    chunks_.resize(CW * CH);
    minimap_ = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, 128, 128);
    SDL_SetTextureScaleMode(minimap_, pixelArtScaleMode());
    SDL_SetTextureBlendMode(minimap_, SDL_BLENDMODE_BLEND);
    return true;
}

void Renderer::clearTextCache() {
    for (auto& [k, t] : textCache_) if (t) SDL_DestroyTexture(t);
    textCache_.clear();
}

void Renderer::invalidate() {
    for (auto& ct : chunks_) ct.src = nullptr;
    minimapSrc_ = nullptr;
}

void Renderer::shutdown() {
    for (auto& ct : chunks_) if (ct.tex) SDL_DestroyTexture(ct.tex);
    if (minimap_) SDL_DestroyTexture(minimap_);
    clearTextCache();
    art.destroy();
    if (font14) TTF_CloseFont(font14);
    if (font12) TTF_CloseFont(font12);
    TTF_Quit();
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
}

Vec2 Renderer::screenToTile(int mx, int my, const Frame& f) const {
    const float ix = (mx - screenW / 2.f) / f.viewport.zoom + isoCamX(f);
    const float iy = (my - screenH / 2.f) / f.viewport.zoom + isoCamY(f);
    return {ix / TILE_W + iy / TILE_H, iy / TILE_H - ix / TILE_W};
}

void Renderer::rebuildChunk(const Frame& f, int ci) {
    auto& ct = chunks_[ci];
    if (!f.terrain) return;
    if (!ct.tex) {
        ct.tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, CTX_W, CTX_H);
        SDL_SetTextureScaleMode(ct.tex, pixelArtScaleMode());
        SDL_SetTextureBlendMode(ct.tex, SDL_BLENDMODE_BLEND);
    }
    SDL_SetRenderTarget(ren, ct.tex);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    const int cx = ci % CW, cy = ci / CW;
    for (int sum = 0; sum <= 30; ++sum) {
        for (int lx = std::max(0, sum - 15); lx <= std::min(15, sum); ++lx) {
            const int ly = sum - lx;
            const int gx = cx * CHUNK + lx, gy = cy * CHUNK + ly;
            if (!inWorld(gx, gy)) continue;
            const int t = tileIdx(gx, gy);
            const auto b = static_cast<Biome>(f.terrain->biome[t]);
            const int e = f.terrain->elev[t];
            const int variant = (gx * 7 + gy * 13) & 1;
            SDL_Texture* tt = art.tileTex(b, e, variant);
            const int localX = (lx - ly) * (TILE_W / 2) + 256 - TILE_W / 2;
            const int localY = (lx + ly) * (TILE_H / 2) + 24 - e * ELEV_PX;
            SDL_FRect dst = fr(localX, localY, TILE_W, TILE_H + e * ELEV_PX + 1);
            SDL_RenderTexture(ren, tt, nullptr, &dst);
        }
    }
    SDL_SetRenderTarget(ren, nullptr);
    ct.src = f.terrain.get();
}

void Renderer::rebuildMinimap(const Frame& f) {
    if (f.minimap.size() < 128 * 128) return;
    SDL_SetRenderTarget(ren, minimap_);
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            const uint32_t mc = minimapColor(f.minimap[y * 128 + x]);
            SDL_SetRenderDrawColor(ren, (mc >> 16) & 255, (mc >> 8) & 255, mc & 255, 255);
            SDL_RenderPoint(ren, x, y);
        }
    }
    SDL_SetRenderTarget(ren, nullptr);
    minimapSrc_ = f.terrain.get();
}

void Renderer::text(TTF_Font* f, const char* s, int x, int y, SDL_Color col, bool shadow) {
    if (!f || !s || !*s) return;
    std::string key = (f == font14 ? "A|" : "B|");
    key += std::to_string(col.r) + "," + std::to_string(col.g) + "," + std::to_string(col.b) + "|";
    key += s;
    auto it = textCache_.find(key);
    SDL_Texture* t = nullptr;
    if (it == textCache_.end()) {
        if (textCache_.size() >= 768) clearTextCache();
        SDL_Surface* sf = TTF_RenderText_Blended(f, s, 0, col);
        if (!sf) return;
        t = SDL_CreateTextureFromSurface(ren, sf);
        SDL_SetTextureScaleMode(t, pixelArtScaleMode());
        SDL_DestroySurface(sf);
        if (!t) return;
        textCache_.emplace(std::move(key), t);
    } else t = it->second;
    int w = 0, h = 0;
    float fw = 0, fh = 0;
    SDL_GetTextureSize(t, &fw, &fh);
    w = static_cast<int>(fw); h = static_cast<int>(fh);
    if (shadow) {
        SDL_SetTextureColorModFloat(t, 0.f, 0.f, 0.f);
        SDL_SetTextureAlphaModFloat(t, 180.f / 255.f);
        SDL_FRect d = fr(x + 1, y + 1, w, h);
        SDL_RenderTexture(ren, t, nullptr, &d);
        SDL_SetTextureColorModFloat(t, 1.f, 1.f, 1.f);
        SDL_SetTextureAlphaModFloat(t, 1.f);
    }
    SDL_FRect d = fr(x, y, w, h);
    SDL_RenderTexture(ren, t, nullptr, &d);
}

void Renderer::bar(int x, int y, int w, int h, float v01, SDL_Color col, const char* label) {
    SDL_FRect track = fr(x, y, w, h);
    SDL_SetRenderDrawColor(ren, 30, 32, 40, 230);
    SDL_RenderFillRect(ren, &track);
    SDL_FRect fill = fr(x, y, static_cast<int>(w * clampf(v01, 0, 1)), h);
    SDL_SetRenderDrawColor(ren, col.r, col.g, col.b, 255);
    SDL_RenderFillRect(ren, &fill);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s %.0f", label, v01 * 100);
    text(font12, buf, x + 4, y - 1, c(235, 235, 235));
}

std::string Renderer::describe() const {
    if (!ren) return "渲染器未初始化";
    const char* name = SDL_GetRendererName(ren);
    const SDL_PropertiesID props = SDL_GetRendererProperties(ren);
    const char* pname = SDL_GetStringProperty(props, SDL_PROP_RENDERER_NAME_STRING,
                                             name ? name : "?");
    const Sint64 vsync = SDL_GetNumberProperty(props, SDL_PROP_RENDERER_VSYNC_NUMBER, -1);
    const Sint64 maxTex = SDL_GetNumberProperty(props, SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
    int actualVsync = -1;
    SDL_GetRenderVSync(ren, &actualVsync);
    const int ver = SDL_GetVersion();
    SDL_ScaleMode defaultScale = SDL_SCALEMODE_INVALID;
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_GetDefaultTextureScaleMode(ren, &defaultScale);
#endif
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "SDL 运行时 %d.%d.%d · 渲染器 %s · VSync %lld(设定 %d) · 最大纹理 %lld\n"
                  "缩放模式 %s · 可用渲染驱动 %d:",
                  SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver),
                  SDL_VERSIONNUM_MICRO(ver), pname,
                  static_cast<long long>(vsync), actualVsync, static_cast<long long>(maxTex),
                  pixelArtScaleMode() == SDL_SCALEMODE_NEAREST ? "NEAREST" : "PIXELART",
                  SDL_GetNumRenderDrivers());
    std::string out(buf);
    if (defaultScale != SDL_SCALEMODE_INVALID)
        out += " · 渲染器默认 " + std::string(
            defaultScale == SDL_SCALEMODE_PIXELART ? "PIXELART" :
            defaultScale == SDL_SCALEMODE_NEAREST ? "NEAREST" : "LINEAR");
    for (int i = 0, nd = SDL_GetNumRenderDrivers(); i < nd; ++i) {
        const char* d = SDL_GetRenderDriver(i);
        out += " ";
        out += (d ? d : "?");
        if (d && name && std::strcmp(d, name) == 0) out += "(当前)";
    }
    return out;
}

bool Renderer::saveScreenshot(const char* path) {
    SDL_Surface* s = SDL_RenderReadPixels(ren, nullptr);
    if (!s) return false;
    const bool ok = SDL_SaveBMP(s, path);
    SDL_DestroySurface(s);
    return ok;
}

// ---------- 主绘制 ----------
void Renderer::draw(const Frame& f) {
    SDL_GetCurrentRenderOutputSize(ren, &screenW, &screenH);
    SDL_SetRenderDrawColor(ren, 12, 16, 28, 255);
    SDL_RenderClear(ren);

    const auto& vp = f.viewport;
    const int x0 = vp.x0, y0 = vp.y0, x1 = vp.x1, y1 = vp.y1;
    const int zoom = vp.zoom;

    // 1) 地形区块（静态地形快照烘焙，仅换地形时重建）
    const int gx0 = x0 / CHUNK, gy0 = y0 / CHUNK, gx1 = x1 / CHUNK, gy1 = y1 / CHUNK;
    for (int sum = gx0 + gy0; sum <= gx1 + gy1; ++sum) {
        for (int cx = std::max(gx0, sum - gy1); cx <= std::min(gx1, sum - gy0); ++cx) {
            const int cy = sum - cx;
            const int ci = cy * CW + cx;
            if (ci < 0 || ci >= static_cast<int>(chunks_.size())) continue;
            auto& ct = chunks_[ci];
            if (!ct.tex || ct.src != f.terrain.get()) rebuildChunk(f, ci);
            float sx, sy;
            worldToScreen(f, (cx * CHUNK - cy * CHUNK) * (TILE_W / 2) - TILE_W / 2,
                          (cx * CHUNK + cy * CHUNK) * (TILE_H / 2), sx, sy);
            SDL_FRect dst = fr(static_cast<int>(sx - 240 * zoom), static_cast<int>(sy - 24 * zoom),
                         CTX_W * zoom, CTX_H * zoom);
            SDL_RenderTexture(ren, ct.tex, nullptr, &dst);
        }
    }

    // 2) 选中环（地面层）
    if (f.selected >= 0) {
        for (const auto& s : f.sprites) {
            if (s.id != f.selected) continue;
            const int ex = static_cast<int>(s.x), ey = static_cast<int>(s.y);
            int e = 0;
            if (f.terrain && inWorld(ex, ey)) e = f.terrain->elev[tileIdx(ex, ey)];
            float sx, sy;
            entityScreen(f, s.x, s.y, e, sx, sy);
            SDL_FRect d = fr(static_cast<int>(sx - 17 * zoom), static_cast<int>(sy - 9 * zoom), 34 * zoom, 18 * zoom);
            SDL_RenderTexture(ren, art.ring, nullptr, &d);
            break;
        }
    }

    // 3) 精灵（已由核心按 key 排序）
    auto cull = [&](float sx, float sy) {
        return sx > -60 && sy > -80 && sx < screenW + 60 && sy < screenH + 80;
    };
    for (const auto& s : f.sprites) {
        int e = 0;
        const int ex = static_cast<int>(s.x), ey = static_cast<int>(s.y);
        if (f.terrain && inWorld(ex, ey)) e = f.terrain->elev[tileIdx(ex, ey)];
        float sx, sy;
        entityScreen(f, s.x, s.y, e, sx, sy);
        if (!cull(sx, sy)) continue;
        SDL_Texture* tex = nullptr;
        switch (s.kind) {
            case SprKind::TreeA: tex = art.tree[0]; break;
            case SprKind::TreeB: tex = art.tree[1]; break;
            case SprKind::BushRipe: tex = art.bushRipe; break;
            case SprKind::BushEmpty: tex = art.bushEmpty; break;
            case SprKind::Stone: tex = art.stone; break;
            case SprKind::Hut: tex = art.hut; break;
            case SprKind::FireA: tex = art.fire[0]; break;
            case SprKind::FireB: tex = art.fire[1]; break;
            case SprKind::Agent: {
                const int v = s.variant;
                const int model = (v / 6) % 8, facing = (v / 2) % 3, fr = v % 2;
                tex = art.agent[model][facing][fr];
                break;
            }
            default: break;
        }
        if (!tex) continue;
        const auto sz = sprSize(s.kind);
        if (s.shadow) {
            SDL_FRect sh = fr(static_cast<int>(sx - 7 * zoom), static_cast<int>(sy - 2 * zoom), 14 * zoom, 5 * zoom);
            SDL_RenderTexture(ren, art.shadow, nullptr, &sh);
        }
        SDL_FRect d = fr(static_cast<int>(sx - sz.w / 2.f * zoom), static_cast<int>(sy - sz.h * zoom),
                   sz.w * zoom, sz.h * zoom);
        if (s.flip & SPR_FLIP_MASK) SDL_RenderTextureRotated(ren, tex, nullptr, &d, 0, nullptr, SDL_FLIP_HORIZONTAL);
        else SDL_RenderTexture(ren, tex, nullptr, &d);
        if (s.flip & SPR_FLIP_ELDER) {
            SDL_FRect e = fr(static_cast<int>(sx - 5 * zoom), static_cast<int>(sy - 16 * zoom), 8 * zoom, 16 * zoom);
            SDL_RenderTexture(ren, art.elderMark, nullptr, &e);
        }
        if (s.overlay == 1) {
            SDL_FRect z = fr(static_cast<int>(sx + 3 * zoom), static_cast<int>(sy - 22 * zoom), 8 * zoom, 8 * zoom);
            SDL_RenderTexture(ren, art.zzz, nullptr, &z);
        } else if (s.overlay == 2) {
            SDL_FRect z = fr(static_cast<int>(sx + 3 * zoom), static_cast<int>(sy - 23 * zoom), 12 * zoom, 9 * zoom);
            SDL_RenderTexture(ren, art.bubble, nullptr, &z);
        } else if (s.overlay == 3) {
            SDL_FRect z = fr(static_cast<int>(sx + 3 * zoom), static_cast<int>(sy - 26 * zoom), 12 * zoom, 9 * zoom);
            SDL_RenderTexture(ren, art.council, nullptr, &z);
        }
    }

    // 4) 昼夜遮罩 + 篝火光照
    if (f.nightAlpha > 0.01f) {
        SDL_SetRenderDrawColorFloat(ren, 8.f / 255, 12.f / 255, 40.f / 255, f.nightAlpha * (150.f / 255));
        SDL_RenderFillRect(ren, nullptr);
        float sx, sy;
        entityScreen(f, vp.camX + 0.5f, vp.camY + 0.5f,
                     f.terrain ? f.terrain->elev[tileIdx(static_cast<int>(vp.camX), static_cast<int>(vp.camY))] : 0,
                     sx, sy);
        SDL_SetTextureBlendMode(art.glow, SDL_BLENDMODE_ADD);
        SDL_SetTextureAlphaModFloat(art.glow, f.nightAlpha);
        const int gs = 220 * zoom;
        SDL_FRect gd = fr(static_cast<int>(sx - gs / 2), static_cast<int>(sy - gs / 2), gs, gs);
        SDL_RenderTexture(ren, art.glow, nullptr, &gd);
        SDL_SetTextureAlphaModFloat(art.glow, 1.f);
        SDL_SetTextureBlendMode(art.glow, SDL_BLENDMODE_BLEND);
    }

    // 5) 小地图
    if (minimapSrc_ != f.terrain.get() || !minimap_) rebuildMinimap(f);
    const int mmX = screenW - 140, mmY = 44;
    SDL_FRect md = fr(mmX, mmY, 128, 128);
    SDL_RenderTexture(ren, minimap_, nullptr, &md);
    SDL_SetRenderDrawColor(ren, 200, 200, 210, 180);
    SDL_RenderRect(ren, &md);
    SDL_SetRenderDrawColor(ren, 255, 240, 120, 220);
    for (const auto& [ax, ay] : f.agentDots)
        SDL_RenderPoint(ren, mmX + static_cast<int>(ax / 2), mmY + static_cast<int>(ay / 2));
    SDL_FRect camR = fr(mmX + x0 / 2, mmY + y0 / 2, std::max(2, (x1 - x0) / 2), std::max(2, (y1 - y0) / 2));
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 200);
    SDL_RenderRect(ren, &camR);

    // 6) HUD
    SDL_SetRenderDrawColor(ren, 14, 16, 22, 215);
    SDL_FRect top = fr(0, 0, screenW, 32);
    SDL_RenderFillRect(ren, &top);
    char buf[256];
    std::snprintf(buf, sizeof(buf), "人口 %d · 第%d天 %s · 食物 %d  木材 %d  石料 %d · 幸福 %.0f%% · 速度 ×%d%s",
                  f.pop, f.day, f.clock.c_str(), f.food, f.wood, f.stone,
                  f.avgHappy, f.speedMul, f.paused ? " · 已暂停" : "");
    text(font14, buf, 12, 7, c(235, 235, 240));
    text(font12, "H 帮助 · F5 保存 · F9 载入 · N 新世界", screenW - 300, 9, c(160, 165, 180));

    if (f.selectedView.valid) {
        SDL_SetRenderDrawColor(ren, 14, 16, 22, 225);
        SDL_FRect panel = fr(12, screenH - 196, 252, 184);
        SDL_RenderFillRect(ren, &panel);
        SDL_SetRenderDrawColor(ren, 90, 95, 110, 255);
        SDL_RenderRect(ren, &panel);
        text(font14, f.selectedView.title.c_str(), 24, screenH - 190, c(255, 230, 120));
        text(font12, f.selectedView.subtitle.c_str(), 24, screenH - 168, c(170, 175, 190));
        static constexpr SDL_Color bc[5] = {
            {230,150,50,255}, {70,150,230,255}, {160,120,220,255}, {90,200,90,255}, {240,200,60,255}};
        static constexpr const char* bl[5] = {"饥饿", "口渴", "疲劳", "健康", "幸福"};
        for (int k = 0; k < 5; ++k)
            bar(24, screenH - 146 + k * 24, 224, 12, f.selectedView.bars[k], bc[k], bl[k]);
        text(font12, "F 跟随 · Esc 取消", 24, screenH - 28, c(140, 145, 160));
    }

    int ly = screenH - 14;
    for (auto it = f.log.rbegin(); it != f.log.rend(); ++it) {
        text(font12, it->c_str(), screenW - 12 - 360, ly, c(210, 212, 220));
        ly -= 18;
        if (ly < screenH - 110) break;
    }

    if (f.showDebug) {
        std::snprintf(buf, sizeof(buf),
                      "FPS %.0f · 帧 %.2fms · 模拟 %.2fms/tick\n人口 %d · AI评估 %d/tick · 寻路队列 %zu · 扩展累计 %lld\n相机 (%.0f,%.0f) ×%d",
                      f.fps, f.frameMs, f.tickMs, f.pop, f.evals, f.pathQueue,
                      f.expansions, vp.camX, vp.camY, zoom);
        char* line = std::strtok(buf, "\n");
        int dy = 40;
        while (line) { text(font12, line, 12, dy, c(140, 230, 140)); dy += 16; line = std::strtok(nullptr, "\n"); }
    }

    if (f.paused) text(font14, "‖ 已暂停 —— 空格继续", screenW / 2 - 90, 44, c(255, 230, 120));

    if (f.showHelp) {
        SDL_SetRenderDrawColor(ren, 10, 12, 18, 235);
        SDL_FRect hp = fr(screenW / 2 - 280, screenH / 2 - 210, 560, 420);
        SDL_RenderFillRect(ren, &hp);
        SDL_SetRenderDrawColor(ren, 120, 125, 140, 255);
        SDL_RenderRect(ren, &hp);
        text(font14, "操作说明", screenW / 2 - 36, screenH / 2 - 196, c(255, 230, 120));
        const char* lines[] = {
            "WASD / 方向键 —— 平移视角        鼠标中键拖拽 —— 平移",
            "+ / - / 滚轮 —— 缩放（×1 / ×2）",
            "左键 —— 选择居民        F —— 跟随选中居民",
            "空格 —— 暂停 / 继续        1 / 2 / 3 —— 速度 ×1 ×2 ×4",
            "F5 —— 保存世界        F9 —— 载入世界",
            "N —— 生成新世界（随机种子）",
            "F3 —— 调试信息        F12 —— 截图(BMP)",
            "H —— 关闭本帮助        Esc —— 取消选中 / 关闭面板",
            "",
            "居民拥有饥饿 / 口渴 / 疲劳 / 健康 / 幸福五项需求，",
            "由效用 AI 驱动 13 种行为：采果、存粮、饮水、睡眠、",
            "社交、伐木、采石、建屋、钓鱼、养伤、闲逛……",
            "夜晚降临他们会回家睡觉；食物充足、心情好时人口增长。",
        };
        for (int i = 0; i < 13; ++i)
            text(font12, lines[i], screenW / 2 - 256, screenH / 2 - 164 + i * 26, c(220, 222, 230));
    }

    SDL_RenderPresent(ren);
}

} // namespace col

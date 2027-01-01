#pragma once
// ============================================================
// Art.hpp —— 程序化像素美术（零外部资源，全部代码绘制）
// ============================================================
#include <SDL3/SDL.h>
#include <col/Common.hpp>

namespace col::sdl3 {

// SDL 3.4.0 起提供像素美术专用缩放；按「运行时链接版本」门控，旧版回退 NEAREST
SDL_ScaleMode pixelArtScaleMode();

struct Art {
    SDL_Renderer* ren = nullptr;
    // 地形瓦片：((biome*4+elev)*2+variant)，含海拔侧壁
    std::vector<SDL_Texture*> tiles;
    SDL_Texture* tree[2]{};
    SDL_Texture* bushRipe = nullptr;
    SDL_Texture* bushEmpty = nullptr;
    SDL_Texture* stone = nullptr;
    SDL_Texture* hut = nullptr;
    SDL_Texture* fire[2]{};
    SDL_Texture* agent[8][3][2]{};   // [外观模型][朝向 front/back/side][帧]
    SDL_Texture* shadow = nullptr;
    SDL_Texture* ring = nullptr;
    SDL_Texture* zzz = nullptr;
    SDL_Texture* bubble = nullptr;
    SDL_Texture* council = nullptr;   // 议事气泡
    SDL_Texture* elderMark = nullptr; // 年长外观叠加（白发 / 拐杖）
    SDL_Texture* glow = nullptr;

    bool init(SDL_Renderer* r);
    void destroy();
    SDL_Texture* tileTex(Biome b, int elev, int variant) const {
        return tiles[(static_cast<int>(b) * 4 + elev) * 2 + variant];
    }
};

} // namespace col

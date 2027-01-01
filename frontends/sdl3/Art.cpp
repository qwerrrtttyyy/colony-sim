// ============================================================
// Art.cpp —— 像素纹理生成
// ============================================================
#include "Art.hpp"
#include <cstring>

namespace col::sdl3 {

// 像素美术专用缩放（SDL 3.4.0+）：放大时保留硬边缘、避免 NEAREST 的采样抖动。
// 编译期用 SDL_VERSION_ATLEAST 保证 3.2 头文件也能编；运行期用 SDL_GetVersion
// 保证动态链接到较旧 SDL3 时安全回退。
SDL_ScaleMode pixelArtScaleMode() {
#if SDL_VERSION_ATLEAST(3, 4, 0)
    if (SDL_GetVersion() >= SDL_VERSIONNUM(3, 4, 0)) return SDL_SCALEMODE_PIXELART;
#endif
    return SDL_SCALEMODE_NEAREST;
}

namespace {

struct Pix {
    SDL_Surface* s;
    int w, h;
    explicit Pix(int w_, int h_) : w(w_), h(h_) {
        s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
        std::memset(s->pixels, 0, static_cast<size_t>(w) * h * 4);
    }
    ~Pix() { SDL_DestroySurface(s); }
    void set(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        auto* p = static_cast<uint8_t*>(s->pixels) + (y * s->pitch + x * 4);
        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
    }
    void rect(int x0, int y0, int rw, int rh, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        for (int y = y0; y < y0 + rh; ++y) for (int x = x0; x < x0 + rw; ++x) set(x, y, r, g, b, a);
    }
    void set(int x, int y, uint32_t c, uint8_t a = 255) {
        set(x, y, static_cast<uint8_t>((c >> 16) & 255), static_cast<uint8_t>((c >> 8) & 255),
            static_cast<uint8_t>(c & 255), a);
    }
    void rect(int x0, int y0, int rw, int rh, uint32_t c, uint8_t a = 255) {
        for (int y = y0; y < y0 + rh; ++y) for (int x = x0; x < x0 + rw; ++x) set(x, y, c, a);
    }
    SDL_Texture* tex(SDL_Renderer* ren) {
        SDL_Texture* t = SDL_CreateTextureFromSurface(ren, s);
        SDL_SetTextureScaleMode(t, pixelArtScaleMode());
        return t;
    }
};

uint32_t mixc(uint32_t c, float k) {
    const int r = std::min(255, static_cast<int>(((c >> 16) & 255) * k));
    const int g = std::min(255, static_cast<int>(((c >> 8) & 255) * k));
    const int b = std::min(255, static_cast<int>((c & 255) * k));
    return (r << 16) | (g << 8) | b;
}
void putc(Pix& p, int x, int y, uint32_t c, uint8_t a = 255) {
    p.set(x, y, (c >> 16) & 255, (c >> 8) & 255, c & 255, a);
}

// 菱形顶面 + 海拔侧壁
SDL_Texture* makeTile(SDL_Renderer* ren, Biome b, int elev, int variant) {
    const int skirt = elev * ELEV_PX;
    Pix p(TILE_W, TILE_H + skirt + 1);
    Rng rng((static_cast<uint64_t>(b) * 977 + elev * 131 + variant * 7 + 11));
    uint32_t top;
    switch (b) {
        case Biome::DeepWater: top = 0x1c3f74; break;
        case Biome::Water:     top = 0x2f6cb8; break;
        case Biome::Sand:      top = 0xd9c47e; break;
        case Biome::Grass:     top = 0x5da23f; break;
        case Biome::Forest:    top = 0x4d8c33; break;
        case Biome::Hill:      top = 0x82904e; break;
        case Biome::Mountain:  top = 0x8e8e96; break;
        default:               top = 0xe9eff3; break;
    }
    // 顶面菱形
    for (int y = 0; y < TILE_H; ++y) {
        for (int x = 0; x < TILE_W; ++x) {
            const float dx = std::abs(x - 15.5f) / 16.f, dy = std::abs(y - 7.5f) / 8.f;
            if (dx + dy > 1.f) continue;
            float k = 0.92f + rng.f01() * 0.16f;
            if (isWater(b) && rng.f01() < 0.06f) k += 0.18f;      // 水面波光
            if (b == Biome::Grass && rng.f01() < 0.05f) k -= 0.14f; // 草斑
            putc(p, x, y, mixc(top, k));
        }
    }
    // 侧壁（左亮右暗）：仅在海拔>=2 时绘制，避免平地上出现网格纹
    if (skirt > 0 && elev >= 2) {
        uint32_t side = (b == Biome::Mountain || b == Biome::Snow || b == Biome::Hill)
            ? mixc(top, 0.7f) : 0x6b4a2f;
        for (int y = 0; y < skirt; ++y) {
            for (int x = 0; x < TILE_W; ++x) {
                const float dx = std::abs(x - 15.5f) / 16.f;
                // 菱形下半轮廓向下挤出
                const float edge = 1.f - dx;           // 0..1
                const int topY = static_cast<int>(8 + edge * 8);
                if (y + TILE_H - 8 < topY - 8) continue;
                const bool left = x < 16;
                float k = (left ? 0.66f : 0.55f) * (0.9f + rng.f01() * 0.2f);
                putc(p, x, TILE_H - 8 + y + static_cast<int>(edge * 8) - 8 + 8, mixc(side, k));
            }
        }
    }
    return p.tex(ren);
}

SDL_Texture* makeTree(SDL_Renderer* ren, int variant) {
    Pix p(22, 28);
    Rng rng(500 + variant);
    p.rect(9, 19, 4, 9, 0x6b4a2f);
    p.rect(9, 19, 1, 9, 0x553a24);
    if (variant == 0) { // 阔叶
        for (int y = 1; y < 21; ++y) {
            for (int x = 1; x < 21; ++x) {
                const float dx = (x - 10.5f) / 9.5f, dy = (y - 10.f) / 9.5f;
                if (dx * dx + dy * dy > 1.f) continue;
                if (rng.f01() < 0.1f) continue;
                const float k = 0.8f + rng.f01() * 0.4f - dy * 0.15f;
                putc(p, x, y, mixc(0x3f7d2a, k));
            }
        }
    } else { // 针叶
        for (int layer = 0; layer < 4; ++layer) {
            const int y0 = 1 + layer * 5, half = 3 + layer * 2;
            for (int y = y0; y < y0 + 6; ++y)
                for (int x = 11 - half; x <= 10 + half; ++x) {
                    if (std::abs(x - 10.5f) > half - (y - y0) * 0.3f) continue;
                    putc(p, x, y, mixc(0x2f6b30, 0.8f + rng.f01() * 0.35f));
                }
        }
    }
    return p.tex(ren);
}

SDL_Texture* makeBush(SDL_Renderer* ren, bool ripe) {
    Pix p(16, 12);
    Rng rng(ripe ? 77 : 78);
    for (int y = 2; y < 11; ++y)
        for (int x = 1; x < 15; ++x) {
            const float dx = (x - 7.5f) / 7.f, dy = (y - 7.f) / 4.5f;
            if (dx * dx + dy * dy > 1.f) continue;
            putc(p, x, y, mixc(0x4c8a36, 0.8f + rng.f01() * 0.35f));
        }
    if (ripe) for (auto [x, y] : std::array<std::pair<int, int>, 6>{{{4,5},{9,4},{12,7},{6,8},{10,9},{3,8}}})
        putc(p, x, y, 0xd83a3a);
    return p.tex(ren);
}

SDL_Texture* makeStone(SDL_Renderer* ren) {
    Pix p(16, 11);
    Rng rng(91);
    for (auto [cx, cy, r] : std::array<std::tuple<int, int, int>, 3>{{{5,7,4},{11,7,3},{8,4,3}}}) {
        for (int y = cy - r; y <= cy + r; ++y)
            for (int x = cx - r; x <= cx + r; ++x) {
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
                putc(p, x, y, mixc(0x8f8f96, 0.75f + rng.f01() * 0.4f));
            }
    }
    putc(p, 6, 4, 0xc9c9cf); putc(p, 7, 4, 0xc9c9cf);
    return p.tex(ren);
}

SDL_Texture* makeHut(SDL_Renderer* ren) {
    Pix p(28, 26);
    Rng rng(31);
    // 墙
    for (int y = 11; y < 26; ++y)
        for (int x = 3; x < 25; ++x)
            putc(p, x, y, mixc(0x8a6238, (y % 4 == 0 ? 0.72f : 0.9f) + rng.f01() * 0.12f));
    // 屋顶
    for (int y = 0; y < 12; ++y) {
        const int half = 2 + y;
        for (int x = 14 - half; x <= 13 + half; ++x)
            putc(p, x, y, mixc(0x9c4a28, 0.82f + rng.f01() * 0.3f + (x < 14 ? 0.1f : 0.f)));
    }
    p.rect(12, 17, 5, 9, 0x3a2a1a);       // 门
    p.rect(5, 14, 4, 4, 0xffd870);        // 窗
    p.rect(5, 14, 4, 1, 0x6b4a2f);
    return p.tex(ren);
}

SDL_Texture* makeFire(SDL_Renderer* ren, int frame) {
    Pix p(16, 14);
    Rng rng(100 + frame);
    p.rect(2, 11, 12, 2, 0x6b4a2f);
    p.rect(4, 10, 8, 1, 0x553a24);
    for (int y = 2; y < 11; ++y) {
        const int half = std::max(1, (11 - y) / 2 + (frame ? 1 : 0));
        for (int x = 8 - half; x <= 7 + half; ++x) {
            if (rng.f01() < 0.2f) continue;
            const uint32_t c = (y < 5) ? 0xffd23e : (y < 8 ? 0xff8c2e : 0xe0501e);
            putc(p, x, y, mixc(c, 0.85f + rng.f01() * 0.3f));
        }
    }
    return p.tex(ren);
}

SDL_Texture* makeAgent(SDL_Renderer* ren, int model, int facing, int frame) {
    static constexpr uint32_t SHIRTS[8] = {
        0xc0392b, 0x2e86c1, 0x27ae60, 0xf39c12, 0x8e44ad, 0x16a085, 0xd35400, 0x7f8c8d};
    static constexpr uint32_t SKINS[3] = {0xe8b48c, 0xc68e5e, 0x8d5a3a};
    // 与浏览器前端 MODELS 表同构：体型 / 发型 / 帽饰 / 装备
    struct Model { int bw, bh, headDy, hair, hat, gear; };
    static constexpr Model M[8] = {
        {6,6, 0, 0,0,0}, {8,6, 1, 1,0,1}, {5,7,-1, 2,0,2}, {7,5, 1, 0,1,3},
        {6,6, 0, 3,0,4}, {6,6, 0, 0,2,5}, {8,6, 1, 4,3,0}, {6,7,-1, 1,4,1}
    };  // hair: 0短 1卷 2长 3发髻 4光头；hat: 0无 1宽檐 2兜帽 3小帽 4围巾
        // gear: 0腰带 1背包 2披风 3无 4围裙 5挎包
    const Model& m = M[model];
    const uint32_t sk = SKINS[model % 3], sh = SHIRTS[model];
    const auto rgb = [](uint32_t c, int s) { return static_cast<uint8_t>((c >> (16 - s * 8)) & 255); };
    const uint32_t hairC = m.hair == 1 ? 0x6b4226u : (m.hair == 2 ? 0x8a5a2bu : 0x4a3222u);
    Pix p(10, 16);
    const int hy = std::clamp(2 + m.headDy, 0, 4);     // 头部起点（像素纹理内）
    const int by = hy + 5, ly = by + m.bh;
    const int bx = (10 - m.bw) / 2;
    const int l = frame ? 1 : 0;
    // 腿
    p.rect(3, ly, 2, 5 - l, 0x34495e);
    p.rect(5, ly + l, 2, 5 - l, 0x2c3e50);
    // 躯干
    p.rect(bx, by, m.bw, m.bh, rgb(sh, 0), rgb(sh, 1), rgb(sh, 2));
    p.rect(bx, by, m.bw, 1, 0xffffff, 60);             // 肩线高光
    // 头与脸
    p.rect(3, hy, 4, 5, rgb(sk, 0), rgb(sk, 1), rgb(sk, 2));
    if (m.hair == 4) p.set(4, hy, 0xf0c9a0);
    else {
        p.rect(3, hy, 4, 1, rgb(hairC, 0), rgb(hairC, 1), rgb(hairC, 2));
        if (m.hair == 2) { p.rect(2, hy, 1, 5, rgb(hairC, 0), rgb(hairC, 1), rgb(hairC, 2));
                           p.rect(7, hy, 1, 5, rgb(hairC, 0), rgb(hairC, 1), rgb(hairC, 2)); }
        if (m.hair == 3) p.rect(4, hy - 1, 2, 2, rgb(hairC, 0), rgb(hairC, 1), rgb(hairC, 2));
        if (facing == 1) p.rect(3, hy, 4, 3, rgb(hairC, 0), rgb(hairC, 1), rgb(hairC, 2));
    }
    if (facing == 0) { p.set(4, hy + 2, 0x222222); p.set(6, hy + 2, 0x222222); }
    else if (facing == 2) p.set(6, hy + 2, 0x222222);
    if (facing != 1) { p.set(bx - 1, by + 1, rgb(sk, 0), rgb(sk, 1), rgb(sk, 2));
                       p.set(bx + m.bw, by + 1, rgb(sk, 0), rgb(sk, 1), rgb(sk, 2)); }
    // 帽饰
    if (m.hat == 1) { p.rect(1, hy, 8, 1, 0x7a5a34); p.rect(3, hy - 2, 4, 2, 0x9a7444); }
    else if (m.hat == 2) { p.rect(2, hy, 6, 2, 0x445566); p.rect(2, hy + 2, 1, 3, 0x445566);
                           p.rect(7, hy + 2, 1, 3, 0x445566); }
    else if (m.hat == 3) p.rect(3, hy - 2, 4, 2, 0xd8c060);
    else if (m.hat == 4) p.rect(2, by - 1, 6, 2, 0xd8d8e0);
    // 装备
    if (m.gear == 1) p.rect(bx - 2, by + 1, 2, 4, 0x6b4a2f);
    else if (m.gear == 2) { p.rect(bx - 1, by + 1, 1, m.bh, 0x44557a);
                            p.rect(bx + m.bw, by + 1, 1, m.bh, 0x44557a); }
    else if (m.gear == 4) p.rect(4, by + 2, 2, m.bh - 2, 0xe8d8b0);
    else if (m.gear == 5) p.rect(bx + m.bw, by + 3, 2, 2, 0x8a6238);
    else if (m.gear == 0) p.rect(bx, by + m.bh - 2, m.bw, 1, 0x3a3a44);
    return p.tex(ren);
}

// 年长外观叠加：白发 + 白胡须 + 拐杖（画在 agent 纹理右侧/上方）
SDL_Texture* makeElderMark(SDL_Renderer* ren) {
    Pix p(8, 16);
    p.rect(0, 0, 4, 1, 0xe8e8ee);
    p.rect(1, 4, 2, 1, 0xe8e8ee);
    p.rect(6, 2, 1, 13, 0x8a6238);
    p.rect(5, 1, 2, 1, 0xa87a4a);
    return p.tex(ren);
}

// 议事气泡：比聊天气泡多一枚感叹号
SDL_Texture* makeCouncil(SDL_Renderer* ren) {
    Pix p(12, 9);
    p.rect(1, 1, 10, 6, 0xffec96, 235);
    p.rect(5, 2, 2, 3, 0x5a4a20);
    p.set(5, 6, 0x5a4a20);
    p.set(3, 7, 0xffec96, 235); p.set(2, 8, 0xffec96, 200);
    return p.tex(ren);
}

SDL_Texture* makeShadow(SDL_Renderer* ren) {
    Pix p(14, 5);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 14; ++x) {
            const float dx = (x - 6.5f) / 7.f, dy = (y - 2.f) / 2.5f;
            if (dx * dx + dy * dy <= 1.f) p.set(x, y, 0, 0, 0, 70);
        }
    return p.tex(ren);
}

SDL_Texture* makeRing(SDL_Renderer* ren) {
    Pix p(34, 18);
    for (int y = 0; y < 18; ++y)
        for (int x = 0; x < 34; ++x) {
            const float d = std::abs(x - 16.5f) / 17.f + std::abs(y - 8.5f) / 9.f;
            if (d > 0.86f && d <= 1.f) p.set(x, y, 255, 230, 90, 230);
        }
    return p.tex(ren);
}

SDL_Texture* makeZzz(SDL_Renderer* ren) {
    Pix p(8, 8);
    p.rect(1, 1, 5, 1, 255, 255, 255); p.set(4, 2, 255, 255, 255);
    p.set(3, 3, 255, 255, 255); p.set(2, 4, 255, 255, 255);
    p.rect(1, 5, 5, 1, 255, 255, 255);
    return p.tex(ren);
}

SDL_Texture* makeBubble(SDL_Renderer* ren) {
    Pix p(12, 9);
    p.rect(1, 1, 10, 6, 255, 255, 255, 230);
    p.set(3, 3, 0x333333); p.set(6, 3, 0x333333); p.set(9, 3, 0x333333);
    p.set(3, 7, 255, 255, 255, 230); p.set(2, 8, 255, 255, 255, 200);
    return p.tex(ren);
}

SDL_Texture* makeGlow(SDL_Renderer* ren) {
    Pix p(128, 128);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const float dx = (x - 63.5f) / 64.f, dy = (y - 63.5f) / 64.f;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d > 1.f) continue;
            const float a = (1.f - d) * (1.f - d);
            p.set(x, y, 255, 170, 60, static_cast<uint8_t>(a * 110));
        }
    return p.tex(ren);
}

} // namespace

bool Art::init(SDL_Renderer* r) {
    ren = r;
    tiles.reserve(static_cast<size_t>(Biome::COUNT) * 4 * 2);
    for (int b = 0; b < static_cast<int>(Biome::COUNT); ++b)
        for (int e = 0; e < 4; ++e)
            for (int v = 0; v < 2; ++v)
                tiles.push_back(makeTile(r, static_cast<Biome>(b), e, v));
    tree[0] = makeTree(r, 0); tree[1] = makeTree(r, 1);
    bushRipe = makeBush(r, true); bushEmpty = makeBush(r, false);
    stone = makeStone(r); hut = makeHut(r);
    fire[0] = makeFire(r, 0); fire[1] = makeFire(r, 1);
    for (int s = 0; s < 8; ++s)
        for (int f = 0; f < 3; ++f)
            for (int fr = 0; fr < 2; ++fr)
                agent[s][f][fr] = makeAgent(r, s, f, fr);
    shadow = makeShadow(r); ring = makeRing(r);
    zzz = makeZzz(r); bubble = makeBubble(r); glow = makeGlow(r);
    council = makeCouncil(r); elderMark = makeElderMark(r);
    return true;
}

void Art::destroy() {
    for (auto* t : tiles) SDL_DestroyTexture(t);
    tiles.clear();
    auto d = [](SDL_Texture*& t) { if (t) { SDL_DestroyTexture(t); t = nullptr; } };
    d(tree[0]); d(tree[1]); d(bushRipe); d(bushEmpty); d(stone); d(hut);
    d(fire[0]); d(fire[1]); d(shadow); d(ring); d(zzz); d(bubble); d(glow);
    d(council); d(elderMark);
    for (auto& a : agent) for (auto& f : a) for (auto& t : f) d(t);
}

} // namespace col

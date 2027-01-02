// ============================================================
// World.cpp —— 地形生成 / 资源索引 / 自然演化 / 存档
// ============================================================
#include <col/World.hpp>
#include <cstring>

namespace col {

uint32_t crc32(std::span<const uint8_t> data) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint8_t v : data) {
        c ^= v;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

const char* biomeName(Biome b) {
    switch (b) {
        case Biome::DeepWater: return "深水";
        case Biome::Water:     return "浅水";
        case Biome::Sand:      return "沙地";
        case Biome::Grass:     return "草原";
        case Biome::Forest:    return "森林";
        case Biome::Hill:      return "丘陵";
        case Biome::Mountain:  return "高山";
        case Biome::Snow:      return "雪峰";
        default: return "?";
    }
}
const char* seasonName(Season s) {
    switch (s) {
        case Season::Spring: return "春";
        case Season::Summer: return "夏";
        case Season::Autumn: return "秋";
        case Season::Winter: return "冬";
        default: return "?";
    }
}
const char* weatherName(Weather w) {
    switch (w) {
        case Weather::Clear: return "晴";
        case Weather::Rain:  return "雨";
        case Weather::Snow:  return "雪";
        case Weather::Fog:   return "雾";
        case Weather::Storm: return "风暴";
        default: return "?";
    }
}
const char* biomeNameEn(Biome b) {
    switch (b) {
        case Biome::DeepWater: return "Deep Water";
        case Biome::Water:     return "Water";
        case Biome::Sand:      return "Sand";
        case Biome::Grass:     return "Grassland";
        case Biome::Forest:    return "Forest";
        case Biome::Hill:      return "Hills";
        case Biome::Mountain:  return "Mountain";
        case Biome::Snow:      return "Snow";
        default: return "?";
    }
}

// ---------- 建筑精灵桶索引 ----------
void BuildingGrid::rebuild(std::span<const uint8_t> building) {
    for (auto& c : cells_) c.clear();
    total_ = 0;
    for (int t = 0; t < static_cast<int>(building.size()); ++t)
        if (building[t] != 0) { cells_[cellOf(t % WORLD_W, t / WORLD_W)].push_back(t); ++total_; }
}
void BuildingGrid::add(int tile) {
    auto& c = cells_[cellOf(tile % WORLD_W, tile / WORLD_W)];
    if (std::find(c.begin(), c.end(), tile) == c.end()) { c.push_back(tile); ++total_; }
}
void BuildingGrid::remove(int tile) {
    auto& c = cells_[cellOf(tile % WORLD_W, tile / WORLD_W)];
    const auto it = std::find(c.begin(), c.end(), tile);
    if (it != c.end()) { c.erase(it); --total_; }
}
void BuildingGrid::collectRect(int x0, int y0, int x1, int y1, std::vector<int>& out) const {
    const int cx0 = std::max(0, x0 / CELL), cx1 = std::min(CW - 1, x1 / CELL);
    const int cy0 = std::max(0, y0 / CELL), cy1 = std::min(CH - 1, y1 / CELL);
    std::vector<int> local;
    for (int cy = cy0; cy <= cy1; ++cy)
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int t : cells_[cy * CW + cx]) {
                const int x = t % WORLD_W, y = t / WORLD_W;
                if (x >= x0 && x <= x1 && y >= y0 && y <= y1) local.push_back(t);
            }
    // 桶内 add 是追加，排序保证跨帧顺序确定（深度排序遇到同 key 时不会抖动）
    std::sort(local.begin(), local.end());
    out.insert(out.end(), local.begin(), local.end());
}

// ---------- 生成（v2：复杂地形） ----------
// 六层叠加，全部由 seed 确定性派生，不引入外部资源、不改帧/存档格式：
//   1 域扭曲（domain warp）      → 弯曲海岸线与褶皱
//   2 多板块大陆核 + 中心保底    → 半岛 / 群岛 / 内海
//   3 山脊噪声（ridged）         → 连绵山脉而非圆丘
//   4 河流溯源 + 河谷侵蚀        → 水系网络、沙滩河岸与饮水点
//   5 湿度场（临水 / 雨影 / 地形雨）+ 纬度-海拔温度 → 群系与雪线
//   6 生态化资源（树线 / 浆果丛 / 矿脉随机游走）+ 海拔松弛
namespace {

// 域扭曲坐标：高程场与湿度场共用同一套弯曲，保证气候与地形对齐
inline float warpX(const Noise& n, float x, float y) {
    return x + n.fbm(x / 96.f + 11.f, y / 96.f - 7.f, 3) * 34.f;
}
inline float warpY(const Noise& n, float x, float y) {
    return y + n.fbm(x / 96.f - 23.f, y / 96.f + 19.f, 3) * 34.f;
}

// 山脊多分形：1-|n| 逐层锐化，产生线状山脊
float ridged(const Noise& n, float x, float y, int oct) {
    float sum = 0, amp = 1, freq = 1, norm = 0;
    for (int i = 0; i < oct; ++i) {
        float v = 1.f - std::abs(n.n2(x * freq, y * freq));
        v *= v;
        sum += v * amp;
        norm += amp; amp *= 0.55f; freq *= 2.f;
    }
    return sum / norm;
}

// 两遍 chamfer 距离变换：到最近 mask=1 格的近似欧氏距离（8 邻域）
void chamfer(const std::vector<uint8_t>& mask, std::vector<float>& d) {
    constexpr float INF = 1e6f, D = 1.f, S = 1.41421356f;
    d.assign(mask.size(), INF);
    for (size_t i = 0; i < mask.size(); ++i) if (mask[i]) d[i] = 0;
    const auto relax = [&](size_t i, size_t j, float c) {
        if (d[j] + c < d[i]) d[i] = d[j] + c;
    };
    for (int y = 0; y < WORLD_H; ++y)
        for (int x = 0; x < WORLD_W; ++x) {
            const size_t i = tileIdx(x, y);
            if (x > 0) relax(i, i - 1, D);
            if (y > 0) relax(i, i - WORLD_W, D);
            if (x > 0 && y > 0) relax(i, i - WORLD_W - 1, S);
            if (x < WORLD_W - 1 && y > 0) relax(i, i - WORLD_W + 1, S);
        }
    for (int y = WORLD_H - 1; y >= 0; --y)
        for (int x = WORLD_W - 1; x >= 0; --x) {
            const size_t i = tileIdx(x, y);
            if (x < WORLD_W - 1) relax(i, i + 1, D);
            if (y < WORLD_H - 1) relax(i, i + WORLD_W, D);
            if (x < WORLD_W - 1 && y < WORLD_H - 1) relax(i, i + WORLD_W + 1, S);
            if (x > 0 && y < WORLD_H - 1) relax(i, i + WORLD_W - 1, S);
        }
}

// 大陆核：若干随机中心构成的多峰径向场
struct Core { float x, y, r, amp; };
std::vector<Core> makeCores(Rng& r) {
    std::vector<Core> c;
    for (int k = 0; k < 7; ++k) {
        c.push_back({r.range(24.f, 232.f), r.range(24.f, 232.f),
                     r.range(38.f, 92.f), r.range(0.24f, 0.52f)});
    }
    // 保底核：正中一块稳定陆地，确保 findCamp 总能落在营地
    c.push_back({WORLD_W / 2.f, WORLD_H / 2.f, 74.f, 0.46f});
    return c;
}
float coreField(const std::vector<Core>& cores, float x, float y) {
    float s = 0;
    for (const auto& c : cores) {
        const float d = std::sqrt((x - c.x) * (x - c.x) + (y - c.y) * (y - c.y)) / c.r;
        s += c.amp * (1.f - smooth01(0.15f, 1.f, d));
    }
    return clampf(s, 0.f, 1.f);
}

// 海拔松弛：把相邻高差 >1 的台阶削平，避免复杂地形把陆地切成不可达孤岛
void relaxElevation(std::vector<uint8_t>& el) {
    for (int pass = 0; pass < 3; ++pass) {
        bool changed = false;
        for (int y = 0; y < WORLD_H; ++y)
            for (int x = 0; x < WORLD_W; ++x) {
                const size_t i = tileIdx(x, y);
                if (x > 0 && el[i] > el[i - 1] + 1) { el[i] = el[i - 1] + 1; changed = true; }
                if (y > 0 && el[i] > el[i - WORLD_W] + 1) { el[i] = el[i - WORLD_W] + 1; changed = true; }
                if (x < WORLD_W - 1 && el[i] > el[i + 1] + 1) { el[i] = el[i + 1] + 1; changed = true; }
                if (y < WORLD_H - 1 && el[i] > el[i + WORLD_W] + 1) { el[i] = el[i + WORLD_W] + 1; changed = true; }
            }
        if (!changed) break;
    }
}

} // namespace

void World::generate(uint64_t seed_) {
    seed = seed_;
    const int N = WORLD_W * WORLD_H;
    biome.assign(N, 0); elev.assign(N, 0); res.assign(N, 0);
    berryRipe.assign(N, 0); building.assign(N, 0); hutOwner.assign(N, -1);
    buildings.rebuild(building);
    chunkRev.assign((WORLD_W / CHUNK) * (WORLD_H / CHUNK), 0);
    revision = 0;
    stock = Stockpile{};
    terrain = TerrainInfo{};

    // 每个场独立种子：互不相关，避免扭曲与湿度共线
    Noise nElev(seed), nWarp(seed ^ 0x9E3779B9ull), nWarp2(seed ^ 0x27D4EB2Full),
          nRidge(seed ^ 0x85EBCA6Bull), nMask(seed ^ 0x165667B1ull),
          nMoist(seed ^ 0xC2B2AE35ull), nTemp(seed ^ 0x7F4A7C15ull),
          nDetail(seed ^ 0xD6E8FEB9ull), nRelief(seed ^ 0xA0761D67ull);
    Rng rng(seed ^ 0x632BE59Bull), rCores(seed ^ 0x2545F491ull), rRiver(seed ^ 0x1B873593ull);
    const auto cores = makeCores(rCores);

    // ---- 1~3：连续高程场（域扭曲 + 多板块 + 山脊） ----
    std::vector<float> e(N), wet(N), temp(N), warpXv(N), warpYv(N);
    for (int y = 0; y < WORLD_H; ++y) {
        for (int x = 0; x < WORLD_W; ++x) {
            const int i = tileIdx(x, y);
            // 域扭曲：低频偏移采样坐标，海岸线与山褶不再圆滑
            const float wx = warpX(nWarp, x, y);
            const float wy = warpY(nWarp2, x, y);
            warpXv[i] = wx; warpYv[i] = wy;   // 湿度场复用，省掉每格两次 3-octave warp
            const float coast = coreField(cores, wx, wy);
            const float edge = 1.f - smooth01(0.72f, 1.06f,
                std::sqrt(std::pow((x - 128.f) / 128.f, 2.f) + std::pow((y - 128.f) / 128.f, 2.f)));
            const float detail = nElev.fbm(wx / 58.f, wy / 58.f, 5) * 0.5f + 0.5f;
            const float ridge = ridged(nRidge, wx / 110.f, wy / 110.f, 4);
            // 山脉只在特定构造带出现，避免全图都是山
            const float belt = smooth01(0.42f, 0.72f,
                nMask.fbm(wx / 150.f + 60.f, wy / 150.f - 40.f, 3) * 0.5f + 0.5f);
            // 大陆掩膜决定基准高度，噪声只做扰动；这样陆地/水域比例可控且边界弯曲
            float v = 0.335f + coast * 0.44f + edge * 0.05f
                    + (detail - 0.5f) * 0.22f + ridge * belt * 0.15f;
            // 细节起伏（高频，低幅），让边界不再过于平滑
            v += nDetail.fbm(x / 11.f, y / 11.f, 2) * 0.018f;
            e[i] = clampf(v, 0.f, 1.f);

            const float lat = 1.f - std::abs(y - WORLD_H / 2.f) / (WORLD_H / 2.f);
            temp[i] = clampf(lat * 0.66f + 0.34f * (nTemp.fbm(x / 120.f + 5.f, y / 120.f - 9.f, 3) * 0.5f + 0.5f)
                             - 0.12f * e[i], 0.f, 1.f);
        }
    }

    // ---- 4：河流溯源（按原始高程下降，同步雕刻河谷与沙滩河岸） ----
    const std::vector<float> base = e;                 // 下降梯度用未雕刻的高程
    std::vector<uint8_t> river(N, 0), banks(N, 0);
    struct Src { int x, y; };
    std::vector<Src> sources;
    for (int sy = 12; sy < WORLD_H - 12 && sources.size() < 26; sy += 19)
        for (int sx = 12; sx < WORLD_W - 12 && sources.size() < 26; sx += 19) {
            float best = 0.70f; int bx = -1, by = -1;
            for (int dy = -4; dy <= 4; ++dy)
                for (int dx = -4; dx <= 4; ++dx) {
                    const float v = base[tileIdx(sx + dx, sy + dy)];
                    if (v > best) { best = v; bx = sx + dx; by = sy + dy; }
                }
            if (bx >= 0 && rRiver.f01() < 0.55f) sources.push_back({bx, by});
        }
    for (const Src& s : sources) {
        int x = s.x, y = s.y;
        for (int step = 0; step < 420; ++step) {
            const int i = tileIdx(x, y);
            if (base[i] < 0.375f || river[i]) break;      // 入海或汇入已有河流
            river[i] = 1;
            e[i] = std::min(e[i], 0.335f);                // 河床 → 浅水
            // 河谷：内侧沙滩 + 外侧低地，避免河流在山脉里切出 1 格宽的绝壁峡谷
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    if (!dx && !dy) continue;
                    const int nx = x + dx, ny = y + dy;
                    if (!inWorld(nx, ny)) continue;
                    const int j = tileIdx(nx, ny);
                    if (river[j]) continue;
                    const int ring = std::max(std::abs(dx), std::abs(dy));
                    if (ring == 1) { banks[j] = 1; e[j] = std::min(e[j], 0.395f); }
                    else            { banks[j] = 1; e[j] = std::min(e[j], 0.50f); }
                }
            // 最陡下降（8 邻域），带一点噪声扰动形成自然弯曲
            float lowest = base[i]; int nx = -1, ny = -1;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!dx && !dy) continue;
                    const int ax = x + dx, ay = y + dy;
                    if (!inWorld(ax, ay)) continue;
                    const float v = base[tileIdx(ax, ay)] + rRiver.range(-0.004f, 0.004f);
                    if (v < lowest) { lowest = v; nx = ax; ny = ay; }
                }
            if (nx < 0 || (x == nx && y == ny)) break;     // 洼地停滞
            x = nx; y = ny;
        }
    }

    // ---- 5：湿度场（临水加成 / 迎风坡地形雨 / 背风雨影 / 河岸） ----
    std::vector<uint8_t> waterMask(N, 0);
    for (int i = 0; i < N; ++i) waterMask[i] = (e[i] < 0.375f) ? 1 : 0;
    std::vector<float> distW;
    chamfer(waterMask, distW);
    for (int y = 0; y < WORLD_H; ++y) {
        for (int x = 0; x < WORLD_W; ++x) {
            const int i = tileIdx(x, y);
            const float m = nMoist.fbm(warpXv[i] / 48.f + 31.f,
                                       warpYv[i] / 48.f - 17.f, 4) * 0.5f + 0.5f;
            const float coast = 0.20f * std::exp(-distW[i] / 9.f);          // 临水湿润
            const float upwind = (x >= 8) ? e[tileIdx(x - 8, y)] : e[i];    // 盛行西风
            const float shadow = smooth01(0.02f, 0.16f, upwind - e[i]);      // 背风雨影
            const float oro = 0.12f * smooth01(0.45f, 0.80f, e[i]);         // 高地形雨
            wet[i] = clampf(m * 0.78f + coast + oro - 0.26f * shadow
                            + (banks[i] ? 0.10f : 0.f), 0.f, 1.f);
        }
    }

    // ---- 群系分类：阈值抖动 + 纬度雪线 ----
    std::vector<uint8_t> el(N, 0);
    for (int y = 0; y < WORLD_H; ++y) {
        for (int x = 0; x < WORLD_W; ++x) {
            const int i = tileIdx(x, y);
            const float jitter = nDetail.fbm(x / 8.f + 40.f, y / 8.f - 30.f, 2) * 0.014f;
            const float v = e[i] + jitter;
            const float snowLine = 0.70f + 0.16f * temp[i];   // 冷纬度雪线更低
            Biome b;
            if (v < 0.30f)      b = Biome::DeepWater;
            else if (v < 0.375f) b = Biome::Water;
            else if (v < 0.415f) b = Biome::Sand;
            else if (v < 0.62f)  b = (wet[i] > 0.54f) ? Biome::Forest : Biome::Grass;
            else if (v < 0.72f)  b = Biome::Hill;
            else if (v < 0.84f)  b = Biome::Mountain;
            else                 b = Biome::Snow;
            if (v > snowLine && v >= 0.62f) b = Biome::Snow;
            if (b == Biome::Hill && temp[i] < 0.22f) b = Biome::Snow;
            biome[i] = static_cast<uint8_t>(b);
            // 海拔分级 + 微地形起伏；随后松弛保证相邻高差 ≤1
            int q = isWater(b) ? 0 : (v < 0.62f ? 1 : (v < 0.78f ? 2 : 3));
            if (!isWater(b) && v > 0.44f && v < 0.79f
                && nRelief.fbm(x / 16.f, y / 16.f, 2) > 0.30f) ++q;
            el[i] = static_cast<uint8_t>(clampf(static_cast<float>(q), 0.f, 3.f));
        }
    }
    relaxElevation(el);
    elev = el;

    // ---- 6：生态化资源分布（树线 / 浆果丛 / 矿脉随机游走） ----
    for (int i = 0; i < N; ++i) {
        const Biome b = static_cast<Biome>(biome[i]);
        const float treeLine = std::max(0.f, 1.f - smooth01(0.55f, 0.95f, temp[i] * 0.4f + (1.f - wet[i]) * 0.6f));
        if (b == Biome::Forest) {
            if (rng.f01() < (0.28f + 0.42f * wet[i]) * treeLine) res[i] = static_cast<uint8_t>(Res::Tree);
        } else if (b == Biome::Grass) {
            if (rng.f01() < (0.015f + 0.045f * wet[i])) res[i] = static_cast<uint8_t>(Res::Tree);
        }
        if (res[i] == 0 && (b == Biome::Grass || b == Biome::Forest)
            && rng.f01() < (0.030f + 0.095f * wet[i] + (banks[i] ? 0.06f : 0.f))) {
            res[i] = static_cast<uint8_t>(Res::Berry); berryRipe[i] = 1;
        }
        // 高山不可行走：绝不在其上放资源，否则居民会对永远到不了的石矿反复寻路
        if (res[i] == 0 && (b == Biome::Hill || b == Biome::Snow)
            && rng.f01() < 0.085f) res[i] = static_cast<uint8_t>(Res::Stone);
    }
    // 矿脉：沿山脊随机游走成簇，而不是均匀撒点
    for (int k = 0; k < 130; ++k) {
        int x = rng.irange(0, WORLD_W - 1), y = rng.irange(0, WORLD_H - 1);
        for (int step = 0; step < 55; ++step) {
            const int i = tileIdx(x, y);
            const Biome b = static_cast<Biome>(biome[i]);
            if (res[i] == 0 && (b == Biome::Hill || b == Biome::Snow))
                res[i] = static_cast<uint8_t>(Res::Stone);
            x = std::clamp(x + rng.irange(-2, 2), 0, WORLD_W - 1);
            y = std::clamp(y + rng.irange(-2, 2), 0, WORLD_H - 1);
        }
    }

    // ---- 可达性剪枝：按 stepOk 标连通域，只在最大陆块设营地，其余孤岛沉为浅水 ----
    // 复杂地形（河流 / 山脊 / 悬崖）容易切出孤岛；若不处理，居民会反复
    // 对不可达资源发起 A*，把整块连通域搜空，寻路开销暴涨且行为退化。
    {
        std::vector<int> label(N, -1);
        std::vector<int> q, sizes;
        q.reserve(N);
        for (int s = 0; s < N; ++s) {
            if (label[s] >= 0 || !walkableBiome(static_cast<Biome>(biome[s]))) continue;
            const int id = static_cast<int>(sizes.size());
            sizes.push_back(0);
            q.clear();
            label[s] = id; q.push_back(s);
            for (size_t head = 0; head < q.size(); ++head) {
                const int t = q[head], x = t % WORLD_W, y = t / WORLD_W;
                for (auto [dx, dy] : std::array<std::pair<int, int>, 4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
                    const int nx = x + dx, ny = y + dy;
                    if (!inWorld(nx, ny)) continue;
                    const int j = tileIdx(nx, ny);
                    if (label[j] >= 0 || !stepOk(x, y, nx, ny)) continue;
                    label[j] = id; q.push_back(j);
                }
            }
            sizes[id] = static_cast<int>(q.size());
        }
        int best = -1, bestSize = 0;
        for (size_t i = 0; i < sizes.size(); ++i)
            if (sizes[i] > bestSize) { bestSize = sizes[i]; best = static_cast<int>(i); }
        reach.assign(N, 0);
        for (int i = 0; i < N; ++i) reach[i] = (label[i] == best) ? 1 : 0;
        reachDirty = false;
        findCamp(&reach);
        uint32_t sunk = 0;
        for (int i = 0; i < N; ++i) {
            const Biome ob = static_cast<Biome>(biome[i]);
            if (reach[i] || isWater(ob) || ob == Biome::Mountain) continue;   // 高山是屏障，不是孤岛
            biome[i] = static_cast<uint8_t>(Biome::Water);
            elev[i] = 0; res[i] = 0; berryRipe[i] = 0;
            ++sunk;
        }
        terrain.orphanTiles = sunk;
        terrain.landComponents = static_cast<uint32_t>(sizes.size());
        terrain.connectedLand = static_cast<uint32_t>(bestSize);
    }

    // ---- 全局大陆上的第一个殖民据点 ----
    // 大陆是全图，殖民地只是其中半径 COLONY_RADIUS 的一小块；后续由玩家继续创建。
    ensureMainColony();

    // 选址保底：殖民据点半径内必须有可采的树 / 浆果 / 石矿，否则居民会被困在
    // 资源荒漠里（复杂地形下矿脉可能整片落在山脊背面）。只在空缺格补种，确定性。
    {
        const int cx = static_cast<int>(camp.x), cy = static_cast<int>(camp.y);
        int trees = 0, berries = 0, stones = 0;
        const int R = static_cast<int>(COLONY_RADIUS);
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx) {
                if (dx * dx + dy * dy > R * R) continue;
                const int nx = cx + dx, ny = cy + dy;
                if (!inWorld(nx, ny)) continue;
                const uint8_t r = res[tileIdx(nx, ny)];
                if (r == static_cast<uint8_t>(Res::Tree)) ++trees;
                else if (r == static_cast<uint8_t>(Res::Berry)) ++berries;
                else if (r == static_cast<uint8_t>(Res::Stone)) ++stones;
            }
        auto plant = [&](Res type, int need) {
            for (int k = 0; k < need * 24; ++k) {
                const int dx = rng.irange(-R + 2, R - 2), dy = rng.irange(-R + 2, R - 2);
                if (dx * dx + dy * dy > (R - 2) * (R - 2)) continue;
                const int nx = cx + dx, ny = cy + dy;
                if (!inWorld(nx, ny)) continue;
                const int i = tileIdx(nx, ny);
                const Biome b = static_cast<Biome>(biome[i]);
                if (res[i] != 0 || building[i] != 0 || !walkableBiome(b)) continue;
                const bool ok = (type == Res::Stone)
                    ? (b == Biome::Hill || b == Biome::Snow || b == Biome::Grass)
                    : (b == Biome::Grass || b == Biome::Forest);
                if (!ok) continue;
                res[i] = static_cast<uint8_t>(type);
                if (type == Res::Berry) berryRipe[i] = 1;
                --need;
                if (need <= 0) break;
            }
        };
        if (trees < 24)   plant(Res::Tree,  24 - trees);
        if (berries < 10) plant(Res::Berry, 10 - berries);
        if (stones < 10)  plant(Res::Stone, 10 - stones);
    }

    // ---- 画像统计（只读观测，不参与模拟） ----
    uint32_t land = 0; uint64_t elevSum = 0;
    for (int i = 0; i < N; ++i) {
        ++terrain.biomeCounts[biome[i]];
        elevSum += elev[i];
        if (river[i]) ++terrain.riverTiles;
        if (res[i] == static_cast<uint8_t>(Res::Tree)) ++terrain.trees;
        else if (res[i] == static_cast<uint8_t>(Res::Berry)) ++terrain.berries;
        else if (res[i] == static_cast<uint8_t>(Res::Stone)) ++terrain.stones;
        if (!isWater(static_cast<Biome>(biome[i]))) ++land;
    }
    for (int y = 1; y < WORLD_H - 1; ++y)
        for (int x = 1; x < WORLD_W - 1; ++x) {
            const int i = tileIdx(x, y);
            if (isWater(static_cast<Biome>(biome[i]))) continue;
            if (isWater(static_cast<Biome>(biome[i - 1]))
                || isWater(static_cast<Biome>(biome[i + 1]))
                || isWater(static_cast<Biome>(biome[i - WORLD_W]))
                || isWater(static_cast<Biome>(biome[i + WORLD_W]))) ++terrain.coastTiles;
        }
    terrain.riverSources = static_cast<uint32_t>(sources.size());
    terrain.landFraction = static_cast<float>(land) / N;
    terrain.meanElevation = static_cast<float>(elevSum) / N;
    (void)land;   // landFraction 已含沉岛后的实际陆地

    rebuildGrid();
    // findCamp 直接写 building（不经 setBuilding），生成期开头 rebuild 的是空索引；
    // 不补这一句，开局主篝火永远进不了 buildings.collectRect，帧里少一枚火堆。
    buildings.rebuild(building);
    drink.rebuild(*this);
}

void World::findCamp(const std::vector<uint8_t>* reachMask) {
    // 从中心向外找一块草原/沙地，且 16 格内有「可行走且临水」的饮水点
    for (int r = 0; r < 90; r += 2) {
        for (int a = 0; a < 16; ++a) {
            const int x = WORLD_W / 2 + static_cast<int>(std::cos(a * 0.3927f) * r);
            const int y = WORLD_H / 2 + static_cast<int>(std::sin(a * 0.3927f) * r);
            if (!inWorld(x, y)) continue;
            if (reachMask && !(*reachMask)[tileIdx(x, y)]) continue;
            const Biome b = biomeAt(x, y);
            if ((b == Biome::Grass || b == Biome::Sand) && res[tileIdx(x, y)] == 0) {
                bool water = false;
                for (int dy = -16; dy <= 16 && !water; ++dy)
                    for (int dx = -16; dx <= 16; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (inWorld(nx, ny) && walkableBiome(biomeAt(nx, ny)) && adjacentWater(nx, ny)) { water = true; break; }
                    }
                if (water) {
                    camp = {static_cast<float>(x), static_cast<float>(y)};
                    // 清理营地周围 3×3 的资源，放下篝火
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            if (inWorld(x + dx, y + dy)) res[tileIdx(x + dx, y + dy)] = 0;
                    building[tileIdx(x, y)] = static_cast<uint8_t>(Building::Campfire);
                    return;
                }
            }
        }
    }
    // 兜底：在允许域内取第一块可行走草地/沙地，绝不把营地丢进水里或孤岛
    for (int i = 0; i < WORLD_W * WORLD_H; ++i) {
        if (reachMask && !(*reachMask)[i]) continue;
        const Biome b = static_cast<Biome>(biome[i]);
        if (b == Biome::Grass || b == Biome::Sand) {
            camp = {static_cast<float>(i % WORLD_W) + 0.5f, static_cast<float>(i / WORLD_W) + 0.5f};
            const int t = tileIdx(static_cast<int>(camp.x), static_cast<int>(camp.y));
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (inWorld(static_cast<int>(camp.x) + dx, static_cast<int>(camp.y) + dy))
                        res[tileIdx(static_cast<int>(camp.x) + dx, static_cast<int>(camp.y) + dy)] = 0;
            building[t] = static_cast<uint8_t>(Building::Campfire);
            return;
        }
    }
    camp = {WORLD_W / 2.f, WORLD_H / 2.f};
}

void World::ensureMainColony() {
    if (!colonies.empty()) { terrain.colonyCount = static_cast<uint32_t>(colonies.size()); return; }
    activeColony = 0;
    Colony main;
    main.id = 0;
    main.center = camp;
    main.foundedDay = 1;
    main.foundedTime = 0;
    main.tint = 0xffd76a;
    std::snprintf(main.name, sizeof(main.name), "初垦营地");
    colonies.push_back(main);
    terrain.colonyCount = 1;
    rebuildColonyIndex();
}

void World::rebuildColonyIndex() {
    colonyIndex_.fill(-1);
    for (size_t k = 0; k < colonies.size(); ++k) {
        const int id = colonies[k].id;
        if (id >= 0 && id < MAX_COLONIES && colonyIndex_[id] < 0)
            colonyIndex_[id] = static_cast<int>(k);
    }
}

// 从当前营地单源 BFS 重建连通陆掩码。语义与生成期「最大连通域」一致：
// 沉岛后除该陆块外的可通行格都已变水，且建屋可能切断局部通路，故 Hut 增删会置脏。
void World::ensureReach() {
    const size_t N = static_cast<size_t>(WORLD_W) * WORLD_H;
    if (!reachDirty && reach.size() == N) return;
    reach.assign(N, 0);
    reachDirty = false;
    const int sx = std::clamp(static_cast<int>(camp.x), 0, WORLD_W - 1);
    const int sy = std::clamp(static_cast<int>(camp.y), 0, WORLD_H - 1);
    const int s = tileIdx(sx, sy);
    if (!walkable(sx, sy)) return;
    std::vector<int> q;
    q.reserve(4096);
    reach[s] = 1; q.push_back(s);
    for (size_t h = 0; h < q.size(); ++h) {
        const int u = q[h], ux = u % WORLD_W, uy = u / WORLD_W;
        for (auto [dx, dy] : std::array<std::pair<int, int>, 4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
            const int nx = ux + dx, ny = uy + dy;
            if (!inWorld(nx, ny)) continue;
            const int v = tileIdx(nx, ny);
            if (reach[v] || !stepOk(ux, uy, nx, ny)) continue;
            reach[v] = 1; q.push_back(v);
        }
    }
}

// ---------- 资源索引 ----------
void ResGrid::rebuild(std::span<const uint8_t> res) {
    for (auto& cell : cells_) for (auto& v : cell) v.clear();
    for (int i = 0; i < static_cast<int>(res.size()); ++i) {
        const auto t = static_cast<Res>(res[i]);
        if (t == Res::None) continue;
        const int x = i % WORLD_W, y = i / WORLD_W;
        cells_[(y / CELL) * CW + (x / CELL)][bucket(t)].push_back(i);
    }
}
void ResGrid::remove(int tile, Res type) {
    auto& v = cells_[(tile / WORLD_W / CELL) * CW + (tile % WORLD_W / CELL)][bucket(type)];
    std::erase(v, tile);   // C++20 std::erase
}
void ResGrid::add(int tile, Res type) {
    cells_[(tile / WORLD_W / CELL) * CW + (tile % WORLD_W / CELL)][bucket(type)].push_back(tile);
}
int ResGrid::nearest(int tx, int ty, Res type, int maxRing, int maxTileR) const {
    const int cx = tx / CELL, cy = ty / CELL;
    // 个体视野是 tile 半径，桶环上界按它收紧，避免白扫上百格外的桶
    const int limit = (maxTileR >= 0) ? std::min(maxRing, maxTileR / CELL + 1) : maxRing;
    int best = -1; float bestD = 1e30f;
    for (int ring = 0; ring <= limit; ++ring) {
        for (int dy = -ring; dy <= ring; ++dy) {
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != ring) continue;
                const int gx = cx + dx, gy = cy + dy;
                if (gx < 0 || gy < 0 || gx >= CW || gy >= CH) continue;
                // 桶矩形到查询点的最小距离平方下界：整桶不可能更近就直接跳过
                const int bdx = std::max(0, std::max(gx * CELL - tx, tx - ((gx + 1) * CELL - 1)));
                const int bdy = std::max(0, std::max(gy * CELL - ty, ty - ((gy + 1) * CELL - 1)));
                if (best >= 0 && static_cast<float>(bdx * bdx + bdy * bdy) >= bestD) continue;
                for (int t : cells_[gy * CW + gx][bucket(type)]) {
                    const int px = t % WORLD_W, py = t / WORLD_W;
                    if (maxTileR >= 0
                        && std::max(std::abs(px - tx), std::abs(py - ty)) > maxTileR) continue;
                    const float d = dist2({static_cast<float>(px), static_cast<float>(py)},
                                          {static_cast<float>(tx), static_cast<float>(ty)});
                    if (d < bestD) { bestD = d; best = t; }
                }
            }
        }
        // 正确性优先：只有当前环的「格距离下界」已超过已找到的最优距离时才停。
        // 旧实现 ring>=2 找到即退出，会漏掉后续环里更近的格。
        if (best >= 0 && (ring + 1) * CELL > std::sqrt(bestD) + CELL) break;
    }
    return best;
}
void ResGrid::collectRect(int x0, int y0, int x1, int y1, Res type, std::vector<int>& out) const {
    const int gx0 = std::max(0, x0 / CELL), gy0 = std::max(0, y0 / CELL);
    const int gx1 = std::min(CW - 1, x1 / CELL), gy1 = std::min(CH - 1, y1 / CELL);
    for (int gy = gy0; gy <= gy1; ++gy)
        for (int gx = gx0; gx <= gx1; ++gx)
            for (int t : cells_[gy * CW + gx][bucket(type)]) {
                const int x = t % WORLD_W, y = t / WORLD_W;
                if (x >= x0 && x <= x1 && y >= y0 && y <= y1) out.push_back(t);
            }
}

// ---------- 饮水点索引 ----------
void ResGrid::collectRectAll(int x0, int y0, int x1, int y1,
                            std::array<std::vector<int>, 3>& out) const {
    for (auto& v : out) v.clear();
    const int cx0 = std::max(0, x0 / CELL), cx1 = std::min(CW - 1, x1 / CELL);
    const int cy0 = std::max(0, y0 / CELL), cy1 = std::min(CH - 1, y1 / CELL);
    for (int cy = cy0; cy <= cy1; ++cy)
        for (int cx = cx0; cx <= cx1; ++cx) {
            const auto& buckets = cells_[cy * CW + cx];
            for (int b = 0; b < 3; ++b)
                for (int t : buckets[b]) {
                    const int x = t % WORLD_W, y = t / WORLD_W;
                    if (x >= x0 && x <= x1 && y >= y0 && y <= y1) out[b].push_back(t);
                }
        }
    for (auto& v : out) std::sort(v.begin(), v.end());
}

void DrinkGrid::rebuild(const World& w) {
    for (auto& c : cells_) c.clear();
    for (int y = 0; y < WORLD_H; ++y)
        for (int x = 0; x < WORLD_W; ++x) {
            if (!w.walkable(x, y) || !w.adjacentWater(x, y)) continue;
            cells_[(y / CELL) * CW + (x / CELL)].push_back(tileIdx(x, y));
        }
}
int DrinkGrid::nearest(int tx, int ty, int maxTileR) const {
    const int cx = tx / CELL, cy = ty / CELL;
    const int maxRing = maxTileR / CELL + 1;
    int best = -1; float bestD = 1e30f;
    for (int ring = 0; ring <= maxRing; ++ring) {
        for (int dy = -ring; dy <= ring; ++dy) {
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != ring) continue;
                const int gx = cx + dx, gy = cy + dy;
                if (gx < 0 || gy < 0 || gx >= CW || gy >= CH) continue;
                // 桶矩形下界：切比雪夫范围外 / 欧氏距离不可能更优 → 整桶跳过
                const int bdx = std::max(0, std::max(gx * CELL - tx, tx - ((gx + 1) * CELL - 1)));
                const int bdy = std::max(0, std::max(gy * CELL - ty, ty - ((gy + 1) * CELL - 1)));
                if (std::max(bdx, bdy) > maxTileR) continue;
                if (best >= 0 && static_cast<float>(bdx * bdx + bdy * bdy) >= bestD) continue;
                for (int t : cells_[gy * CW + gx]) {
                    const int px = t % WORLD_W, py = t / WORLD_W;
                    if (std::max(std::abs(px - tx), std::abs(py - ty)) > maxTileR) continue;
                    const float d = dist2({static_cast<float>(px), static_cast<float>(py)},
                                          {static_cast<float>(tx), static_cast<float>(ty)});
                    if (d < bestD) { bestD = d; best = t; }
                }
            }
        }
        if (best >= 0 && (ring + 1) * CELL > std::sqrt(bestD) + CELL) break;
    }
    return best;
}

void World::setRes(int tile, Res r) {
    // 瓦片烘焙只依赖 biome/elev（运行时不变），资源变动不需要重建区块纹理。
    const auto old = static_cast<Res>(res[tile]);
    if (old != Res::None) grid.remove(tile, old);
    res[tile] = static_cast<uint8_t>(r);
    if (r != Res::None) grid.add(tile, r);
    if (r == Res::Berry) berryRipe[tile] = 1;
}
void World::setBuilding(int tile, Building b, int owner) {
    const bool was = building[tile] != 0;
    // 只有小屋阻挡通行（stepOk → walkable），篝火不阻挡；
    // 仅 Hut 增删才让可达性缓存失效，避免建城时无谓重建全图连通域。
    if (building[tile] == static_cast<uint8_t>(Building::Hut)
        || b == Building::Hut) reachDirty = true;
    building[tile] = static_cast<uint8_t>(b);
    hutOwner[tile] = static_cast<int16_t>(owner);
    if (b != Building::None) buildings.add(tile);
    else if (was) buildings.remove(tile);
    ++revision;   // 瓦片通道 / 精灵集合已变
}

void World::natureTick(float dt, Rng& rng, float berryRate, float treeRate) {
    // 浆果成熟：约 25 秒恢复，倍率由季节与天气决定
    for (size_t i = 0; i < res.size(); ++i) {
        if (res[i] == static_cast<uint8_t>(Res::Berry) && berryRipe[i] == 0) {
            if (rng.f01() < dt / 25.f * berryRate) berryRipe[i] = 1;
        }
    }
    // 树木再生：4 次按据点周边采样 + 2 次全图背景。
    // 旧实现 6 次全图均匀撒点，命中营地附近森林空地的概率极低，
    // 砍光后视野半径内永久无树 → 木材断供 → 建屋停摆。每次仍是 2 次 irange + 1 次 f01。
    for (int k = 0; k < 6; ++k) {
        int x, y;
        if (k < 4 && !colonies.empty()) {
            const Colony& c = colonies[static_cast<size_t>(k) % colonies.size()];
            // 采样半径贴合居民视野（VISION_BASE=9）+ 初始聚落范围：旧值 28 格
            // 让树长在没人看得见的地方，木材供给与感知错位，wood 长期归零。
            const int R = static_cast<int>(COLONY_RADIUS) / 2 + 3;
            x = std::clamp(static_cast<int>(c.center.x) + rng.irange(-R, R), 0, WORLD_W - 1);
            y = std::clamp(static_cast<int>(c.center.y) + rng.irange(-R, R), 0, WORLD_H - 1);
        } else {
            x = rng.irange(0, WORLD_W - 1);
            y = rng.irange(0, WORLD_H - 1);
        }
        const int i = tileIdx(x, y);
        if (res[i] == 0 && building[i] == 0 && biome[i] == static_cast<uint8_t>(Biome::Forest)
            && rng.f01() < (k < 4 ? 0.45f : 0.08f) * treeRate) setRes(i, Res::Tree);
    }
}

// ---------- 存档 ----------
namespace {
constexpr uint32_t MAGIC = 0x434F4C59; // "COLY"
constexpr uint32_t VERSION = 1;
// 世界段 body 长度：头部 44 字节 + 5 个 N 数组 + hutOwner(N*2) = 44 + 7N
constexpr size_t BODY = 44 + 7ull * WORLD_W * WORLD_H;
}

uint64_t World::terrainHash() const {
    uint64_t h = 1469598103934665603ull;
    for (uint8_t b : biome) { h ^= b; h *= 1099511628211ull; }
    for (uint8_t r : res)   { h ^= r; h *= 1099511628211ull; }
    return h;
}

bool World::saveTo(FILE* f, float simTime, int day) const {
    const size_t N = biome.size();
    std::vector<uint8_t> buf;
    buf.reserve(BODY + 4);
    auto put = [&](const void* p, size_t n) {
        const auto* q = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), q, q + n);
    };
    put(&MAGIC, 4); put(&VERSION, 4); put(&seed, 8);
    put(&simTime, 4); put(&day, 4);
    put(&stock, sizeof(stock));
    put(&camp, sizeof(camp));
    put(biome.data(), N); put(elev.data(), N); put(res.data(), N);
    put(berryRipe.data(), N); put(building.data(), N); put(hutOwner.data(), N * 2);
    if (buf.size() != BODY) return false;
    // 全段 CRC：覆盖头部、库存、时间、全部数组，任何单字节篡改都会被拒绝
    const uint32_t sum = crc32(buf.data(), buf.size());
    put(&sum, 4);
    return std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
}

bool World::loadFrom(FILE* f, float& simTime, int& day) {
    std::vector<uint8_t> buf(BODY + 4);
    if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) return false;
    return loadFromBytes(std::span<const uint8_t>(buf), simTime, day);
}

bool World::loadFromBytes(std::span<const uint8_t> data, float& simTime, int& day) {
    if (data.size() != BODY + 4) return false;
    std::vector<uint8_t> buf(data.begin(), data.end());
    uint32_t sum = 0;
    std::memcpy(&sum, buf.data() + BODY, 4);
    if (sum != crc32(std::span<const uint8_t>(buf.data(), BODY))) return false;
    uint32_t magic = 0, ver = 0;
    std::memcpy(&magic, buf.data(), 4);
    std::memcpy(&ver, buf.data() + 4, 4);
    if (magic != MAGIC || ver != VERSION) return false;

    const size_t N = WORLD_W * WORLD_H;
    size_t o = 8;
    auto get = [&](void* p, size_t n) { std::memcpy(p, buf.data() + o, n); o += n; };
    get(&seed, 8); get(&simTime, 4); get(&day, 4);
    get(&stock, sizeof(stock)); get(&camp, sizeof(camp));
    biome.resize(N); elev.resize(N); res.resize(N); berryRipe.resize(N);
    building.resize(N); hutOwner.resize(N);
    get(biome.data(), N); get(elev.data(), N); get(res.data(), N);
    get(berryRipe.data(), N); get(building.data(), N); get(hutOwner.data(), N * 2);

    // 坏档防御：枚举越界 / 坐标越界 / 库存为负一律拒绝
    for (uint8_t v : biome) if (v >= static_cast<uint8_t>(Biome::COUNT)) return false;
    for (uint8_t v : elev) if (v > 3) return false;
    for (uint8_t v : res) if (v > static_cast<uint8_t>(Res::Stone)) return false;
    for (uint8_t v : building) if (v > static_cast<uint8_t>(Building::Campfire)) return false;
    for (uint8_t v : berryRipe) if (v > 1) return false;
    if (stock.food < 0 || stock.wood < 0 || stock.stone < 0) return false;
    if (camp.x < 0 || camp.y < 0 || camp.x >= WORLD_W || camp.y >= WORLD_H) return false;
    for (int16_t v : hutOwner) if (v < -1 || v >= MAX_AGENTS) return false;

    // 载入后强制重建区块纹理与小地图（地形已变）
    chunkRev.assign((WORLD_W / CHUNK) * (WORLD_H / CHUNK), 0);
    for (auto& r : chunkRev) ++r;
    revision = 2;
    rebuildGrid();
    buildings.rebuild(building);
    drink.rebuild(*this);
    ensureMainColony();     // 旧版存档没有殖民地段：以 camp 为主殖民地
    rebuildColonyIndex();
    reachDirty = true;      // 载入后地形/建筑已变，下次建城前重建连通掩码
    terrain.genVersion = 2;
    return true;
}

bool World::save(const char* path, float simTime, int day) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = saveTo(f, simTime, day);
    std::fclose(f);
    return ok;
}

bool World::load(const char* path, float& simTime, int& day) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const bool ok = loadFrom(f, simTime, day);
    std::fclose(f);
    return ok;
}

} // namespace col

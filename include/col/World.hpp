#pragma once
// ============================================================
// World.hpp —— 地形 / 自然资源 / 建筑 / 库存 / 二进制存档
// ============================================================
#include <col/Common.hpp>
#include <cstdio>
#include <unordered_map>

namespace col {

struct Stockpile {
    int food = 40;
    int wood = 12;
    int stone = 4;
};

class World;

// 资源空间索引：16×16 tile 一格，按类型维护桶，支持"最近资源"螺旋查询
class ResGrid {
public:
    static constexpr int CELL = 16;
    static constexpr int CW = WORLD_W / CELL, CH = WORLD_H / CELL;

    void rebuild(std::span<const uint8_t> res);
    void remove(int tile, Res type);
    void add(int tile, Res type);
    // 从 (tx,ty) 向外螺旋找最近的该类资源；maxRing 是 16×16 桶的环数。
    // maxTileR >= 0 时额外施加 tile 级切比雪夫硬半径（个体视野）。
    [[nodiscard]] int nearest(int tx, int ty, Res type, int maxRing = 12, int maxTileR = -1) const;
    // 收集某矩形范围内的资源 tile（渲染用）
    void collectRect(int x0, int y0, int x1, int y1, Res type, std::vector<int>& out) const;
    // 一次桶遍历同时收集三类资源，避免渲染层分三次重复扫描相同格子
    void collectRectAll(int x0, int y0, int x1, int y1,
                        std::array<std::vector<int>, 3>& out) const;

private:
    std::array<std::vector<int>, 3> cells_[CW * CH]; // 每格 3 类桶（Tree/Berry/Stone → 0/1/2）
    static int bucket(Res t) { return static_cast<int>(t) - 1; }
};

// 建筑精灵桶索引：16×16 tile 一格，按桶维护非空格。
// 避免每次构建帧都对视口做 O(w*h) 全格扫描找小屋/篝火。
class BuildingGrid {
public:
    static constexpr int CELL = 16;
    static constexpr int CW = WORLD_W / CELL, CH = WORLD_H / CELL;

    void rebuild(std::span<const uint8_t> building);
    void add(int tile);
    void remove(int tile);
    void collectRect(int x0, int y0, int x1, int y1, std::vector<int>& out) const;
    [[nodiscard]] size_t size() const { return total_; }

private:
    std::array<std::vector<int>, CW * CH> cells_;
    size_t total_ = 0;
    static int cellOf(int tx, int ty) { return (ty / CELL) * CW + (tx / CELL); }
};

// 饮水点索引：预计算「可行走且临水」的 tile，避免每次 O(r²) 全图扫描。
// 地形与建筑布局在生成后不变（建屋选址会避开饮水点），故索引只需重建一次。
class DrinkGrid {
public:
    static constexpr int CELL = 16;
    static constexpr int CW = WORLD_W / CELL, CH = WORLD_H / CELL;

    void rebuild(const World& w);
    // 返回切比雪夫距离 <= maxTileR 内最近的饮水点 tile，无则 -1
    [[nodiscard]] int nearest(int tx, int ty, int maxTileR) const;

private:
    std::array<std::vector<int>, CW * CH> cells_;
};

// 全局大陆上的一个殖民据点。大陆是全图，殖民地只有 COLONY_RADIUS 的活动范围。
struct Colony {
    int32_t id = 0;
    Vec2 center{};                          // 篝火 / 营地中心（tile 坐标）
    int32_t foundedDay = 1;
    float foundedTime = 0;
    uint32_t tint = 0;                      // 旗帜颜色（小地图标记用）
    char name[COLONY_NAME_LEN]{};           // 固定长度，存档/JSON 都好处理
    Stockpile stock;                        // 该据点独立库存（唯一真相）
};

class World {
public:
    uint64_t seed = 1;
    std::vector<uint8_t> biome;      // Biome
    std::vector<uint8_t> elev;       // 0..3
    std::vector<uint8_t> res;        // Res
    std::vector<uint8_t> berryRipe;  // 浆果成熟度 0..1（采摘后归零，随时间恢复）
    std::vector<uint8_t> building;   // Building
    std::vector<int16_t> hutOwner;   // 小屋主人 agent id（-1 无）
    // 存档兼容镜像：仅 World::saveTo/loadFromBytes 使用，写盘时同步为
    // activeColony 库存，供旧版程序读取。模拟真相在 Colony::stock，勿直接读写。
    Stockpile stock;
    Vec2 camp{128, 128};             // 营地中心（tile 坐标）
    ResGrid grid;
    BuildingGrid buildings;
    DrinkGrid drink;
    uint32_t revision = 0;           // 全局改动计数（小地图重建用）
    std::vector<uint32_t> chunkRev;  // 每渲染区块改动计数（瓦片缓存脏标记）

    // 地形生成画像：只由 generate() 填写，存档不持久化（旧档载入时按实际地形回填）
    struct TerrainInfo {
        uint32_t genVersion = 2;                  // 生成器版本
        std::array<uint32_t, 8> biomeCounts{};    // 各群系格数
        uint32_t riverTiles = 0, coastTiles = 0, riverSources = 0, orphanTiles = 0;
        uint32_t connectedLand = 0, landComponents = 0, colonyCount = 0;
        uint32_t trees = 0, berries = 0, stones = 0;
        float landFraction = 0, meanElevation = 0;
    } terrain;

    std::vector<Colony> colonies;            // 至少含一个主殖民地（id 0）
    int activeColony = 0;                   // 当前聚焦的殖民地 id

    // 与当前营地同块连通的陆掩码（生成期由最大连通域直接给出，载入/建屋后懒重建）。
    // 建据点与定居者落点都只读它，避免每次命令做全图 BFS。
    std::vector<uint8_t> reach;
    bool reachDirty = true;
    void ensureReach();

    // id → colonies 下标的 O(1) 索引；colonies 变化后须 rebuildColonyIndex()
    void rebuildColonyIndex();

    [[nodiscard]] const Colony* colony(int id) const {
        const int k = (id >= 0 && id < MAX_COLONIES) ? colonyIndex_[id] : -1;
        return (k >= 0 && k < static_cast<int>(colonies.size())) ? &colonies[k] : nullptr;
    }
    [[nodiscard]] Colony* colony(int id) {
        const int k = (id >= 0 && id < MAX_COLONIES) ? colonyIndex_[id] : -1;
        return (k >= 0 && k < static_cast<int>(colonies.size())) ? &colonies[k] : nullptr;
    }
    [[nodiscard]] int colonyCount() const { return static_cast<int>(colonies.size()); }
    [[nodiscard]] std::string colonyName(int id) const {
        const Colony* c = colony(id);
        return c && c->name[0] ? c->name : ("殖民地 #" + std::to_string(id));
    }

    void generate(uint64_t seed_);
    void rebuildGrid() { grid.rebuild(std::span<const uint8_t>(res)); }

    [[nodiscard]] Biome biomeAt(int x, int y) const { return static_cast<Biome>(biome[tileIdx(x, y)]); }
    [[nodiscard]] int elevAt(int x, int y) const { return elev[tileIdx(x, y)]; }
    [[nodiscard]] bool isHut(int x, int y) const {
        return inWorld(x, y) && building[tileIdx(x, y)] == static_cast<uint8_t>(Building::Hut);
    }
    [[nodiscard]] bool walkable(int x, int y) const {
        if (!inWorld(x, y)) return false;
        if (!walkableBiome(biomeAt(x, y))) return false;
        // 小屋阻挡通行；篝火（营地）可站立
        return building[tileIdx(x, y)] != static_cast<uint8_t>(Building::Hut);
    }
    // 相邻海拔差 ≤1 才可通行（悬崖阻挡）
    [[nodiscard]] bool stepOk(int x0, int y0, int x1, int y1) const {
        if (!walkable(x1, y1)) return false;
        return std::abs(elevAt(x0, y0) - elevAt(x1, y1)) <= 1;
    }
    // 寻路专用：小屋允许作为「终点」进入，但不允许穿过。
    [[nodiscard]] bool passableFor(int x, int y, int goalTile) const {
        if (!inWorld(x, y)) return false;
        const int t = tileIdx(x, y);
        if (!walkableBiome(static_cast<Biome>(biome[t]))) return false;
        if (building[t] == static_cast<uint8_t>(Building::Hut)) return t == goalTile;
        return true;
    }
    [[nodiscard]] bool stepFor(int x0, int y0, int x1, int y1, int goalTile) const {
        if (!passableFor(x1, y1, goalTile)) return false;
        return std::abs(elevAt(x0, y0) - elevAt(x1, y1)) <= 1;
    }
    [[nodiscard]] bool adjacentWater(int x, int y) const {
        for (auto [dx, dy] : std::array<std::pair<int, int>, 4>{{{1,0},{-1,0},{0,1},{0,-1}}})
            if (inWorld(x + dx, y + dy) && isWater(biomeAt(x + dx, y + dy))) return true;
        return false;
    }

    void setRes(int tile, Res r);
    void setBuilding(int tile, Building b, int owner = -1);

    // 每模拟秒调用：浆果成熟 / 树木自然再生
    void natureTick(float dt, Rng& rng, float berryRate = 1.f, float treeRate = 1.f);

    // ---------- 存档（二进制，带版本与全段校验） ----------
    bool save(const char* path, float simTime, int day) const;
    [[nodiscard]] bool load(const char* path, float& simTime, int& day);
    // 写入已打开的文件（Sim 存档 = 世界段 + 代理段）
    bool saveTo(FILE* f, float simTime, int day) const;
    bool loadFrom(FILE* f, float& simTime, int& day);
    // 从内存缓冲解析（供 Sim::load 做事务式载入，失败不污染当前世界）
    bool loadFromBytes(std::span<const uint8_t> data, float& simTime, int& day);

    [[nodiscard]] uint64_t terrainHash() const;

    void ensureMainColony();   // 旧档 / 载入后保证至少有一个主殖民地

private:
    std::array<int, MAX_COLONIES> colonyIndex_ = [] {
        std::array<int, MAX_COLONIES> a{}; a.fill(-1); return a;
    }();
    void findCamp(const std::vector<uint8_t>* reachMask = nullptr);
};

} // namespace col

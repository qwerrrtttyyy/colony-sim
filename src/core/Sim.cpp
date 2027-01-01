// ============================================================
// Sim.cpp —— 人群模拟实现
// ============================================================
#include <col/Sim.hpp>
#include <cstring>
#include <cstdio>

namespace col {

namespace {
uint64_t climateHash(uint64_t seed, int day, int salt) {
    uint64_t h = seed ^ (static_cast<uint64_t>(day) * 0x9E3779B97F4A7C15ull)
                 ^ (static_cast<uint64_t>(salt) * 0xBF58476D1CE4E5B9ull);
    h ^= h >> 30; h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27; h *= 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}
// 各季天气累积概率上界（晴 / 雨 / 雪 / 雾 / 风暴），按季偏移
constexpr int kWeatherTable[4][5] = {
    {42, 72, 75, 90, 100},   // 春：多雨
    {58, 76, 76, 88, 100},   // 夏：晴为主，偶有风暴
    {38, 56, 60, 84, 100},   // 秋：多雾
    {20, 30, 68, 82, 100}    // 冬：多雪与风暴
};

// ---------- 行为协程帧池 ----------
// 每帧池槽 1KB，远大于任一行为协程帧（实测最大 < 300B）；
// MAX_AGENTS 个槽常驻约 2.4MB，换来行为切换时零堆分配。
constexpr size_t FRAME_SLOT = 1024;
struct FramePool {
    alignas(64) std::array<std::byte, static_cast<size_t>(MAX_AGENTS) * FRAME_SLOT> mem{};
    std::array<uint8_t, MAX_AGENTS> used{};
    size_t maxFrame = 0, overflows = 0;
    static FramePool& instance() { static FramePool p; return p; }
};
thread_local int t_activeSlot = -1;
}

void* Task::promise_type::operator new(std::size_t n) {
    auto& pool = FramePool::instance();
    if (n > pool.maxFrame) pool.maxFrame = n;
    if (t_activeSlot >= 0 && t_activeSlot < MAX_AGENTS
        && n <= FRAME_SLOT && !pool.used[t_activeSlot]) {
        pool.used[t_activeSlot] = 1;
        return pool.mem.data() + static_cast<size_t>(t_activeSlot) * FRAME_SLOT;
    }
    ++pool.overflows;
    return ::operator new(n);
}
void Task::promise_type::operator delete(void* p, std::size_t n) noexcept {
    auto& pool = FramePool::instance();
    auto* base = pool.mem.data();
    auto* q = static_cast<std::byte*>(p);
    if (q >= base && q < base + pool.mem.size()) {
        pool.used[static_cast<size_t>(q - base) / FRAME_SLOT] = 0;
        return;
    }
    ::operator delete(p, n);
}
void Task::promise_type::setSlot(int id) noexcept { t_activeSlot = id; }
size_t coroutineFramePoolMaxSize() noexcept { return FramePool::instance().maxFrame; }
size_t coroutineFramePoolOverflows() noexcept { return FramePool::instance().overflows; }

const char* behName(Beh b) {
    switch (b) {
        case Beh::Idle:        return "发呆";
        case Beh::Wander:      return "闲逛";
        case Beh::Forage:      return "采浆果";
        case Beh::EatStock:    return "吃存粮";
        case Beh::Drink:       return "喝水";
        case Beh::SleepGround: return "露宿";
        case Beh::SleepHut:    return "回屋睡觉";
        case Beh::Socialize:   return "社交聊天";
        case Beh::ChopWood:    return "伐木";
        case Beh::GatherStone: return "采石";
        case Beh::BuildHut:    return "建造小屋";
        case Beh::Fish:        return "钓鱼";
        case Beh::Rest:        return "养伤休息";
        case Beh::Discuss:     return "议事商量";
        default: return "?";
    }
}

const char* decreeName(Decree d) {
    switch (d) {
        case Decree::Quarry:  return "优先采石";
        case Decree::Lumber:  return "优先伐木";
        case Decree::Fish:    return "优先捕鱼";
        case Decree::Build:   return "扩建房屋";
        case Decree::Recover: return "休养生息";
        default: return "无决议";
    }
}

// ---------- Agents ----------
void Agents::resize(int n) {
    // 模板 lambda + fold：SoA 所有列统一扩容，新增列只改这一处清单
    const auto grow = [n]<class... Vs>(Vs&... cols) { ((cols.resize(n)), ...); };
    grow(x, y, age,
         hunger, thirst, fatigue, health, happiness, mood, speed,
         alive, beh, face, anim, hut, target,
         waitT, evalT, socialCd, look,
         task, path, pathAt, pathState);
    cap = n;
}

// ---------- AgentHash ----------
void AgentHash::rebuild(const Agents& ag) {
    // 三趟线性扫描：桶计数 → 前缀和 → 按桶填充 entries
    std::fill(offsets.begin(), offsets.end(), 0);
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int gx = std::clamp(static_cast<int>(ag.x[i]) / CELL, 0, CW - 1);
        const int gy = std::clamp(static_cast<int>(ag.y[i]) / CELL, 0, CH - 1);
        ++offsets[gy * CW + gx + 1];
    }
    for (int c = 0; c < CELLS; ++c) offsets[c + 1] += offsets[c];
    std::array<int, CELLS> cursor{};
    for (int c = 0; c < CELLS; ++c) cursor[c] = offsets[c];
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int gx = std::clamp(static_cast<int>(ag.x[i]) / CELL, 0, CW - 1);
        const int gy = std::clamp(static_cast<int>(ag.y[i]) / CELL, 0, CH - 1);
        const int c = gy * CW + gx;
        entries[cursor[c]++] = i;
    }
}
int AgentHash::nearestOther(const Agents& ag, int id, float maxDist) const {
    const int cx = std::clamp(static_cast<int>(ag.x[id]) / CELL, 0, CW - 1);
    const int cy = std::clamp(static_cast<int>(ag.y[id]) / CELL, 0, CH - 1);
    const float md2 = maxDist * maxDist;
    const float qx = ag.x[id], qy = ag.y[id];
    int best = -1; float bd = md2;
    const int ring = static_cast<int>(maxDist / CELL) + 1;
    for (int gy = std::max(0, cy - ring); gy <= std::min(CH - 1, cy + ring); ++gy) {
        // 桶矩形到查询点的最小距离平方：整桶不可能优于当前最优时直接跳过
        const float dy = std::max(0.f, std::max(static_cast<float>(gy * CELL) - qy,
                                                qy - static_cast<float>((gy + 1) * CELL)));
        for (int gx = std::max(0, cx - ring); gx <= std::min(CW - 1, cx + ring); ++gx) {
            const float dx = std::max(0.f, std::max(static_cast<float>(gx * CELL) - qx,
                                                    qx - static_cast<float>((gx + 1) * CELL)));
            // 下界减 1e-3 余量：float 舍入不能误剪「恰好等距」的候选（保守剪枝）
            if (dx * dx + dy * dy - 1e-3f >= bd) continue;
            const int c = gy * CW + gx;
            for (int k = offsets[c]; k < offsets[c + 1]; ++k) {
                const int o = entries[k];
                if (o == id || !ag.alive[o]) continue;
                const float d = dist2({ag.x[o], ag.y[o]}, {qx, qy});
                if (d < bd) { bd = d; best = o; }
            }
        }
    }
    return best;
}

// ---------- PathFinder ----------
bool PathFinder::lineWalkable(const World& w, int x0, int y0, int x1, int y1) const {
    const int goal = tileIdx(x1, y1);
    int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx - dy, x = x0, y = y0;
    while (true) {
        // 起点豁免建筑阻挡（居民可能正站在小屋里睡醒出发）
        const bool atStart = (x == x0 && y == y0);
        if (atStart) {
            if (!walkableBiome(w.biomeAt(x, y))) return false;
        } else if (!w.passableFor(x, y, goal)) return false;
        if (x == x1 && y == y1) return true;
        const int px = x, py = y;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 < dx) { err += dx; y += sy; }
        if (!w.stepFor(px, py, x, y, goal)) return false;
    }
}

void PathFinder::process(const World& w, Agents& ag) {
    constexpr int N = WORLD_W * WORLD_H;
    if (static_cast<int>(g_.size()) != N) {
        g_.assign(N, 0.f); came_.assign(N, -1); stamp_.assign(N, 0);
    }
    auto heur = [](int a, int b) {
        const int dx = std::abs(a % WORLD_W - b % WORLD_W);
        const int dy = std::abs(a / WORLD_W - b / WORLD_W);
        return static_cast<float>(dx + dy) + (1.41421356f - 2.f) * std::min(dx, dy);
    };
    static constexpr std::array<std::pair<int, int>, 8> DIRS{{
        {1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}}};

    int budget = budgetPerTick;

    // 复用同一套 g_/came_/stamp_ 数组（带世代戳）做增量扩展，
    // 预算耗尽时 active_ 保留 open 队列，下 tick 从断点继续而非从头重算。
    auto expand = [&](int goal) -> int {
        while (!active_.open.empty()) {
            if (--budget < 0) return 0;
            if (active_.spent >= maxExpansionsPerRequest) return 2; // 明确失败，不无限占预算
            const Node cur = active_.open.top(); active_.open.pop();
            if (cur.g > g_[cur.idx] + 1e-6f) continue;      // 过期节点
            if (cur.idx == goal) return 1;
            ++expansions; ++active_.spent;
            const int cx = cur.idx % WORLD_W, cy = cur.idx / WORLD_W;
            for (auto [dx, dy] : DIRS) {
                const int nx = cx + dx, ny = cy + dy;
                if (!w.passableFor(nx, ny, goal) || !w.stepFor(cx, cy, nx, ny, goal)) continue;
                if (dx != 0 && dy != 0) { // 禁止穿角
                    if (!w.passableFor(cx + dx, cy, goal) || !w.passableFor(cx, cy + dy, goal)) continue;
                }
                const int ni = tileIdx(nx, ny);
                const float ng = cur.g + ((dx != 0 && dy != 0) ? 1.41421356f : 1.f);
                if (stamp_[ni] != cur_ || ng < g_[ni]) {
                    stamp_[ni] = cur_; g_[ni] = ng; came_[ni] = cur.idx;
                    active_.open.push({ni, ng + heur(ni, goal), ng});
                }
            }
        }
        return 2;
    };
    auto apply = [&](int id, int goal, int r) {
        if (r == 1) {
            auto& p = ag.path[id];
            p.clear();
            const int start = tileIdx(static_cast<int>(ag.x[id]), static_cast<int>(ag.y[id]));
            for (int t = goal; t != start && t >= 0; t = came_[t]) p.push_back(t);
            std::reverse(p.begin(), p.end());
            ag.pathAt[id] = 0; ag.pathState[id] = 2;
        } else if (r == 2) {
            ag.pathState[id] = 4;
        }
        active_ = Active{};
    };

    // 1) 续跑上一 tick 未完成的搜索
    if (active_.valid()) {
        const int id = active_.id, goal = active_.goal;
        if (id >= ag.cap || !ag.alive[id] || ag.pathState[id] != 1) active_ = Active{};
        else {
            const int r = expand(goal);
            if (r != 0) apply(id, goal, r);
            else return;                     // 预算已耗尽，本 tick 不再接新请求
        }
    }

    // 2) 处理排队请求（仅本 tick 快照，避免新请求无限涌入）
    size_t tries = queue.size();
    while (tries-- > 0 && !queue.empty() && budget > 0) {
        auto [id, goal] = queue.front();
        queue.pop_front();
        if (id >= ag.cap || !ag.alive[id] || ag.pathState[id] != 1) continue;
        const int sx = static_cast<int>(ag.x[id]), sy = static_cast<int>(ag.y[id]);
        const int gx = goal % WORLD_W, gy = goal / WORLD_W;
        const int start = tileIdx(sx, sy);
        if (!w.passableFor(gx, gy, goal)) { ag.pathState[id] = 4; continue; }
        if (start == goal) { ag.path[id].clear(); ag.pathAt[id] = 0; ag.pathState[id] = 3; continue; }

        // 直线捷径：可视即直达，省掉大量 A*
        if (lineWalkable(w, sx, sy, gx, gy)) {
            ++shortcuts;
            auto& p = ag.path[id];
            p.clear();
            int x = sx, y = sy;
            int dx = std::abs(gx - x), dy = std::abs(gy - y);
            int ux = x < gx ? 1 : -1, uy = y < gy ? 1 : -1, err = dx - dy;
            while (x != gx || y != gy) {
                const int e2 = 2 * err;
                if (e2 > -dy) { err -= dy; x += ux; }
                if (e2 < dx) { err += dx; y += uy; }
                p.push_back(tileIdx(x, y));
            }
            ag.pathAt[id] = 0; ag.pathState[id] = 2;
            continue;
        }

        ++cur_;
        if (cur_ == 0) { std::fill(stamp_.begin(), stamp_.end(), 0); cur_ = 1; }
        ++astarRuns;
        active_.id = id; active_.goal = goal;
        active_.open = decltype(active_.open)();
        g_[start] = 0; came_[start] = -1; stamp_[start] = cur_;
        active_.open.push({start, heur(start, goal), 0});
        const int r = expand(goal);
        if (r == 0) return;                 // 跨帧续跑
        apply(id, goal, r);
    }
}

// ---------- Sim 基础 ----------
void Sim::addLog(const std::string& s) {
    log.push_back("[" + std::to_string(day) + "天 " + clockStr() + "] " + s);
    while (log.size() > 6) log.pop_front();
}

const char* Sim::clockStr() const {
    const float f = dayFrac();
    const int hh = static_cast<int>(f * 24), mm = static_cast<int>(std::fmod(f * 24, 1.f) * 60);
    static thread_local char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
    return buf;
}

void Sim::rebuildFreeSlots() {
    freeSlots_ = decltype(freeSlots_){};
    for (int i = 0; i < ag.cap; ++i) if (!ag.alive[i]) freeSlots_.push(i);
}

int Sim::spawnAgent(Vec2 pos) {
    int id = -1;
    if (!freeSlots_.empty()) { id = freeSlots_.top(); freeSlots_.pop(); }
    if (id < 0) {
        if (ag.cap >= MAX_AGENTS) return -1;
        id = ag.cap;
        ag.resize(ag.cap + 1);
    }
    ag.x[id] = pos.x; ag.y[id] = pos.y;
    ag.age[id] = rng.range(SPAWN_AGE_MIN, SPAWN_AGE_MAX);
    ag.hunger[id] = rng.range(8, 38);
    ag.thirst[id] = rng.range(8, 38);
    ag.fatigue[id] = rng.range(4, 28);
    ag.health[id] = rng.range(82, 100);
    ag.happiness[id] = rng.range(55, 75);
    ag.mood[id] = 0;
    ag.speed[id] = 2.3f * rng.range(0.85f, 1.15f);
    ag.alive[id] = 1;
    ag.beh[id] = static_cast<uint8_t>(Beh::Idle);
    ag.face[id] = 2; ag.anim[id] = 0;
    ag.hut[id] = -1; ag.target[id] = -1;
    ag.waitT[id] = 0; ag.evalT[id] = rng.range(0, 0.5f); ag.socialCd[id] = rng.range(0, 10);
    ag.look[id] = static_cast<uint16_t>(rng.next() & 0xFFFF);
    ag.task[id].reset();
    ag.path[id].clear(); ag.pathAt[id] = 0; ag.pathState[id] = 0;
    if (static_cast<int>(agColony.size()) < ag.cap) agColony.resize(ag.cap, 0);
    agColony[id] = static_cast<uint8_t>(world.activeColony);
    return id;
}

void Sim::newWorld(uint64_t seed, int initialPop, int cap) {
    agentCap = std::clamp(cap, 1, MAX_AGENTS);
    initialPop = std::clamp(initialPop, 0, agentCap);
    ag.resize(0);
    agColony.clear();
    rebuildFreeSlots();
    pf.clear();
    world.generate(seed);
    agColony.assign(static_cast<size_t>(agentCap), 0);
    rng = Rng(seed ^ 0xA5A5A5A5ull);
    time = 0; day = 1;
    caravans.clear(); tradeDeals = 0; caravanAcc_ = 0;
    weather = weatherForDay(1);
    weatherIntensity = 0.45f + static_cast<float>(climateHash(seed, 1, 4) % 56) / 100.f;
    selected = -1;
    hutCount = 0;
    stats = Stats{};
    log.clear();
    natureAcc_ = 0; birthAcc_ = 0; decayAcc_ = 0;
    councilCd_ = 0; decree = DecreeState{};
    history.clear(); historyHead = 0; sampleAcc_ = 0;
    const int cx = static_cast<int>(world.camp.x), cy = static_cast<int>(world.camp.y);
    int spawned = 0;
    for (int tries = 0; tries < initialPop * 8 && spawned < initialPop; ++tries) {
        const int x = cx + rng.irange(-11, 11), y = cy + rng.irange(-11, 11);
        if (world.walkable(x, y) && world.building[tileIdx(x, y)] == 0) {
            spawnAgent({x + 0.5f, y + 0.5f});
            ++spawned;
        }
    }
    hash.rebuild(ag);
    addLog("新世界诞生 · 种子 " + std::to_string(seed) + " · 居民 " + std::to_string(spawned));
}

// ---------- 全局大陆 + 殖民地 ----------
namespace {
const char* kColonyNames[] = {
    "初垦营地", "河湾镇", "松岭堡", "石门邑", "雾港", "麦浪村",
    "白岩城", "林间集", "夕照渡", "北岭哨", "金沙湾", "远丘镇",
    "青溪寨", "雪线营", "橡木屯", "望海台", "赤土城", "风车原",
    "双河渡", "月湖镇", "高台堡", "南浦村", "灰岩集", "星野营"
};
const uint32_t kColonyTints[] = {
    0xffd76a, 0x6fd3a0, 0x8fa8e8, 0xe69632, 0xd98ac0, 0x7ad0e0,
    0xe07a7a, 0xb6d06a, 0xc0a0f0, 0xf0b060, 0x80c8b8, 0xe8a0c8
};
} // namespace

int Sim::colonyPop(int id) const {
    int n = 0;
    for (int i = 0; i < ag.cap; ++i)
        if (ag.alive[i] && colonyOf(i) == id) ++n;
    return n;
}

std::string Sim::coloniesJson() const {
    std::string o = "{\"active\":" + std::to_string(world.activeColony)
        + ",\"radius\":" + std::to_string(static_cast<int>(COLONY_RADIUS))
        + ",\"minGap\":" + std::to_string(static_cast<int>(COLONY_MIN_GAP))
        + ",\"max\":" + std::to_string(MAX_COLONIES)
        + ",\"count\":" + std::to_string(world.colonyCount())
        + ",\"tradeDeals\":" + std::to_string(tradeDeals)
        + ",\"caravans\":" + std::to_string(caravans.size())
        + ",\"list\":[";
    for (size_t k = 0; k < world.colonies.size(); ++k) {
        const Colony& c = world.colonies[k];
        if (k) o += ',';
        o += "{\"id\":" + std::to_string(c.id)
           + ",\"name\":\"" + world.colonyName(c.id) + "\""
           + ",\"x\":" + std::to_string(static_cast<int>(c.center.x))
           + ",\"y\":" + std::to_string(static_cast<int>(c.center.y))
           + ",\"day\":" + std::to_string(c.foundedDay)
           + ",\"tint\":" + std::to_string(c.tint)
           + ",\"pop\":" + std::to_string(colonyPop(c.id)) + "}";
    }
    return o + "]}";
}

bool Sim::focusColony(int id) {
    const Colony* c = world.colony(id);
    if (!c) return false;
    world.activeColony = id;
    world.camp = c->center;      // 以 camp 为中心的逻辑（出生 / 视口）自动跟随
    return true;
}

int Sim::foundColony(int x, int y) {
    if (world.colonyCount() >= MAX_COLONIES || !inWorld(x, y)) return -1;
    if (!world.walkable(x, y)) return -1;
    const int t = tileIdx(x, y);
    const Biome b = static_cast<Biome>(world.biome[t]);
    if (isWater(b) || b == Biome::Mountain || world.building[t] != 0) return -1;
    // 与所有已有殖民地保持足够间距：一个殖民地只是大陆上一小块，据点之间要留出荒野
    for (const auto& c : world.colonies)
        if (dist2(c.center, {static_cast<float>(x), static_cast<float>(y)})
            < COLONY_MIN_GAP * COLONY_MIN_GAP) return -1;
    if (world.stock.food < COLONY_FOOD_COST || world.stock.wood < COLONY_WOOD_COST
        || world.stock.stone < COLONY_STONE_COST) return -1;
    const int src = world.activeColony;
    if (colonyPop(src) < COLONY_SETTLERS + 4) return -1;

    // 可达性：必须是与主殖民地同一块连通陆地，不能把据点开在够不着的荒岛
    {
        std::vector<uint8_t> seen(WORLD_W * WORLD_H, 0);
        std::vector<int> q;
        const int sx = static_cast<int>(world.camp.x), sy = static_cast<int>(world.camp.y);
        const int s = tileIdx(sx, sy);
        seen[s] = 1; q.push_back(s);
        for (size_t h = 0; h < q.size(); ++h) {
            const int u = q[h], ux = u % WORLD_W, uy = u / WORLD_W;
            if (u == t) break;
            for (auto [dx, dy] : std::array<std::pair<int, int>, 4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
                const int nx = ux + dx, ny = uy + dy;
                if (!inWorld(nx, ny)) continue;
                const int v = tileIdx(nx, ny);
                if (seen[v] || !world.stepOk(ux, uy, nx, ny)) continue;
                seen[v] = 1; q.push_back(v);
            }
        }
        if (!seen[t]) return -1;
    }

    // 定居者：从当前殖民地挑出 COLONY_SETTLERS 名居民，迁到新中心附近
    std::vector<int> settlers;
    for (int i = 0; i < ag.cap && static_cast<int>(settlers.size()) < COLONY_SETTLERS; ++i)
        if (ag.alive[i] && colonyOf(i) == src) settlers.push_back(i);
    if (static_cast<int>(settlers.size()) < COLONY_SETTLERS) return -1;

    const int id = world.colonies.back().id + 1;
    Colony c;
    c.id = id;
    c.center = {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
    c.foundedDay = day;
    c.foundedTime = time;
    c.tint = kColonyTints[id % (sizeof(kColonyTints) / sizeof(kColonyTints[0]))];
    std::snprintf(c.name, sizeof(c.name), "%s",
                  kColonyNames[id % (sizeof(kColonyNames) / sizeof(kColonyNames[0]))]);

    // 清理中心 3×3 资源并放下篝火（setRes/setBuilding 同步维护索引与版本）
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (inWorld(x + dx, y + dy)) {
                const int j = tileIdx(x + dx, y + dy);
                if (world.res[j] != 0) world.setRes(j, Res::None);
            }
    world.setBuilding(t, Building::Campfire);
    world.stock.food -= COLONY_FOOD_COST;
    world.stock.wood -= COLONY_WOOD_COST;
    world.stock.stone -= COLONY_STONE_COST;
    world.colonies.push_back(c);
    world.terrain.colonyCount = static_cast<uint32_t>(world.colonies.size());

    // 迁移：清掉旧路径/协程/小屋归属，落到新中心附近的可行走格
    int placed = 0;
    for (int k = 0; k < static_cast<int>(settlers.size()); ++k) {
        const int a = settlers[k];
        for (int try_ = 0; try_ < 24; ++try_) {
            const int nx = x + rng.irange(-4, 4), ny = y + rng.irange(-4, 4);
            if (!world.walkable(nx, ny)) continue;
            ag.x[a] = nx + 0.5f; ag.y[a] = ny + 0.5f;
            break;
        }
        agColony[a] = static_cast<uint8_t>(id);
        ag.task[a].reset();
        ag.path[a].clear(); ag.pathAt[a] = 0; ag.pathState[a] = 0;
        ag.beh[a] = static_cast<uint8_t>(Beh::Idle);
        ag.waitT[a] = 0; ag.evalT[a] = rng.range(0.f, 0.4f);
        if (ag.hut[a] >= 0) { world.hutOwner[ag.hut[a]] = -1; ag.hut[a] = -1; --hutCount; }
        ++placed;
    }
    focusColony(id);
    hash.rebuild(ag);
    addLog("第 " + std::to_string(day) + " 天 · " + std::to_string(placed)
           + " 位居民在 (" + std::to_string(x) + "," + std::to_string(y)
           + ") 建立 " + std::string(c.name));
    return id;
}

// ---------- 季节 / 天气 / 商队 ----------

Weather Sim::weatherForDay(int d) const {
    const int roll = static_cast<int>(climateHash(world.seed, d, 1) % 100);
    const auto& tbl = kWeatherTable[static_cast<int>(season())];
    for (int k = 0; k < 5; ++k) if (roll < tbl[k]) return static_cast<Weather>(k);
    return Weather::Clear;
}

float Sim::travelFactor() const {
    float f = 1.f;
    switch (weather) {
        case Weather::Rain:  f = 0.92f; break;
        case Weather::Snow:  f = 0.84f; break;
        case Weather::Fog:   f = 0.90f; break;
        case Weather::Storm: f = 0.76f; break;
        default: break;
    }
    f *= 1.f - 0.10f * weatherIntensity * (weather == Weather::Storm ? 1.f : 0.5f);
    if (season() == Season::Winter) f *= 0.96f;
    return clampf(f, 0.6f, 1.f);
}

float Sim::moraleBias() const {
    float m = 0;
    switch (season()) {
        case Season::Spring: m = 3.f;  break;
        case Season::Summer: m = 2.f;  break;
        case Season::Autumn: m = 0.f;  break;
        case Season::Winter: m = -3.f; break;
        default: break;
    }
    switch (weather) {
        case Weather::Clear: m += 2.f * weatherIntensity; break;
        case Weather::Rain:  m -= 1.f * weatherIntensity; break;
        case Weather::Snow:  m -= 2.f * weatherIntensity; break;
        case Weather::Fog:   m -= 1.f * weatherIntensity; break;
        case Weather::Storm: m -= 5.f * weatherIntensity; break;
        default: break;
    }
    return m;
}

std::string Sim::climateJson() const {
    std::string o = "{\"season\":" + std::to_string(static_cast<int>(season()))
        + ",\"seasonName\":\"" + seasonName(season()) + "\""
        + ",\"year\":" + std::to_string(year())
        + ",\"seasonFrac\":" + std::to_string(seasonFrac())
        + ",\"weather\":" + std::to_string(static_cast<int>(weather))
        + ",\"weatherName\":\"" + weatherName(weather) + "\""
        + ",\"intensity\":" + std::to_string(weatherIntensity)
        + ",\"caravans\":" + std::to_string(caravans.size())
        + ",\"tradeDeals\":" + std::to_string(tradeDeals)
        + ",\"routes\":[";
    for (size_t k = 0; k < caravans.size(); ++k) {
        const auto& c = caravans[k];
        if (k) o += ',';
        const Colony* a = world.colony(c.from), * b = world.colony(c.to);
        o += "{\"from\":" + std::to_string(c.from) + ",\"to\":" + std::to_string(c.to)
           + ",\"progress\":" + std::to_string(c.t)
           + ",\"cargo\":" + std::to_string(c.cargo)
           + ",\"goods\":" + std::to_string(c.goods);
        if (a && b) o += ",\"x\":" + std::to_string(a->center.x + (b->center.x - a->center.x) * c.t)
                       + ",\"y\":" + std::to_string(a->center.y + (b->center.y - a->center.y) * c.t);
        o += "}";
    }
    return o + "]}";
}

void Sim::tickClimate() {
    // 商队推进：按行程时长线性插值，抵达后按目标据点地貌回馈木/石
    for (size_t k = 0; k < caravans.size();) {
        auto& c = caravans[k];
        c.t += SIM_DT / CARAVAN_TRIP;
        if (c.t < 1.f) { ++k; continue; }
        const Colony* b = world.colony(c.to);
        if (b) {
            if (c.goodsType == 1) world.stock.wood += c.goods;
            else                  world.stock.stone += c.goods;
            ++tradeDeals;
            for (int i = 0; i < ag.cap; ++i)
                if (ag.alive[i]) ag.mood[i] = std::min(12.f, ag.mood[i] + 1.5f);
            addLog("商队抵达 " + world.colonyName(c.to) + " · 换回 "
                   + std::to_string(c.goods) + (c.goodsType == 1 ? " 木材" : " 石料"));
        }
        caravans.erase(caravans.begin() + static_cast<long>(k));
    }
    caravanAcc_ += SIM_DT;
    if (caravanAcc_ < CARAVAN_INTERVAL) return;
    caravanAcc_ = 0;
    if (world.colonyCount() < 2 || static_cast<int>(caravans.size()) >= MAX_CARAVANS) return;
    if (world.stock.food <= CARAVAN_FOOD_COST + 10) return;
    const int src = world.activeColony;
    const int pick = static_cast<int>(climateHash(world.seed, day * 31 + tradeDeals, 2)
                                     % static_cast<uint64_t>(world.colonyCount() - 1));
    int dst = -1, k = 0;
    for (const auto& c : world.colonies) {
        if (c.id == src) continue;
        if (k++ == pick) { dst = c.id; break; }
    }
    const Colony* a = world.colony(src), * b = world.colony(dst);
    if (!a || !b) return;
    Caravan c;
    c.from = src; c.to = dst; c.t = 0; c.cargo = CARAVAN_FOOD_COST;
    // 目标据点周围森林多则换木材，丘陵/雪峰多则换石料
    int forest = 0, rocky = 0;
    const int cx = static_cast<int>(b->center.x), cy = static_cast<int>(b->center.y);
    const int R = 10;
    for (int dy = -R; dy <= R; dy += 2)
        for (int dx = -R; dx <= R; dx += 2) {
            const int nx = cx + dx, ny = cy + dy;
            if (!inWorld(nx, ny)) continue;
            const Biome bb = static_cast<Biome>(world.biome[tileIdx(nx, ny)]);
            if (bb == Biome::Forest) ++forest;
            else if (bb == Biome::Hill || bb == Biome::Snow || bb == Biome::Mountain) ++rocky;
        }
    c.goodsType = (rocky > forest) ? 2 : 1;
    c.goods = 2 + static_cast<int>(climateHash(world.seed, day, 3) % 4);
    world.stock.food -= c.cargo;
    caravans.push_back(c);
    addLog("商队自 " + world.colonyName(src) + " 出发前往 " + world.colonyName(dst));
}

int Sim::agentNear(Vec2 p, float radius) const {
    int best = -1; float bd = radius * radius;
    // 点击选人只在小半径内，用空间哈希把候选缩到 2×2 桶
    const int x0 = static_cast<int>(p.x - radius), y0 = static_cast<int>(p.y - radius);
    const int x1 = static_cast<int>(p.x + radius), y1 = static_cast<int>(p.y + radius);
    hash.forEachInRect(x0, y0, x1, y1, [&](int i) {
        if (!ag.alive[i]) return;
        const float d = dist2({ag.x[i], ag.y[i]}, p);
        if (d < bd) { bd = d; best = i; }
    });
    return best;
}

void Sim::killAgent(int id, const char* cause) {
    ag.alive[id] = 0;
    freeSlots_.push(id);
    ag.task[id].reset();
    ag.pathState[id] = 0;
    if (ag.hut[id] >= 0) { world.hutOwner[ag.hut[id]] = -1; ag.hut[id] = -1; --hutCount; }
    if (selected == id) selected = -1;
    ++stats.deaths;
    if (std::strcmp(cause, "脱水") == 0) ++stats.deathsThirst;
    else if (std::strcmp(cause, "饥饿") == 0) ++stats.deathsHunger;
    else if (std::strcmp(cause, "衰老") == 0) ++stats.deathsAge;
    addLog("一位居民死亡（" + std::string(cause) + "）");
}

// ---------- 需求 ----------
void Sim::updateNeeds(float dt) {
    const float foodSafety = 6.f * clampf(
        world.stock.food / (stats.pop * 0.4f + 1.f), 0.f, 1.f);
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        ag.age[i] += dt;
        // 寿终正寝：年龄超过个体寿命上限直接走统一的死亡路径
        if (ag.age[i] >= lifeSpanOf(i)) { killAgent(i, "衰老"); continue; }
        const bool elder = ag.age[i] >= ELDER_AGE;
        const bool sleeping = ag.beh[i] == static_cast<uint8_t>(Beh::SleepGround)
                           || ag.beh[i] == static_cast<uint8_t>(Beh::SleepHut);
        const float meta = sleeping ? 0.4f : 1.f;
        ag.hunger[i] = clampf(ag.hunger[i] + 0.5f * meta * dt, 0, 100);
        ag.thirst[i] = clampf(ag.thirst[i] + 0.65f * meta * dt, 0, 100);
        if (sleeping) ag.fatigue[i] = clampf(ag.fatigue[i] - 7.f * dt, 0, 100);
        else          ag.fatigue[i] = clampf(ag.fatigue[i] + 0.55f * dt, 0, 100);

        float dh = 0;
        if (ag.hunger[i] > 95) dh -= 1.8f;
        if (ag.thirst[i] > 95) dh -= 2.5f;
        if (ag.hunger[i] < 65 && ag.thirst[i] < 65) dh += 0.9f + (sleeping ? 0.6f : 0.f);
        // 老年体力衰退：越接近寿命上限衰减越快，但最终由「寿终」统一收口
        if (elder) dh -= 0.10f + 0.26f * smooth01(ELDER_AGE, lifeSpanOf(i), ag.age[i]);
        ag.health[i] = clampf(ag.health[i] + dh * dt, 0, 100);

        ag.mood[i] = std::max(0.f, ag.mood[i] - 1.2f * dt);
        ag.socialCd[i] = std::max(0.f, ag.socialCd[i] - dt);
        const float target = clampf(
            78.f - 0.35f * ag.hunger[i] - 0.35f * ag.thirst[i] - 0.25f * ag.fatigue[i]
            - 0.4f * (100.f - ag.health[i]) + (ag.hut[i] >= 0 ? 8.f : 0.f)
            + (elder ? 4.f : 0.f) + foodSafety + ag.mood[i] + moraleBias(),
            0.f, 100.f);
        ag.happiness[i] += (target - ag.happiness[i]) * std::min(1.f, dt * 0.25f);

        if (ag.health[i] <= 0) {
            killAgent(i, ag.thirst[i] > 90 ? "脱水" : (ag.hunger[i] > 90 ? "饥饿" : "伤病"));
            continue;
        }
        // 紧急打断：濒死需求优先于一切当前行为
        const Beh cur = static_cast<Beh>(ag.beh[i]);
        if (ag.thirst[i] > 80 && cur != Beh::Drink) {
            if (findDrinkSpot(i, 24) >= 0) startBehavior(i, Beh::Drink);
        } else if (ag.hunger[i] > 84 && cur != Beh::Forage && cur != Beh::EatStock) {
            startBehavior(i, world.stock.food > 0 ? Beh::EatStock : Beh::Forage);
        } else if (ag.health[i] < 25 && cur != Beh::Rest && ag.hunger[i] < 70 && ag.thirst[i] < 70) {
            startBehavior(i, Beh::Rest);
        }
    }
}

// ---------- 移动 ----------
void Sim::moveAgents(float dt) {
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i] || ag.pathState[i] != 2) continue;
        auto& p = ag.path[i];
        if (ag.pathAt[i] >= p.size()) { ag.pathState[i] = 3; continue; }
        const int t = p[ag.pathAt[i]];
        const float tx = (t % WORLD_W) + 0.5f, ty = (t / WORLD_W) + 0.5f;
        float dx = tx - ag.x[i], dy = ty - ag.y[i];
        const float d = std::sqrt(dx * dx + dy * dy);
        float sp = ag.speed[i] * travelFactor();   // 雨雪风暴与冬季拖慢行程
        if (ag.age[i] >= ELDER_AGE) sp *= 0.72f;   // 年长步速下降
        if (ag.fatigue[i] > 80) sp *= 0.7f;
        if (night()) sp *= 0.9f;
        const float step = sp * dt;
        if (d <= step) {
            ag.x[i] = tx; ag.y[i] = ty;
            ++ag.pathAt[i];
            if (ag.pathAt[i] >= p.size()) ag.pathState[i] = 3;
        } else {
            ag.x[i] += dx / d * step;
            ag.y[i] += dy / d * step;
        }
        ag.face[i] = (std::abs(dx) > std::abs(dy)) ? (dx > 0 ? 1 : 3) : (dy > 0 ? 2 : 0);
        ag.anim[i] = static_cast<uint8_t>((ag.anim[i] + 1) & 15);
    }
}

// ---------- 协程恢复 ----------
void Sim::resumeTasks(float dt) {
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i] || ag.task[i].done()) continue;
        ag.waitT[i] -= dt;
        if (ag.waitT[i] > 0) continue;
        ag.task[i].resume();
        if (ag.task[i].done()) {
            ag.task[i].reset();
            ag.beh[i] = static_cast<uint8_t>(Beh::Idle);
            ag.target[i] = -1;
            ag.pathState[i] = 0;
            ag.evalT[i] = 0;
        } else {
            ag.waitT[i] = ag.task[i].wait() * SIM_DT;
        }
    }
}

// ---------- 寻路辅助 ----------
void Sim::startWalk(int id, int goalTile) {
    ag.target[id] = goalTile;
    ag.pathState[id] = pf.request(id, goalTile) ? 1 : 4;
}

int Sim::findDrinkSpot(int id, int maxR) const {
    const int t = world.drink.nearest(static_cast<int>(ag.x[id]), static_cast<int>(ag.y[id]), maxR);
    return (t >= 0 && inColonyRange(id, t)) ? t : -1;
}

int Sim::findHutSite(int id) const {
    const Vec2 cc = colonyCenter(id);
    const int cx = static_cast<int>(cc.x), cy = static_cast<int>(cc.y);
    // 稀疏布置：与已有小屋保持 >=3 格间距，避免小屋连成「墙」
    // 把营地围死、逼迫所有寻路从直线捷径退化成 A*。
    // 按 id 错开起始半径，降低同一时刻多人都选中同一块空地的概率。
    const int r0 = 3 + (id % 11);
    for (int pass = 0; pass < 2; ++pass) {
    const int rBeg = pass ? 3 : r0,
              rEnd = pass ? r0 - 1 : static_cast<int>(COLONY_RADIUS) - 3;
    for (int r = rBeg; r <= rEnd; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int x = cx + dx, y = cy + dy;
                if (!world.walkable(x, y)) continue;
                // 不占用饮水点，保证 DrinkGrid 在生成后保持有效
                if (world.adjacentWater(x, y)) continue;
                const int t = tileIdx(x, y);
                if (world.res[t] != 0 || world.building[t] != 0) continue;
                bool tooClose = false;
                for (int oy = -2; oy <= 2 && !tooClose; ++oy)
                    for (int ox = -2; ox <= 2; ++ox) {
                        const int nx = x + ox, ny = y + oy;
                        if (inWorld(nx, ny) && world.isHut(nx, ny)) { tooClose = true; break; }
                    }
                if (!tooClose) return t;
            }
        }
    }
    }
    return -1;
}

// ---------- 效用 AI ----------
void Sim::evaluateAgents(float dt) {
    int evals = 0;
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        ag.evalT[i] -= dt;
        if (ag.evalT[i] > 0) continue;
        ag.evalT[i] = 0.45f + (i % 7) * 0.04f;   // 错峰重估
        // 正在执行动作（等待 > 0.3s）时不打断，紧急情形已在 updateNeeds 处理
        if (!ag.task[i].done() && ag.waitT[i] > 0.3f) continue;
        evaluateOne(i);
        ++evals;
    }
    stats.evals = evals;
}

void Sim::evaluateOne(int id) {
    const float hunger = ag.hunger[id], thirst = ag.thirst[id], fatigue = ag.fatigue[id];
    const float health = ag.health[id], happy = ag.happiness[id];
    const Beh cur = static_cast<Beh>(ag.beh[id]);
    const bool nt = night();

    const int bush = nearestFor(id, Res::Berry, 12);
    const bool bushOk = bush >= 0 && world.berryRipe[bush] == 1;
    const int tree = nearestFor(id, Res::Tree, 14);
    const int stone = nearestFor(id, Res::Stone, 14);
    const bool drinkOk = findDrinkSpot(id, 16) >= 0;
    const int partner = hash.nearestOther(ag, id, 9.f);
    const int pop = std::max(1, stats.pop);

    auto need = [](float v, float start) { return smooth01(start, 95.f, v); };
    std::array<float, static_cast<size_t>(Beh::COUNT)> s{};
    s[static_cast<size_t>(Beh::Drink)]       = drinkOk ? need(thirst, 28) * 1.35f : 0;
    s[static_cast<size_t>(Beh::Forage)]      = bushOk ? need(hunger, 26) * 1.15f : 0;
    s[static_cast<size_t>(Beh::EatStock)]    = world.stock.food > 0 ? need(hunger, 22) * 1.2f : 0;
    const float sleepDrive = need(fatigue, 42) + (nt ? 0.28f : 0.f);
    s[static_cast<size_t>(Beh::SleepHut)]    = ag.hut[id] >= 0 ? sleepDrive * 1.2f : 0;
    s[static_cast<size_t>(Beh::SleepGround)] = sleepDrive * 0.95f;
    s[static_cast<size_t>(Beh::Rest)]        = (health < 55 && hunger < 70 && thirst < 70)
        ? std::min(0.5f, (55 - health) / 55.f * 1.2f) : 0;
    s[static_cast<size_t>(Beh::Socialize)]   = (partner >= 0 && ag.socialCd[id] <= 0)
        ? (1.f - happy / 100.f) * 0.55f + 0.08f : 0;
    // 议事商量：全局冷却结束、附近有邻居、需求不紧急时发起；决议空缺时更渴望开会
    s[static_cast<size_t>(Beh::Discuss)]     = (partner >= 0 && councilCd_ <= 0
        && hunger < 70 && thirst < 70 && fatigue < 78)
        ? 0.22f + (1.f - happy / 100.f) * 0.22f
          + (decree.type == Decree::None ? 0.10f : 0.f) : 0;
    const bool needsOk = hunger < 65 && thirst < 65 && fatigue < 75;
    s[static_cast<size_t>(Beh::ChopWood)]    = (tree >= 0 && needsOk) ? (world.stock.wood < 40 ? 0.38f : 0.10f) : 0;
    // 石料阈值随人口放大，使采石—建屋—库存形成反馈环
    const int stoneTarget = std::max(8, pop / 12);
    s[static_cast<size_t>(Beh::GatherStone)] = (stone >= 0 && needsOk)
        ? (world.stock.stone < stoneTarget ? 0.30f : 0.05f) : 0;
    s[static_cast<size_t>(Beh::BuildHut)]    = (ag.hut[id] < 0 && world.stock.wood >= 6
        && world.stock.stone >= 2 && needsOk && hutCount < std::max(4, pop / 6))
        ? 0.30f + rng.f01() * 0.05f : 0;
    // 钓鱼随库存饱和衰减：避免全员钓鱼、食物无限暴涨
    const float foodSat = clampf(world.stock.food / (pop * 0.5f + 40.f), 0.f, 1.f);
    s[static_cast<size_t>(Beh::Fish)]        = (drinkOk && hunger > 20) ? 0.12f + 0.40f * (1.f - foodSat) : 0;
    s[static_cast<size_t>(Beh::Wander)]      = 0.12f + rng.f01() * 0.10f;
    s[static_cast<size_t>(Beh::Idle)]        = 0.05f;
    // 商量出的共识：在有效期内给对应劳动行为加分，形成可见的群体倾向
    switch (decree.type) {
        case Decree::Quarry:  s[static_cast<size_t>(Beh::GatherStone)] += 0.22f; break;
        case Decree::Lumber:  s[static_cast<size_t>(Beh::ChopWood)]    += 0.22f; break;
        case Decree::Fish:    s[static_cast<size_t>(Beh::Fish)]         += 0.18f; break;
        case Decree::Build:   s[static_cast<size_t>(Beh::BuildHut)]     += 0.20f; break;
        case Decree::Recover: s[static_cast<size_t>(Beh::Rest)]         += 0.16f;
                              s[static_cast<size_t>(Beh::SleepHut)]     += 0.10f; break;
        default: break;
    }
    s[static_cast<size_t>(cur)] += 0.07f;    // 滞回：避免行为抖动

    size_t best = 0;
    for (size_t k = 1; k < s.size(); ++k) if (s[k] > s[best]) best = k;
    const Beh b = static_cast<Beh>(best);
    if (b == cur && !ag.task[id].done()) return;   // 保持当前行为
    startBehavior(id, b);
}

void Sim::startBehavior(int id, Beh b) {
    // 本次 startBehavior 内创建的行为协程从该 agent 的池槽分配帧
    struct SlotScope {
        explicit SlotScope(int id) { Task::promise_type::setSlot(id); }
        ~SlotScope() { Task::promise_type::setSlot(-1); }
    } slotScope{id};
    ag.task[id].reset();
    ag.beh[id] = static_cast<uint8_t>(b);
    ag.target[id] = -1;
    ag.pathState[id] = 0;
    switch (b) {
        case Beh::Wander:      ag.task[id] = behWander(id); break;
        case Beh::Forage:      ag.task[id] = behForage(id); break;
        case Beh::EatStock:    ag.task[id] = behEatStock(id); break;
        case Beh::Drink:       ag.task[id] = behDrink(id); break;
        case Beh::SleepGround: ag.task[id] = behSleep(id, false); break;
        case Beh::SleepHut:    ag.task[id] = behSleep(id, true); break;
        case Beh::Socialize:   ag.task[id] = behSocialize(id); break;
        case Beh::ChopWood:    ag.task[id] = behChop(id); break;
        case Beh::GatherStone: ag.task[id] = behGather(id); break;
        case Beh::BuildHut:    ag.task[id] = behBuildHut(id); break;
        case Beh::Fish:        ag.task[id] = behFish(id); break;
        case Beh::Rest:        ag.task[id] = behRest(id); break;
        case Beh::Discuss:     ag.task[id] = behDiscuss(id); break;
        default: ag.waitT[id] = 0; ag.evalT[id] = 0.2f; return; // Idle：交给下次重估
    }
    ag.task[id].resume();
    ag.waitT[id] = ag.task[id].done() ? 0 : ag.task[id].wait() * SIM_DT;
    if (ag.task[id].done()) { ag.task[id].reset(); ag.beh[id] = static_cast<uint8_t>(Beh::Idle); ag.evalT[id] = 0; }
}

// ---------- 行为协程 ----------
// 约定：startWalk 后 while(排队/行进) co_yield 1；到达后执行动作 co_yield N。
// 注意：co_yield 之后一律用下标重新取数据（vector 可能因出生扩容）。

Task Sim::behWander(int id) {
    for (int t = 0; t < 6; ++t) {
        const int x = static_cast<int>(ag.x[id]) + rng.irange(-12, 12);
        const int y = static_cast<int>(ag.y[id]) + rng.irange(-12, 12);
        if (world.walkable(x, y)) {
            startWalk(id, tileIdx(x, y));
            while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
            if (ag.pathState[id] == 3) co_yield rng.irange(20, 80);
            co_return;
        }
    }
    co_yield 30;
}

Task Sim::behForage(int id) {
    const int jx = static_cast<int>(ag.x[id]) + rng.irange(-4, 4);
    const int jy = static_cast<int>(ag.y[id]) + rng.irange(-4, 4);
    const int bush = nearestFor(id, Res::Berry, 18, jx, jy);
    if (bush < 0 || world.berryRipe[bush] == 0) co_return;
    startWalk(id, bush);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 45;   // 采摘 1.5s
    if (world.res[bush] == static_cast<uint8_t>(Res::Berry) && world.berryRipe[bush] == 1) {
        world.berryRipe[bush] = 0;
        ag.hunger[id] = std::max(0.f, ag.hunger[id] - 38.f);
        ag.mood[id] += 2.f;
    }
}

Task Sim::behEatStock(int id) {
    startWalk(id, tileIdx(static_cast<int>(world.camp.x), static_cast<int>(world.camp.y)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 30;
    if (world.stock.food > 0) { --world.stock.food; ag.hunger[id] = std::max(0.f, ag.hunger[id] - 45.f); }
}

Task Sim::behDrink(int id) {
    const int spot = findDrinkSpot(id, 20);
    if (spot < 0) co_return;
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 40;
    ag.thirst[id] = std::max(0.f, ag.thirst[id] - 70.f);
}

Task Sim::behSleep(int id, bool inHut) {
    const int spot = inHut && ag.hut[id] >= 0 ? ag.hut[id]
        : tileIdx(static_cast<int>(world.camp.x), static_cast<int>(world.camp.y));
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    while (ag.fatigue[id] > 6.f) co_yield 30;   // 睡到解乏（需求层负责下降）
    ag.mood[id] += inHut ? 5.f : 2.f;
}

Task Sim::behSocialize(int id) {
    const int other = hash.nearestOther(ag, id, 10.f);
    if (other < 0) co_return;
    startWalk(id, tileIdx(static_cast<int>(ag.x[other]), static_cast<int>(ag.y[other])));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 60;   // 聊天 2s
    if (ag.alive[other] && dist2({ag.x[id], ag.y[id]}, {ag.x[other], ag.y[other]}) < 6.25f) {
        ag.mood[id] += 9.f; ag.mood[other] += 9.f;
        ag.socialCd[id] = 25.f; ag.socialCd[other] = 25.f;
    }
}

Task Sim::behChop(int id) {
    const int t = nearestFor(id, Res::Tree, 16);
    if (t < 0) co_return;
    startWalk(id, t);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;   // 伐木 3s
    if (world.res[t] == static_cast<uint8_t>(Res::Tree)) {
        world.setRes(t, Res::None);
        world.stock.wood += 3;
        ag.mood[id] += 1.f;
    }
}

Task Sim::behGather(int id) {
    const int t = nearestFor(id, Res::Stone, 16);
    if (t < 0) co_return;
    startWalk(id, t);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 100;
    if (world.res[t] == static_cast<uint8_t>(Res::Stone)) {
        world.setRes(t, Res::None);
        world.stock.stone += 2;
    }
}

Task Sim::behBuildHut(int id) {
    if (ag.hut[id] >= 0 || world.stock.wood < 6 || world.stock.stone < 2) co_return;
    const int site = findHutSite(id);
    if (site < 0) co_return;
    startWalk(id, site);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 150;   // 建造 5s
    if (world.building[site] == 0 && world.res[site] == 0
        && world.stock.wood >= 6 && world.stock.stone >= 2) {
        world.stock.wood -= 6;
        world.stock.stone -= 2;
        world.setBuilding(site, Building::Hut, id);
        ++hutCount;
        ag.hut[id] = static_cast<int16_t>(site);
        ag.mood[id] += 8.f;
        addLog("建成一座新小屋");
    }
}

Task Sim::behFish(int id) {
    const int spot = findDrinkSpot(id, 18);
    if (spot < 0) co_return;
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;   // 垂钓 3s
    if (rng.f01() < 0.9f) { world.stock.food += 1; ag.mood[id] += 2.f; }
    ag.hunger[id] = std::max(0.f, ag.hunger[id] - 8.f);
}

Task Sim::behRest(int id) {
    const int spot = ag.hut[id] >= 0 ? ag.hut[id]
        : tileIdx(static_cast<int>(world.camp.x), static_cast<int>(world.camp.y));
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;
    ag.health[id] = std::min(100.f, ag.health[id] + 12.f);
}

// 议事商量：走到邻居处 → 聚集 → 按当前 colony 缺口形成短期共识 → 广播影响全体行为
Task Sim::behDiscuss(int id) {
    const int other = hash.nearestOther(ag, id, 9.f);
    if (other < 0) co_return;
    startWalk(id, tileIdx(static_cast<int>(ag.x[other]), static_cast<int>(ag.y[other])));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 75;   // 商量 2.5s（协程挂起，不占每帧轮询）
    if (!ag.alive[id]) co_return;

    // 统计真正聚在一起的人，并给参与者心情/社交冷却反馈
    const float ax = ag.x[id], ay = ag.y[id];
    int participants = 0;
    hash.forEachInRect(static_cast<int>(ax) - 9, static_cast<int>(ay) - 9,
                       static_cast<int>(ax) + 9, static_cast<int>(ay) + 9, [&](int o) {
        if (!ag.alive[o] || dist2({ag.x[o], ag.y[o]}, {ax, ay}) > 81.f) return;
        ++participants;
        ag.mood[o] = std::min(20.f, ag.mood[o] + 4.f);
        ag.socialCd[o] = std::max(ag.socialCd[o], 20.f);
    });
    if (participants < 2 || councilCd_ > 0.f) co_return;   // 至少两人，且全局冷却已结束

    // 确定性议题：按当前库存 / 人口缺口选最紧迫的一项
    const int pop = std::max(1, stats.pop);
    const int stoneTarget = std::max(8, pop / 12);
    Decree d = Decree::Recover;
    if (world.stock.food < pop * 0.3f) d = Decree::Fish;
    else if (world.stock.stone < stoneTarget) d = Decree::Quarry;
    else if (world.stock.wood < 30) d = Decree::Lumber;
    else if (hutCount < std::max(4, pop / 6) && world.stock.wood >= 6 && world.stock.stone >= 2)
        d = Decree::Build;

    const int meetings = decree.meetings + 1;
    decree.type = d;
    decree.remain = DECREE_DURATION;
    decree.participants = participants;
    decree.meetings = meetings;
    councilCd_ = COUNCIL_COOLDOWN;
    addLog(std::to_string(participants) + " 位居民商量后决定：" + decreeName(d)
           + "（" + std::to_string(static_cast<int>(DECREE_DURATION)) + " 秒）");
}

// ---------- 主 tick ----------
// 数值健康自检：把任何非有限/越界的代理状态钳回合法域，防止单点 NaN 污染整局。
// 正常演化下不会触发任何修复（guardRepairs 恒为 0），因此不改变确定性。
void Sim::guardState() {
    const auto fix = [&](float& v, float lo, float hi, float fallback) {
        if (std::isfinite(v) && v >= lo && v <= hi) return;
        v = std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
        ++guardRepairs;
    };
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        // 上界刻意宽松：正常演化绝不触碰，只在 NaN/损坏存档的异常值上兜底，
        // 保证守卫不改变确定性（回归用指纹逐位校验）。
        fix(ag.x[i], 0.f, static_cast<float>(WORLD_W), world.camp.x);
        fix(ag.y[i], 0.f, static_cast<float>(WORLD_H), world.camp.y);
        fix(ag.age[i], 0.f, AGE_SPAN + 10.f * DAY_LEN, 0.f);
        for (float* p : {&ag.hunger[i], &ag.thirst[i], &ag.fatigue[i],
                         &ag.health[i], &ag.happiness[i]}) fix(*p, 0.f, 100.f, 50.f);
        fix(ag.speed[i], 0.f, 1e4f, 1.f);
        fix(ag.mood[i], -1e4f, 1e6f, 0.f);
        fix(ag.socialCd[i], 0.f, 1e8f, 0.f);
        fix(ag.waitT[i], 0.f, 1e8f, 0.f);
        if (ag.beh[i] >= static_cast<uint8_t>(Beh::COUNT)) {
            ag.beh[i] = static_cast<uint8_t>(Beh::Idle); ++guardRepairs;
        }
    }
    for (int* p : {&world.stock.food, &world.stock.wood, &world.stock.stone})
        if (*p < 0) { *p = 0; ++guardRepairs; }
}

void Sim::sampleHistory() {
    HistorySample s;
    s.time = time; s.day = day;
    s.pop = stats.pop; s.elders = stats.elders; s.huts = hutCount;
    s.food = world.stock.food; s.wood = world.stock.wood; s.stone = world.stock.stone;
    s.happy = stats.avgHappy;
    s.deaths = stats.deaths; s.meetings = decree.meetings;
    s.decree = static_cast<int>(decree.type);
    s.colonyCount = world.colonyCount();
    s.season = static_cast<int>(season());
    s.tradeDeals = tradeDeals;
    for (size_t k = 0; k < s.beh.size(); ++k)
        s.beh[k] = static_cast<uint16_t>(std::clamp(stats.behCounts[k], 0, 65535));
    if (history.size() < static_cast<size_t>(HISTORY_CAPACITY)) history.push_back(s);
    else { history[historyHead] = s; historyHead = (historyHead + 1) % HISTORY_CAPACITY; }
}

// 按时间顺序返回样本；limit>0 时取最近 limit 条
std::vector<HistorySample> Sim::orderedHistory(int limit) const {
    std::vector<HistorySample> out;
    out.reserve(history.size());
    const bool full = history.size() >= static_cast<size_t>(HISTORY_CAPACITY);
    for (size_t k = 0; k < history.size(); ++k)
        out.push_back(history[((full ? historyHead : 0) + k) % history.size()]);
    if (limit > 0 && out.size() > static_cast<size_t>(limit))
        out.erase(out.begin(), out.end() - limit);
    return out;
}

void Sim::tick() {
    const auto t0 = std::chrono::steady_clock::now();
    const float dt = SIM_DT;
    const float prev = time;
    time += dt;
    if (static_cast<int>(time / DAY_LEN) > static_cast<int>(prev / DAY_LEN)) {
        ++day;
        const Season prevSeason = static_cast<Season>(((day - 2) / SEASON_DAYS) % 4);
        weather = weatherForDay(day);
        weatherIntensity = 0.45f
            + static_cast<float>(climateHash(world.seed, day, 4) % 56) / 100.f;
        addLog("第 " + std::to_string(day) + " 天开始 · " + seasonName(season())
               + "季 · " + weatherName(weather));
        if (season() != prevSeason)
            addLog("季节更替：进入" + std::string(seasonName(season())) + "季（第 "
                   + std::to_string(year()) + " 年）");
    }

    // 季节 × 天气共同决定自然恢复速率
    float berryRate = 1.f, treeRate = 1.f;
    switch (season()) {
        case Season::Spring: berryRate = 1.10f; treeRate = 1.60f; break;
        case Season::Summer: berryRate = 1.50f; treeRate = 1.20f; break;
        case Season::Autumn: berryRate = 1.20f; treeRate = 0.90f; break;
        case Season::Winter: berryRate = 0.45f; treeRate = 0.30f; break;
        default: break;
    }
    switch (weather) {
        case Weather::Clear: berryRate *= 1.05f; break;
        case Weather::Rain:  berryRate *= 1.30f; treeRate *= 1.25f; break;
        case Weather::Snow:  berryRate *= 0.60f; break;
        case Weather::Fog:   berryRate *= 0.95f; break;
        case Weather::Storm: berryRate *= 0.70f; treeRate *= 0.80f; break;
        default: break;
    }
    natureAcc_ += dt;
    if (natureAcc_ >= 1.f) { world.natureTick(natureAcc_, rng, berryRate, treeRate); natureAcc_ = 0; }
    tickClimate();

    councilCd_ = std::max(0.f, councilCd_ - dt);
    if (decree.remain > 0.f) {
        decree.remain -= dt;
        if (decree.remain <= 0.f) {
            const int meetings = decree.meetings;
            decree = DecreeState{};
            decree.meetings = meetings;   // 累计议事次数跨决议保留
        }
    }

    hash.rebuild(ag);
    guardState();          // 先兜住历史/存档带入的异常值
    updateNeeds(dt);
    pf.process(world, ag);
    moveAgents(dt);
    resumeTasks(dt);
    evaluateAgents(dt);
    guardState();          // 再兜住本 tick 计算产生的异常值

    // 存粮缓慢损耗：给「食物充裕」一个自然上界，避免产出—库存正反馈
    decayAcc_ += dt;
    if (decayAcc_ >= 6.f) {
        decayAcc_ = 0;
        world.stock.food = std::max(0, world.stock.food - std::max(1, world.stock.food / 60));
    }

    // 出生：食物充足且整体幸福时人口增长
    birthAcc_ += dt;
    if (birthAcc_ >= 12.f) {
        birthAcc_ = 0;
        int pop = 0; float hs = 0;
        for (int i = 0; i < ag.cap; ++i) if (ag.alive[i]) { ++pop; hs += ag.happiness[i]; }
        if (pop < agentCap && world.stock.food >= 10 && pop > 0 && hs / pop > 45.f) {
            const int cx = static_cast<int>(world.camp.x), cy = static_cast<int>(world.camp.y);
            for (int t = 0; t < 12; ++t) {
                const int x = cx + rng.irange(-4, 4), y = cy + rng.irange(-4, 4);
                if (world.walkable(x, y) && world.building[tileIdx(x, y)] == 0) {
                    spawnAgent({x + 0.5f, y + 0.5f});
                    world.stock.food -= 3;
                    ++stats.births;
                    addLog("一位新居民加入营地");
                    break;
                }
            }
        }
    }

    // 统计
    stats.behCounts.fill(0);
    int pop = 0, elders = 0; float hs = 0;
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        ++pop; hs += ag.happiness[i];
        if (ag.age[i] >= ELDER_AGE) ++elders;
        ++stats.behCounts[ag.beh[i]];
    }
    stats.pop = pop;
    stats.elders = elders;
    stats.avgHappy = pop ? hs / pop : 0;

    if (++sampleAcc_ >= HISTORY_SAMPLE_TICKS) { sampleAcc_ = 0; sampleHistory(); }
    ++animTick_;    // 统一动画相位，所有前端共用同一时基

    const auto t1 = std::chrono::steady_clock::now();
    stats.tickMs = std::chrono::duration<float, std::milli>(t1 - t0).count();
}

// ---------- 存档（世界段 + 代理段，两段各自全量 CRC） ----------
namespace {
constexpr uint32_t AGNT_MAGIC = 0x41474E54; // "AGNT"
constexpr size_t AGNT_REC = 9 * sizeof(float) + 4 + 2 + 2 + 1; // 45（含 age）

// 第三段（可选）：全局大陆上的殖民地注册表。旧档没有这一段，载入时按主殖民地保底。
constexpr uint32_t COLO_MAGIC = 0x434C4E59;   // "CLNY"
constexpr uint32_t COLO_VERSION = 1;
constexpr size_t COLO_REC = 4 * 6 + COLONY_NAME_LEN;   // 48（id/x/y/day/time/tint + name）
struct ColoSegment {
    std::vector<uint8_t> bytes;
};
ColoSegment makeColonySegment(const World& w, const std::vector<uint8_t>& agColony, int nAg) {
    ColoSegment seg;
    auto& buf = seg.bytes;
    auto put = [&](const void* p, size_t k) {
        const auto* q = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), q, q + k);
    };
    const uint32_t magic = COLO_MAGIC, ver = COLO_VERSION;
    const int32_t count = w.colonyCount(), active = w.activeColony;
    put(&magic, 4); put(&ver, 4); put(&count, 4); put(&active, 4);
    for (const Colony& c : w.colonies) {
        const int32_t id = c.id, day = c.foundedDay;
        const float x = c.center.x, y = c.center.y, ft = c.foundedTime;
        const uint32_t tint = c.tint;
        put(&id, 4); put(&x, 4); put(&y, 4); put(&day, 4); put(&ft, 4); put(&tint, 4);
        put(c.name, COLONY_NAME_LEN);
    }
    const int32_t n = nAg;
    put(&n, 4);
    std::vector<uint8_t> own(static_cast<size_t>(nAg), 0);
    for (int i = 0; i < nAg && i < static_cast<int>(agColony.size()); ++i) own[i] = agColony[i];
    put(own.data(), own.size());
    const uint32_t sum = crc32(buf.data(), buf.size());
    put(&sum, 4);
    return seg;
}
}

bool Sim::save(const char* path) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    bool ok = world.saveTo(f, time, day);
    if (ok) {
        std::vector<uint8_t> buf;
        const int n = ag.cap;
        const uint64_t rs = rng.state();
        buf.reserve(16 + static_cast<size_t>(n) * AGNT_REC + 4);
        auto put = [&](const void* p, size_t k) {
            const auto* q = static_cast<const uint8_t*>(p);
            buf.insert(buf.end(), q, q + k);
        };
        put(&AGNT_MAGIC, 4); put(&n, 4); put(&rs, 8);
        for (int i = 0; i < n; ++i) {
            float rec[9] = {ag.x[i], ag.y[i], ag.age[i], ag.hunger[i], ag.thirst[i],
                            ag.fatigue[i], ag.health[i], ag.happiness[i], ag.mood[i]};
            put(rec, sizeof(rec));
            put(&ag.speed[i], 4);
            put(&ag.look[i], 2);
            // 存档仍用 2 字节：uint16 编码 tile，0xFFFF 表示 -1，不破坏旧档格式
            const uint16_t hv = ag.hut[i] < 0 ? 0xFFFFu : static_cast<uint16_t>(ag.hut[i]);
            put(&hv, 2);
            put(&ag.alive[i], 1);
        }
        const uint32_t sum = crc32(buf.data(), buf.size());
        put(&sum, 4);
        ok = std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
    }
    if (ok) {
        const ColoSegment seg = makeColonySegment(world, agColony, ag.cap);
        ok = std::fwrite(seg.bytes.data(), 1, seg.bytes.size(), f) == seg.bytes.size();
    }
    std::fclose(f);
    if (ok) addLog("世界已保存");
    return ok;
}

bool Sim::load(const char* path) {
    // 事务式载入：全部解析与校验在临时对象上完成，通过后才一次性提交，
    // 避免服务端热载入失败时留下半初始化的世界或代理数组。
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || static_cast<size_t>(sz) > 64ull * 1024 * 1024) { std::fclose(f); return false; }
    std::vector<uint8_t> file(static_cast<size_t>(sz));
    if (std::fread(file.data(), 1, file.size(), f) != file.size()) { std::fclose(f); return false; }
    std::fclose(f);

    constexpr size_t WORLD_LEN = 44 + 7ull * WORLD_W * WORLD_H + 4; // 世界段含 CRC
    if (file.size() < WORLD_LEN + 16 + 4) return false;

    // 1) 世界段 → 临时 World
    World tmpWorld;
    float t = 0; int d = 0;
    if (!tmpWorld.loadFromBytes(std::span<const uint8_t>(file.data(), WORLD_LEN), t, d)) return false;

    // 2) 代理段头 / CRC
    const uint8_t* p = file.data() + WORLD_LEN;
    uint32_t magic2 = 0; int n = 0; uint64_t rs = 0;
    std::memcpy(&magic2, p, 4);
    std::memcpy(&n, p + 4, 4);
    std::memcpy(&rs, p + 8, 8);
    if (magic2 != AGNT_MAGIC || n < 0 || n > MAX_AGENTS) return false;
    const size_t body = 16 + static_cast<size_t>(n) * AGNT_REC;
    if (file.size() - WORLD_LEN < body + 4) return false;
    uint32_t sum = 0;
    std::memcpy(&sum, p + body, 4);
    if (sum != crc32(p, body)) return false;

    // 3) 逐条解析到临时记录并校验（不触碰现有 ag）
    struct Rec { float v[9]; float speed; uint16_t look; uint16_t hut; uint8_t alive; };
    std::vector<Rec> recs(static_cast<size_t>(n));
    size_t o = 16;
    auto get = [&](void* dst, size_t k) { std::memcpy(dst, p + o, k); o += k; };
    for (int i = 0; i < n; ++i) {
        auto& r = recs[i];
        get(r.v, sizeof(r.v));
        get(&r.speed, 4); get(&r.look, 2); get(&r.hut, 2); get(&r.alive, 1);
        for (float v : r.v) if (!std::isfinite(v)) return false;
        if (r.v[0] < 0 || r.v[1] < 0 || r.v[0] > WORLD_W || r.v[1] > WORLD_H) return false;
        if (r.v[2] < 0 || r.v[2] > AGE_SPAN + 10.f * DAY_LEN) return false;   // age
        if (r.hut != 0xFFFFu && r.hut >= WORLD_W * WORLD_H) return false;
        if (r.alive > 1) return false;
    }

    // 3.5) 可选殖民地段（旧档无此段 → 主殖民地保底）
    std::vector<Colony> coloList;
    std::vector<uint8_t> own;
    int coloActive = 0;
    Vec2 coloCamp{};
    const size_t baseLen = WORLD_LEN + body + 4;
    const size_t remain = file.size() - baseLen;
    if (remain > 0) {
        const uint8_t* q = file.data() + baseLen;
        constexpr size_t fixed = 20;   // 段头(magic/ver/count/active) + nOwn 最少占位
        uint32_t magic = 0, ver = 0;
        int32_t count = 0, active = 0;
        if (remain < fixed + 4 || remain > 16 + static_cast<size_t>(MAX_COLONIES) * COLO_REC + 4 + MAX_AGENTS + 4)
            return false;
        std::memcpy(&magic, q, 4); std::memcpy(&ver, q + 4, 4);
        std::memcpy(&count, q + 8, 4); std::memcpy(&active, q + 12, 4);
        if (magic != COLO_MAGIC || ver != COLO_VERSION || count < 1 || count > MAX_COLONIES
            || active < 0 || active >= MAX_COLONIES) return false;
        const size_t recEnd = 16 + static_cast<size_t>(count) * COLO_REC;
        if (remain < recEnd + 4 + 4) return false;
        int32_t nOwn = 0;
        std::memcpy(&nOwn, q + recEnd, 4);
        if (nOwn != n || remain < recEnd + 4 + static_cast<size_t>(nOwn) + 4) return false;
        uint32_t cs = 0;
        std::memcpy(&cs, q + recEnd + 4 + nOwn, 4);
        if (cs != crc32(q, recEnd + 4 + nOwn)) return false;
        for (int k = 0; k < count; ++k) {
            const uint8_t* r = q + 16 + static_cast<size_t>(k) * COLO_REC;
            Colony c;
            std::memcpy(&c.id, r, 4);
            std::memcpy(&c.center.x, r + 4, 4); std::memcpy(&c.center.y, r + 8, 4);
            std::memcpy(&c.foundedDay, r + 12, 4); std::memcpy(&c.foundedTime, r + 16, 4);
            std::memcpy(&c.tint, r + 20, 4);
            std::memcpy(c.name, r + 24, COLONY_NAME_LEN);
            if (c.id < 0 || c.id >= MAX_COLONIES || !std::isfinite(c.center.x)
                || !std::isfinite(c.center.y) || c.center.x < 0 || c.center.y < 0
                || c.center.x >= WORLD_W || c.center.y >= WORLD_H
                || !std::isfinite(c.foundedTime)) return false;
            // 名称只允许干净的可打印字符，避免坏档把控制符/引号带进 JSON
            bool nameOk = false;
            for (int z = 0; z < COLONY_NAME_LEN; ++z) {
                const unsigned char ch = static_cast<unsigned char>(c.name[z]);
                if (ch == 0) { nameOk = true; break; }
                if (ch < 0x20 || ch == '"' || ch == '\\') return false;
            }
            if (!nameOk) c.name[COLONY_NAME_LEN - 1] = 0;
            coloList.push_back(c);
        }
        own.assign(q + recEnd + 4, q + recEnd + 4 + nOwn);
        for (uint8_t v : own) if (v >= count) return false;
        bool hasActive = false;
        for (const auto& c : coloList) if (c.id == active) { coloCamp = c.center; hasActive = true; break; }
        if (!hasActive) return false;
        coloActive = active;
    }

    // 4) 校验全部通过 → 一次性提交
    world = std::move(tmpWorld);
    if (!coloList.empty()) {
        world.colonies = std::move(coloList);
        world.activeColony = coloActive;
        world.camp = coloCamp;
        world.terrain.colonyCount = static_cast<uint32_t>(world.colonyCount());
    }
    agColony = std::move(own);
    if (static_cast<int>(agColony.size()) != n) agColony.assign(static_cast<size_t>(n), 0);
    ag.resize(0);
    ag.resize(n);
    for (int i = 0; i < n; ++i) {
        const auto& r = recs[i];
        ag.x[i] = r.v[0]; ag.y[i] = r.v[1]; ag.age[i] = r.v[2];
        ag.hunger[i] = r.v[3]; ag.thirst[i] = r.v[4]; ag.fatigue[i] = r.v[5];
        ag.health[i] = r.v[6]; ag.happiness[i] = r.v[7]; ag.mood[i] = r.v[8];
        ag.speed[i] = r.speed; ag.look[i] = r.look; ag.alive[i] = r.alive;
        ag.hut[i] = (r.hut == 0xFFFFu) ? -1 : static_cast<int32_t>(r.hut);
        ag.beh[i] = static_cast<uint8_t>(Beh::Idle);
        ag.face[i] = 2; ag.anim[i] = 0;
        ag.target[i] = -1; ag.waitT[i] = 0;
        ag.evalT[i] = (i % 13) * 0.03f; ag.socialCd[i] = 0;
        ag.pathAt[i] = 0; ag.pathState[i] = 0;
    }
    rng.setState(rs);            // 恢复随机流，同种子后续演化不再分叉
    rebuildFreeSlots();
    councilCd_ = 0; decree = DecreeState{};   // 议事状态属运行态，快照式载入后重新开会
    history.clear(); historyHead = 0; sampleAcc_ = 0;
    time = t; day = d;
    caravans.clear(); tradeDeals = 0; caravanAcc_ = 0;
    weather = weatherForDay(day);      // 天气可由 (seed, day) 纯函数重算，无需占存档
    weatherIntensity = 0.45f + static_cast<float>(climateHash(world.seed, day, 4) % 56) / 100.f;
    selected = -1;
    hutCount = 0;
    for (uint8_t bb : world.building) if (bb == static_cast<uint8_t>(Building::Hut)) ++hutCount;
    pf.clear();
    hash.rebuild(ag);
    stats = Stats{};
    stats.pop = 0;
    for (int i = 0; i < ag.cap; ++i) if (ag.alive[i]) ++stats.pop;
    addLog("世界已载入");
    return true;
}

} // namespace col

// ============================================================
// Sim.cpp —— 人群模拟实现
// ============================================================
#include <col/Sim.hpp>
#include <cstring>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>

namespace col {

namespace {
Beh planBehavior(PlanType p);   // 定义在下方「据点政体」段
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
size_t g_coroutineExceptions = 0;
}

// 行为协程里的异常（例如极端配置下的分配失败）不应把整个服务端/游戏带走。
// 异常对象在这里被释放，协程视为正常结束，帧由 resumeTasks 回收。
void Task::promise_type::unhandled_exception() noexcept {
    try { std::rethrow_exception(std::current_exception()); }
    catch (...) { ++g_coroutineExceptions; }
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
size_t coroutineExceptions() noexcept { return g_coroutineExceptions; }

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
        case Beh::Mate:        return "生育";
        case Beh::Appointed:   return "被任命";
        case Beh::Plan:        return "计划";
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

Beh decreeBehavior(Decree d) {
    switch (d) {
        case Decree::Quarry:  return Beh::GatherStone;
        case Decree::Lumber:  return Beh::ChopWood;
        case Decree::Fish:    return Beh::Fish;
        case Decree::Build:   return Beh::BuildHut;
        case Decree::Recover: return Beh::Rest;
        default:              return Beh::COUNT;   // 无决议：无目标行为
    }
}

// 旧档没有 CTX 段时按 look + seed 纯函数派生人格，不消耗随机流，确定性。
AgentContext deriveContext(uint16_t look, uint64_t seed) {
    AgentContext c;
    const uint64_t h = climateHash(seed ^ static_cast<uint64_t>(look), 17, 0x435458ull);
    c.caution     = static_cast<uint8_t>((h >> 0)  & 0xFF);
    c.sociability = static_cast<uint8_t>((h >> 8)  & 0xFF);
    c.attachment  = static_cast<uint8_t>((h >> 16) & 0xFF);
    c.industry    = static_cast<uint8_t>((h >> 24) & 0xFF);
    return c;
}

const char* councilReasonName(CouncilReason r) {
    switch (r) {
        case CouncilReason::FoodShortage:    return "粮食短缺";
        case CouncilReason::StoneShortage:   return "石料不足";
        case CouncilReason::WoodShortage:    return "木材不足";
        case CouncilReason::HousingShortage: return "住房不足";
        case CouncilReason::LowMorale:       return "士气低落";
        default:                             return "维持现状";
    }
}

CouncilReason reasonForDecree(Decree d) {
    switch (d) {
        case Decree::Fish:    return CouncilReason::FoodShortage;
        case Decree::Quarry:  return CouncilReason::StoneShortage;
        case Decree::Lumber:  return CouncilReason::WoodShortage;
        case Decree::Build:   return CouncilReason::HousingShortage;
        case Decree::Recover: return CouncilReason::LowMorale;
        default:              return CouncilReason::StatusQuo;
    }
}

// ---------- Agents ----------
void Agents::resize(int n) {
    // task 列持有协程所有权：先预留，避免扩容搬迁时触碰正在 resume 的帧
    // （小社群下生育会让 ag.cap 增长，旧实现偶发 use-after-free）。
    if (n > static_cast<int>(task.capacity())) task.reserve(static_cast<size_t>(n) + 16);
    // 模板 lambda + fold：SoA 所有列统一扩容，新增列只改这一处清单
    const auto grow = [n]<class... Vs>(Vs&... cols) { ((cols.resize(n)), ...); };
    grow(x, y, age,
         hunger, thirst, fatigue, health, happiness, mood, speed,
         alive, beh, face, anim, hut, target,
         waitT, evalT, socialCd, birthCd, look,
         task, path, pathAt, pathState);
    cap = n;
}

// ---------- AgentHash ----------
void AgentHash::rebuild(const Agents& ag) {
    // 三趟线性扫描：桶计数 → 前缀和 → 按桶填充 entries
    std::fill(offsets.begin(), offsets.end(), 0);
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int gx = std::clamp(tileCoord(ag.x[i], WORLD_W) / CELL, 0, CW - 1);
        const int gy = std::clamp(tileCoord(ag.y[i], WORLD_H) / CELL, 0, CH - 1);
        ++offsets[gy * CW + gx + 1];
    }
    for (int c = 0; c < CELLS; ++c) offsets[c + 1] += offsets[c];
    std::array<int, CELLS> cursor{};
    for (int c = 0; c < CELLS; ++c) cursor[c] = offsets[c];
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int gx = std::clamp(tileCoord(ag.x[i], WORLD_W) / CELL, 0, CW - 1);
        const int gy = std::clamp(tileCoord(ag.y[i], WORLD_H) / CELL, 0, CH - 1);
        const int c = gy * CW + gx;
        entries[cursor[c]++] = i;
    }
}
int AgentHash::nearestOther(const Agents& ag, int id, float maxDist) const {
    const int cx = std::clamp(tileCoord(ag.x[id], WORLD_W) / CELL, 0, CW - 1);
    const int cy = std::clamp(tileCoord(ag.y[id], WORLD_H) / CELL, 0, CH - 1);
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
        // 布雷森汉姆 stepping 的每一步都要在界内：越界坐标会让
        // biomeAt / passableFor 直接索引数组外内存。
        if (!inWorld(x, y)) return false;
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
            const int start = tileIdx(tileCoord(ag.x[id], WORLD_W), tileCoord(ag.y[id], WORLD_H));
            // came 链必须属于本次搜索世代且有步数上限：坏链会造成越界索引或死循环。
            bool ok = true;
            int t = goal;
            for (size_t steps = 0; t != start && t >= 0 && steps <= static_cast<size_t>(N); ++steps) {
                if (t >= N || stamp_[t] != cur_) { ok = false; break; }
                p.push_back(t);
                t = came_[t];
            }
            if (ok && t != start) ok = false;      // 步数耗尽也没走到起点
            if (!ok) {
                p.clear(); ag.pathState[id] = 4;   // 明确失败，不留半截路径
            } else {
                std::reverse(p.begin(), p.end());
                ag.pathAt[id] = 0; ag.pathState[id] = 2;
            }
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
        if (goal < 0 || goal >= N) { ag.pathState[id] = 4; continue; }
        const int sx = tileCoord(ag.x[id], WORLD_W), sy = tileCoord(ag.y[id], WORLD_H);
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
    while (log.size() > static_cast<size_t>(std::max(1, tuning.logCapacity))) log.pop_front();   // 生育/死因日志增多后仍留得住商队等低频事件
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

int Sim::spawnAgent(Vec2 pos, float age, int colony) {
    int id = -1;
    if (!freeSlots_.empty()) { id = freeSlots_.top(); freeSlots_.pop(); }
    if (id < 0) {
        if (ag.cap >= MAX_AGENTS) return -1;
        id = ag.cap;
        ag.resize(ag.cap + 1);
    }
    const bool newborn = age >= 0.f;   // 生育产生的新生儿：0 岁起算、体质更弱
    ag.x[id] = pos.x; ag.y[id] = pos.y;
    ag.age[id] = newborn ? 0.f : rng.range(SPAWN_AGE_MIN, SPAWN_AGE_MAX);
    ag.hunger[id] = newborn ? rng.range(5, 15) : rng.range(8, 38);
    ag.thirst[id] = newborn ? rng.range(5, 15) : rng.range(8, 38);
    ag.fatigue[id] = newborn ? 0.f : rng.range(4, 28);
    ag.health[id] = newborn ? rng.range(70, 85) : rng.range(82, 100);
    ag.happiness[id] = newborn ? rng.range(65, 80) : rng.range(55, 75);
    ag.mood[id] = 0;
    ag.speed[id] = 2.3f * rng.range(0.85f, 1.15f);
    ag.alive[id] = 1;
    ag.beh[id] = static_cast<uint8_t>(Beh::Idle);
    ag.face[id] = 2; ag.anim[id] = 0;
    ag.hut[id] = -1; ag.target[id] = -1;
    ag.waitT[id] = 0; ag.evalT[id] = rng.range(0, 0.5f); ag.socialCd[id] = rng.range(0, 10);
    // 新生儿需在成年后才可生育；初始居民错峰冷却，避免开局全员同时排队生育
    ag.birthCd[id] = newborn ? FERTILE_AGE_MIN : rng.range(0, BIRTH_COOLDOWN);
    ag.look[id] = static_cast<uint16_t>(rng.next() & 0xFFFF);
    ag.task[id].reset();
    ag.path[id].clear(); ag.pathAt[id] = 0; ag.pathState[id] = 0;
    if (static_cast<int>(agColony.size()) < ag.cap) agColony.resize(ag.cap, 0);
    if (static_cast<int>(sharedVis_.size()) < ag.cap) sharedVis_.resize(ag.cap, 0.f);
    if (static_cast<int>(ctx_.size()) < ag.cap) ctx_.resize(ag.cap);
    if (static_cast<int>(localCrowd_.size()) < ag.cap) localCrowd_.resize(ag.cap, 0.f);
    localCrowd_[id] = 0.f;
    agColony[id] = static_cast<uint8_t>(colony >= 0 ? colony : world.activeColony);
    sharedVis_[id] = 0.f;
    // 出生人格：由 (世界种子, 出生外观种子) 哈希派生，与旧档回填同源。
    // 刻意不额外消费 rng，避免新增机制把全局随机流基线整体推移。
    ctx_[id] = deriveContext(ag.look[id], world.seed);
    if (static_cast<int>(names_.size()) < ag.cap) names_.resize(ag.cap);
    if (static_cast<int>(parentA_.size()) < ag.cap) parentA_.resize(ag.cap, -1);
    if (static_cast<int>(parentB_.size()) < ag.cap) parentB_.resize(ag.cap, -1);
    names_[id] = makeAgentName(world.seed, ag.look[id], id, nameStyle_);
    parentA_[id] = -1; parentB_[id] = -1;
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
    natureAcc_ = 0; decayAcc_ = 0; govAcc_ = 0;
    councilCd_ = 0; decree = DecreeState{}; councilHistory.clear();
    sharedVis_.assign(static_cast<size_t>(ag.cap), 0.f);
    ctx_.assign(static_cast<size_t>(ag.cap), AgentContext{});
    names_.assign(static_cast<size_t>(ag.cap), std::string());
    parentA_.assign(static_cast<size_t>(ag.cap), -1);
    parentB_.assign(static_cast<size_t>(ag.cap), -1);
    colonyPops_.fill(0); colonyHuts_.fill(0); colonyCaps_.fill(0); colonyCrowd_.fill(0.f);
    localCrowd_.assign(static_cast<size_t>(ag.cap), 0.f);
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
    stats.pop = spawned;      // 首帧之前也要显示正确人口（旧实现要等第一个 tick）
    initGovernment();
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
    // 一次遍历统计全部据点人口：旧实现对每个据点各扫一遍 ag.cap（24×1200）
    std::array<int, MAX_COLONIES> pops{};
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int c = colonyOf(i);
        if (c >= 0 && c < MAX_COLONIES) ++pops[c];
    }
    for (size_t k = 0; k < world.colonies.size(); ++k) {
        const Colony& c = world.colonies[k];
        if (k) o += ',';
        o += "{\"id\":" + std::to_string(c.id)
           + ",\"name\":\"" + world.colonyName(c.id) + "\""
           + ",\"x\":" + std::to_string(static_cast<int>(c.center.x))
           + ",\"y\":" + std::to_string(static_cast<int>(c.center.y))
           + ",\"day\":" + std::to_string(c.foundedDay)
           + ",\"tint\":" + std::to_string(c.tint)
           + ",\"pop\":" + std::to_string(c.id >= 0 && c.id < MAX_COLONIES ? pops[c.id] : 0)
           + ",\"food\":" + std::to_string(c.stock.food)
           + ",\"wood\":" + std::to_string(c.stock.wood)
           + ",\"stone\":" + std::to_string(c.stock.stone) + "}";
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
    const int src = world.activeColony;
    const Stockpile& srcStock = colonyStock(src);
    if (srcStock.food < COLONY_FOOD_COST || srcStock.wood < COLONY_WOOD_COST
        || srcStock.stone < COLONY_STONE_COST) return -1;
    if (colonyPop(src) < COLONY_SETTLERS + 4) return -1;

    // 可达性：必须与当前营地同块连通陆地，不能把据点开在够不着的荒岛。
    // 复用 World 的连通陆掩码（生成期由最大连通域直接给出，载入/建屋后懒重建），
    // 不再每次建城做一次全图 BFS + 64KB 临时分配。
    world.ensureReach();
    if (t >= static_cast<int>(world.reach.size()) || !world.reach[t]) return -1;

    // 定居者：从当前殖民地挑出 COLONY_SETTLERS 名居民，迁到新中心附近
    std::vector<int> settlers;
    for (int i = 0; i < ag.cap && static_cast<int>(settlers.size()) < COLONY_SETTLERS; ++i)
        if (ag.alive[i] && colonyOf(i) == src) settlers.push_back(i);
    if (static_cast<int>(settlers.size()) < COLONY_SETTLERS) return -1;

    // 最小未用 id：旧实现取 back().id + 1，载入稀疏/乱序 id 的档后可能 >= MAX_COLONIES
    std::array<bool, MAX_COLONIES> used{};
    for (const auto& e : world.colonies)
        if (e.id >= 0 && e.id < MAX_COLONIES) used[e.id] = true;
    int id = -1;
    for (int k = 0; k < MAX_COLONIES; ++k) if (!used[k]) { id = k; break; }
    if (id < 0) return -1;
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
    Stockpile& pay = colonyStock(src);
    pay.food -= COLONY_FOOD_COST;
    pay.wood -= COLONY_WOOD_COST;
    pay.stone -= COLONY_STONE_COST;
    world.colonies.push_back(c);
    world.rebuildColonyIndex();
    world.terrain.colonyCount = static_cast<uint32_t>(world.colonies.size());

    // 迁移：清掉旧路径/协程/小屋归属，落到新中心附近「可达且在据点半径内」的格。
    // 旧实现只查 walkable，可能把居民丢进被悬崖/河流隔开的孤岛格而永久卡住。
    world.ensureReach();
    int placed = 0;
    for (int k = 0; k < static_cast<int>(settlers.size()); ++k) {
        const int a = settlers[k];
        bool landed = false;
        for (int try_ = 0; try_ < 24; ++try_) {
            const int nx = x + rng.irange(-4, 4), ny = y + rng.irange(-4, 4);
            if (!inWorld(nx, ny) || !world.walkable(nx, ny)) continue;
            const int j = tileIdx(nx, ny);
            if (j >= static_cast<int>(world.reach.size()) || !world.reach[j]) continue;
            if (dist2({nx + 0.5f, ny + 0.5f}, c.center) > COLONY_RADIUS * COLONY_RADIUS) continue;
            ag.x[a] = nx + 0.5f; ag.y[a] = ny + 0.5f;
            landed = true;
            break;
        }
        if (!landed) { ag.x[a] = c.center.x; ag.y[a] = c.center.y; }  // 中心已验可达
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
    initGovernment(id);   // 新据点从迁出居民中立初代首领、立首期计划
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
            Stockpile& dst = colonyStock(c.to);
            if (c.goodsType == 1) dst.wood += c.goods;
            else                  dst.stone += c.goods;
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
    const int src = world.activeColony;
    if (colonyStock(src).food <= CARAVAN_FOOD_COST + 10) return;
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
    colonyStock(src).food -= c.cargo;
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

void Sim::killAgent(int id, const char* cause, bool selfCoroutine) {
    ag.alive[id] = 0;
    freeSlots_.push(id);
    if (!selfCoroutine) ag.task[id].reset();
    ag.pathState[id] = 0;
    if (ag.hut[id] >= 0) {
        const int site = ag.hut[id];
        const int cid = colonyOf(id);
        world.hutOwner[site] = -1;
        ag.hut[id] = -1;
        // 房屋继承：屋主去世后小屋建筑仍在，交给同据点无房、离屋最近的居民。
        // 旧实现直接 --hutCount 报废，导致「建筑还在、承载量下降、无房者无法入住、
        // 生育门槛 ag.hut>=0 永久锁死」的单调人口衰减死锁。
        // 一屋多住：屋主去世后若还有同屋住户，只把屋主位交给其中一人（房屋不拆）。
        int resident = -1;
        for (int k = 0; k < ag.cap; ++k)
            if (ag.alive[k] && ag.hut[k] == site) { resident = k; break; }
        int heir = -1;
        float best = 1e30f;
        const float hx = static_cast<float>(site % WORLD_W) + 0.5f;
        const float hy = static_cast<float>(site / WORLD_W) + 0.5f;
        if (resident < 0) {
            for (int k = 0; k < ag.cap; ++k) {
                if (!ag.alive[k] || ag.hut[k] >= 0 || colonyOf(k) != cid) continue;
                const float d = dist2({ag.x[k], ag.y[k]}, {hx, hy});
                if (d < best) { best = d; heir = k; }
            }
        }
        if (resident >= 0) {
            world.hutOwner[site] = static_cast<int16_t>(resident);  // hutCount 不变
        } else if (heir >= 0) {
            ag.hut[heir] = site;
            world.hutOwner[site] = static_cast<int16_t>(heir);  // hutCount 不变：房屋没有消失
        } else {
            // 无人可继承才真正拆除，避免留下永不生效的「幽灵小屋」
            world.setBuilding(site, Building::None, -1);
            --hutCount;
        }
    }
    if (selected == id) selected = -1;
    ++stats.deaths;
    if (std::strcmp(cause, "脱水") == 0) ++stats.deathsThirst;
    else if (std::strcmp(cause, "饥饿") == 0) ++stats.deathsHunger;
    else if (std::strcmp(cause, "衰老") == 0) ++stats.deathsAge;
    else if (std::strcmp(cause, "疫病") == 0) ++stats.deathsDisease;
    else if (std::strcmp(cause, "失温") == 0) ++stats.deathsCold;
    else if (std::strcmp(cause, "过劳") == 0) ++stats.deathsExhaustion;
    else if (std::strcmp(cause, "难产") == 0) ++stats.deathsBirth;
    addLog("一位居民死亡（" + std::string(cause) + "）");
    const int cid0 = colonyOf(id);
    if (cid0 >= 0 && cid0 < MAX_COLONIES && gov_[cid0].leader == id)
        succeedLeader(cid0, id);
}

// ---------- 住房分配（一屋多住） ----------
// 每间小屋 HUT_RESIDENTS 个床位，与「每屋 +4 承载量」的设定严格对齐：
// 承载量按小屋座数统计，床位按实际住户统计，两者不会互相放大。
// 低频错峰执行、不消费 rng、不改存档格式（ag.hut 仍是每代理一个 tile）。
void Sim::assignHutResidents() {
    std::map<int, int> load;   // tile -> 当前住户数（有序容器保证确定性）
    for (int i = 0; i < ag.cap; ++i)
        if (ag.alive[i] && ag.hut[i] >= 0) ++load[ag.hut[i]];
    if (load.empty()) return;
    constexpr float kMaxD2 = 14.f * 14.f;   // 入住半径，避免居民被分到据点另一头
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i] || ag.hut[i] >= 0) continue;
        if (ag.age[i] < FERTILE_AGE_MIN || ag.age[i] >= FERTILE_AGE_MAX) continue;
        int best = -1;
        float bd = kMaxD2;
        for (auto& [site, n] : load) {
            if (n >= HUT_RESIDENTS || !inColonyRange(i, site)) continue;
            const float d = dist2({ag.x[i], ag.y[i]},
                {static_cast<float>(site % WORLD_W) + 0.5f,
                 static_cast<float>(site / WORLD_W) + 0.5f});
            if (d < bd) { bd = d; best = site; }
        }
        if (best >= 0) { ag.hut[i] = best; ++load[best]; }
    }
}

// ---------- 需求 ----------
void Sim::updateNeeds(float dt) {
    // 一次遍历同时统计各据点人口与房屋，推导「单位面积容人限制」的承载量；
    // 不新增 O(cap) 遍历，效用评分 / 生育 / 帧诊断都复用这份缓存。
    std::array<int, MAX_COLONIES> pops{}, huts{};
    // 一屋多住后「有房人数」不再等于「小屋座数」；用世代戳去重，按座数统计承载量。
    // 位图只在 stamp 溢出时清零，不增加每 tick 的 O(全图) 清零成本。
    if (static_cast<int>(hutSeen_.size()) < WORLD_W * WORLD_H)
        hutSeen_.assign(static_cast<size_t>(WORLD_W) * WORLD_H, 0u);
    if (++hutSeenStamp_ == 0u) { std::fill(hutSeen_.begin(), hutSeen_.end(), 0u); hutSeenStamp_ = 1u; }
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const int c = colonyOf(i);
        if (c >= 0 && c < MAX_COLONIES) {
            ++pops[c];
            if (ag.hut[i] >= 0 && hutSeen_[ag.hut[i]] != hutSeenStamp_) {
                hutSeen_[ag.hut[i]] = hutSeenStamp_;
                ++huts[c];
            }
        }
    }
    colonyPops_ = pops; colonyHuts_ = huts;
    // 低频入住分配：让空床位被同据点成年人使用，不消费 rng、不改存档格式。
    if (animTick_ % HUT_ASSIGN_PERIOD == 0) assignHutResidents();
    constexpr float kPi = 3.14159265f;
    for (int c = 0; c < MAX_COLONIES; ++c) {
        const int base = static_cast<int>(kPi * COLONY_RADIUS * COLONY_RADIUS / COLONY_AREA_PER_PERSON);
        const int cap = std::max(MIN_COLONY_CAPACITY, base + HUT_CAPACITY_BONUS * huts[c]);
        colonyCaps_[c] = cap;
        colonyCrowd_[c] = std::min(CROWD_MAX_PRESSURE,
            std::max(0.f, static_cast<float>(pops[c]) / static_cast<float>(cap) - 1.f));
    }
    // 局部密度每 12 tick 错峰刷新一次：既让疫病能感知人群聚集，又不让每人每帧扫空间桶
    if (static_cast<int>(localCrowd_.size()) < ag.cap) localCrowd_.resize(ag.cap, 0.f);
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i] || (animTick_ + static_cast<uint64_t>(i)) % 12 != 0) continue;
        localCrowd_[i] = static_cast<float>(localCrowd(
            tileCoord(ag.x[i], WORLD_W), tileCoord(ag.y[i], WORLD_H)));
    }
    // 恶劣天气下无屋、夜间且体弱者会失温；天气强度每日变化但此刻为常量
    const bool coldSnap = (season() == Season::Winter || weather == Weather::Snow
                           || weather == Weather::Storm) && night();
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const Stockpile& st = agentStock(i);
        const float foodSafety = 6.f * clampf(
            st.food / (pops[colonyOf(i)] * 0.4f + 1.f), 0.f, 1.f);
        ag.age[i] += dt;
        // 寿终正寝：年龄超过个体寿命上限直接走统一的死亡路径
        if (ag.age[i] >= lifeSpanOf(i)) { killAgent(i, "衰老"); continue; }
        const bool elder = ag.age[i] >= ELDER_AGE;
        const bool sleeping = ag.beh[i] == static_cast<uint8_t>(Beh::SleepGround)
                           || ag.beh[i] == static_cast<uint8_t>(Beh::SleepHut);
        const float meta = sleeping ? 0.4f : 1.f;
        ag.birthCd[i] = std::max(0.f, ag.birthCd[i] - dt);
        ag.hunger[i] = clampf(ag.hunger[i] + 0.5f * meta * dt, 0, 100);
        ag.thirst[i] = clampf(ag.thirst[i] + 0.50f * meta * dt, 0, 100);  // 与远行补水里程匹配
        if (sleeping) ag.fatigue[i] = clampf(ag.fatigue[i] - 7.f * dt, 0, 100);
        else          ag.fatigue[i] = clampf(ag.fatigue[i] + 0.55f * dt, 0, 100);

        float dh = 0;
        // 分通道记录本 tick 的衰减强度：死因按主导通道归因，而不是只看死时需求阈值。
        float dHunger = 0, dThirst = 0, dEpidemic = 0, dCold = 0, dExhaust = 0;
        if (ag.hunger[i] > 95) { dHunger = 1.8f; dh -= dHunger; }
        if (ag.thirst[i] > 95) { dThirst = 1.8f; dh -= dThirst; }
        if (ag.hunger[i] < 65 && ag.thirst[i] < 65) dh += 0.9f + (sleeping ? 0.6f : 0.f);
        // 老年体力衰退：越接近寿命上限衰减越快，但最终由「寿终」统一收口
        if (elder) dh -= 0.10f + 0.26f * smooth01(ELDER_AGE, lifeSpanOf(i), ag.age[i]);
        // ---- 新增死亡因素：都是确定性的健康衰减通道，最终统一由 health<=0 收口 ----
        const int cid = colonyOf(i);
        const float crowd = crowdOf(cid);
        const float local = (i < static_cast<int>(localCrowd_.size())) ? localCrowd_[i] : 0.f;
        // 疫病：以局部密度为主因、据点超载为放大器，有屋者获得防疫缓冲。
        // 旧实现用 crowd*(0.6+0.4*local)，超载钳位 1.5 时几乎人人恒定扣 1.35~1.9 血/秒，
        // 于是默认 800 人开局两天内被「设计性超载」屠杀 170+，且没有任何缓解路径。
        const float epidemic = 0.65f * crowd * (0.25f + 0.75f * std::min(1.5f, local / static_cast<float>(LOCAL_DENSITY_MAX)))
            * (ag.hut[i] >= 0 ? 0.55f : 1.f);
        dEpidemic = CROWD_HEALTH_DRAIN * epidemic;
        dh -= dEpidemic;
        // 失温：冬季/雪/风暴 + 夜间 + 无屋 + 天气强度；有屋者完全免疫
        const bool cold = coldSnap && ag.hut[i] < 0;
        if (cold) { dCold = COLD_HEALTH_DRAIN * (0.5f + 0.5f * weatherIntensity); dh -= dCold; }
        // 过劳：疲劳爆表还在劳作
        const bool exhaust = !sleeping && ag.fatigue[i] > EXHAUST_FATIGUE;
        if (exhaust) { dExhaust = EXHAUST_HEALTH_DRAIN; dh -= dExhaust; }
        ag.health[i] = clampf(ag.health[i] + dh * dt, 0, 100);

        ag.mood[i] = std::max(0.f, ag.mood[i] - 1.2f * dt);
        ag.socialCd[i] = std::max(0.f, ag.socialCd[i] - dt);
        if (i < static_cast<int>(sharedVis_.size()))
            sharedVis_[i] = std::max(0.f, sharedVis_[i] - dt);   // 共享知识会随时间遗忘
        if (i < static_cast<int>(ctx_.size())) {
            AgentContext& c = ctx_[i];
            c.goalAvoid = std::max(0.f, c.goalAvoid - dt);
            c.known *= 1.f - std::min(1.f, dt / CTX_KNOWN_DECAY);
            c.outcome *= 1.f - std::min(1.f, dt / CTX_OUTCOME_DECAY);
        }
        const float target = clampf(
            78.f - 0.35f * ag.hunger[i] - 0.35f * ag.thirst[i] - 0.25f * ag.fatigue[i]
            - 0.4f * (100.f - ag.health[i]) + (ag.hut[i] >= 0 ? 8.f : 0.f)
            + (elder ? 4.f : 0.f) + foodSafety + ag.mood[i] + moraleBias()
            - CROWD_MOOD_PENALTY * std::min(1.f, crowd),
            0.f, 100.f);
        // 幸福是长期情绪，不是即时需求镜像：时间常数从 4s 拉到 ~28s，
        // 否则全员同步进食/饮水会让 avgHappy 在 10~97 之间群体振荡，
        // 连带把 happy>50 的生育门槛变成随机开关。
        ag.happiness[i] += (target - ag.happiness[i]) * std::min(1.f, dt * 0.035f);

        if (ag.health[i] <= 0) {
            // 主导死因：按本 tick 各衰减通道的强度取最大者。
            // 旧实现只看死时的需求阈值（thirst>90 一律算脱水），慢性拥挤/环境压力
            // 把健康压到低位后被一次口渴收尾，统计会系统性高估脱水、掩盖真实压力源。
            const char* cause = "伤病";
            float worst = 0.f;
            auto pick = [&](float d, const char* c) { if (d > worst) { worst = d; cause = c; } };
            pick(dThirst, "脱水"); pick(dHunger, "饥饿"); pick(dCold, "失温");
            pick(dExhaust, "过劳"); pick(dEpidemic, "疫病");
            if (worst <= 0.f) {  // 健康已空但本 tick 无显性通道：退回旧阈值口径兜底
                if (ag.thirst[i] > 90) cause = "脱水";
                else if (ag.hunger[i] > 90) cause = "饥饿";
                else if (cold) cause = "失温";
                else if (exhaust) cause = "过劳";
                else if (crowd > 0.35f) cause = "疫病";
            }
            killAgent(i, cause);
            continue;
        }
        // 紧急打断：濒死需求优先于一切当前行为
        const Beh cur = static_cast<Beh>(ag.beh[i]);
        if (ag.thirst[i] > 80 && cur != Beh::Drink) {
            if (findDrinkSpot(i, 48, true) >= 0) startBehavior(i, Beh::Drink);
        } else if (ag.hunger[i] > 84 && cur != Beh::Forage && cur != Beh::EatStock) {
            startBehavior(i, agentStock(i).food > 0 ? Beh::EatStock : Beh::Forage);
        } else if (ag.fatigue[i] > EXHAUST_FATIGUE
                   && cur != Beh::SleepHut && cur != Beh::SleepGround
                   && cur != Beh::Drink && cur != Beh::Forage && cur != Beh::EatStock) {
            // 长动作协程（伐木/建造 3~5s）期间效用重估会被挂起，疲劳爆表却没人叫停；
            // 实况中期一次过劳死亡上百人。补一条与饥渴同级的紧急打断，
            // 但不抢正在补水/进食的生存行为，否则两条打断会互相抖动，谁都完成不了。
            startBehavior(i, ag.hut[i] >= 0 ? Beh::SleepHut : Beh::SleepGround);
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
            // 统一记忆钩子：走到目标算成功；寻路失败或没找到目标算失败并短期回避。
            // pathState 在 startBehavior 里被重置，此处仍是本次协程最后的结果。
            rememberOutcome(i, ag.pathState[i] == 3,
                            ag.pathState[i] == 3 ? -1 : ag.target[i]);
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
void Sim::startWalk(int id, int goalTile, bool urgent) {
    ag.target[id] = goalTile;
    // 记忆：刚失败过的目标短期内不再重试，避免居民反复撞同一块不可达资源；
    // 求生饮水（urgent）豁免回避，否则失败记忆会把口渴者锁死在原地直至脱水。
    if (!urgent && id < static_cast<int>(ctx_.size())) {
        const AgentContext& c = ctx_[id];
        if (c.goalAvoid > 0.f && c.lastGoal == static_cast<uint16_t>(goalTile)) {
            ag.pathState[id] = 4; return;
        }
    }
    ag.pathState[id] = pf.request(id, goalTile) ? 1 : 4;
}

int Sim::findDrinkSpot(int id, int maxR, bool urgent) const {
    const int r = urgent ? maxR : std::min(maxR, visionRadius(id));
    const int ax = tileCoord(ag.x[id], WORLD_W), ay = tileCoord(ag.y[id], WORLD_H);
    const int t = world.drink.nearest(ax, ay, r);
    if (t >= 0 && inColonyRange(id, t)) return t;
    // 最近饮水点常落在据点边界外（河流延伸出活动半径）。旧实现是「取最近点再
    // 单次范围过滤」，一旦最近点越界就直接判无水可喝；实况里口渴者因此大量脱水。
    // 求生状态下回退到据点内的公共水源（营地水点），普通决策仍严格受视野约束。
    if (urgent) {
        const Vec2 c = colonyCenter(id);
        const int fallback = world.drink.nearest(tileCoord(c.x, WORLD_W), tileCoord(c.y, WORLD_H),
                                                 static_cast<int>(COLONY_RADIUS));
        if (fallback >= 0 && inColonyRange(id, fallback)) return fallback;
    }
    return -1;
}

int Sim::findHutSite(int id) const {
    const Vec2 cc = colonyCenter(id);
    const int cx = tileCoord(cc.x, WORLD_W), cy = tileCoord(cc.y, WORLD_H);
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
        ag.evalT[i] = tuning.aiEvalInterval + (i % 7) * tuning.aiEvalStagger;   // 错峰重估（可热更新）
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
    const int tree = nearestFor(id, Res::Tree, decreeRadius(Beh::ChopWood, 14));
    const int stone = nearestFor(id, Res::Stone, decreeRadius(Beh::GatherStone, 14));
    const bool drinkOk = findDrinkSpot(id, decreeRadius(Beh::Fish, 16)) >= 0;
    const int partner = hash.nearestOther(ag, id, 9.f);
    const int pop = std::max(1, stats.pop);
    const Stockpile& st = agentStock(id);

    auto need = [](float v, float start) { return smooth01(start, 95.f, v); };
    std::array<float, static_cast<size_t>(Beh::COUNT)> s{};
    // 需求曲线前移：旧曲线 thirst=50 时仅 0.13，远低于闲逛/伐木，居民不会补水，
    // 等 thirst>80 才靠紧急打断，此时常已远离水源 + A* 队列积压而渴死。
    // 口渴预警（>45）时允许按求生半径想起营地水源，低口渴仍严格受视野约束。
    const bool drinkFar = thirst > 45.f && findDrinkSpot(id, 48, true) >= 0;
    s[static_cast<size_t>(Beh::Drink)]       = (drinkOk || drinkFar)
        ? need(thirst, 20.f) * 1.8f : 0;
    s[static_cast<size_t>(Beh::Forage)]      = bushOk ? need(hunger, 26) * 1.15f : 0;
    s[static_cast<size_t>(Beh::EatStock)]    = st.food > 0 ? need(hunger, 22) * 1.2f : 0;
    const float sleepDrive = need(fatigue, 42) + (nt ? 0.28f : 0.f);
    s[static_cast<size_t>(Beh::SleepHut)]    = ag.hut[id] >= 0 ? sleepDrive * 1.2f : 0;
    s[static_cast<size_t>(Beh::SleepGround)] = sleepDrive * 0.95f;
    s[static_cast<size_t>(Beh::Rest)]        = (health < 55 && hunger < 70 && thirst < 70)
        ? std::min(0.5f, (55 - health) / 55.f * 1.2f) : 0;
    s[static_cast<size_t>(Beh::Socialize)]   = (partner >= 0 && ag.socialCd[id] <= 0)
        ? (1.f - happy / 100.f) * 0.55f + 0.08f : 0;
    // 议事商量：冷却结束、决议空缺、附近有邻居、需求不紧急时发起。
    // 与 behDiscuss 的入口校验保持一致，决议期内不再让全员排队空跑寻路。
    s[static_cast<size_t>(Beh::Discuss)]     = (partner >= 0 && councilCd_ <= 0
        && decree.type == Decree::None && hunger < 70 && thirst < 70 && fatigue < 78)
        ? 0.22f + (1.f - happy / 100.f) * 0.22f + 0.10f : 0;
    const bool needsOk = hunger < 65 && thirst < 65 && fatigue < 75;
    // 食物安全度按人口日粮需求归一：旧口径 pop*0.5+40 让 300 人时 190 粮就算「饱和」，
    // 而实际 300 人每 90 秒要吃掉约 200 粮，短缺信号来得太晚。
    const float foodSat = clampf(st.food / (pop * 1.2f + 40.f), 0.f, 1.f);
    const float laborFood = 0.15f + 0.85f * foodSat;   // 缺粮时更坚决地把人力从基建让给产粮
    // 住房缺口驱动伐木：旧实现 wood<40 才给 0.38，wood 归零后仍常低于钓鱼/闲逛评分，
    // 加上视野内树木被采光，建屋因 wood>=6 永不触发，承载量再也涨不回来。
    const int hutTarget = std::max(4, pop / 6);
    const int hutGap = std::max(0, hutTarget - hutCount);
        // 木材目标封顶：旧式 hutGap 驱动让目标恒在数百，chop 永远满额抢走产粮人力。
    // 只按「近期可建的几间屋」备料，达标后评分回落，人力自然回流捕鱼/采集。
    const int woodTarget = std::max(18, 6 * std::min(hutGap + 1, 4));
    s[static_cast<size_t>(Beh::ChopWood)] = (tree >= 0 && needsOk)
        ? (0.18f + 0.55f * (1.f - clampf(st.wood / static_cast<float>(woodTarget), 0.f, 1.f)))
          * laborFood : 0;
    // 石料阈值随人口放大，使采石—建屋—库存形成反馈环
    const int stoneTarget = std::max(8, pop / 12);
    s[static_cast<size_t>(Beh::GatherStone)] = (stone >= 0 && needsOk)
        ? (st.stone < stoneTarget ? 0.30f : 0.05f) * laborFood : 0;
    s[static_cast<size_t>(Beh::BuildHut)]    = (ag.hut[id] < 0 && st.wood >= 6
        && st.stone >= 2 && needsOk && hutCount < std::max(4, pop / 6))
        ? 0.30f + rng.f01() * 0.05f : 0;
    // 钓鱼随库存饱和衰减：避免全员钓鱼、食物无限暴涨。
    // 缺粮时放宽到求生半径的公共水点（集体去河边捕鱼），评分与 behFish 执行同口径。
    const bool fishSpot = drinkOk || (foodSat < 0.6f && findDrinkSpot(id, 48, true) >= 0);
    s[static_cast<size_t>(Beh::Fish)]        = (fishSpot && hunger > 20)
        ? 0.12f + 0.55f * (1.f - foodSat) : 0;
    // 生育：必须由居民主动发起，且满足住房 / 存粮 / 局部密度等硬门槛。
    // 与 behMate 的入口校验保持同一口径，避免选中却找不到可执行条件。
    const int cid = colonyOf(id);
    const float localHere = (id < static_cast<int>(localCrowd_.size())) ? localCrowd_[id] : 0.f;
    const bool fertile = ag.age[id] >= FERTILE_AGE_MIN && ag.age[id] < FERTILE_AGE_MAX
        && ag.birthCd[id] <= 0.f && partner >= 0 && ag.hut[id] >= 0
        && hunger < 45 && thirst < 45 && fatigue < 60 && health > 60 && happy > 45
        && st.food >= BIRTH_FOOD_COST
        && localHere < LOCAL_DENSITY_MAX + 2;   // 生育落点允许略高于普通密度上限
    // 生育：旧实现要求据点「完全不超载」，与默认 800 人 / 基础承载 126 的标定直接冲突，
    // 于是开局起 births 恒为 0、人口只减不增。改为拥挤只压低意愿、极端钳位才硬拦，
    // 住房 / 存粮 / 局部密度仍是硬门槛，承载量继续通过幸福与疫病表达。
    // 旧曲线在 crowd=1.5 时衰减到 0.15，s[Mate]≈0.04 低于闲逛（0.12~0.22），
    // 于是默认开局下 births 恒为 0；拥挤仍抑制，但保留一条缓慢补充人口的内生通道。
    const float crowdPenalty = clampf(1.f - crowdOf(cid) * 0.30f, 0.55f, 1.f);
    // 人口缺口负反馈：人口低于上限时放大生育意愿，让出生率随劳动力流失而回升。
    // 开局 pop==cap 不生效，故不影响早期平衡；只修复「初始一代老去后无人补位」。
    const float popGap = clampf(static_cast<float>(agentCap - pop) / static_cast<float>(agentCap), 0.f, 1.f);
    s[static_cast<size_t>(Beh::Mate)]        = fertile
        ? (0.34f + 0.16f * clampf((happy - 45.f) / 55.f, 0.f, 1.f))
          * crowdPenalty * (1.f + 2.f * popGap) : 0;
    s[static_cast<size_t>(Beh::Wander)]      = 0.12f + rng.f01() * 0.10f;
    s[static_cast<size_t>(Beh::Idle)]        = 0.05f;
    // 商量出的共识：只放大「本就可行」的行为，不越过需求 / 资源 / 地形门槛。
    // 旧实现是在门槛之后无条件 +=，会把饥饿、疲劳、无石可采的居民推进行不通的行为；
    // 现在 s[k]>0 才放大，既让决议真正改变倾向，也不破坏长跑数值稳定。
    const auto boost = [&](Beh b) {
        float& v = s[static_cast<size_t>(b)];
        if (v > 0.f) v = v * DECREE_BOOST_MUL + DECREE_BOOST_ADD;
    };
    const Beh target = decreeBehavior(decree.type);
    if (target != Beh::COUNT) {
        boost(target);
        if (decree.type == Decree::Recover) {
            boost(Beh::SleepHut); boost(Beh::SleepGround); boost(Beh::Socialize);
        }
    }
    // 据点计划：首领立项后放大目标行为，与议事决议 boost 同口径（只放大 s[k]>0）。
    // 计划本身由 planJson / HUD / API 完整公示，居民不会越过需求、资源与地形门槛。
    // 计划目标行为与决议目标每 tick 缓存一次，避免每人访问大对象 / 重复 switch。
    // 短期议事共识优先于长期计划：两者指向同一行为时不叠乘，
    // 否则决议的边际影响被计划吃掉、议事形同虚设。
    const Beh planBeh = static_cast<Beh>(planBeh_[colonyOf(id)]);
    if (planBeh != Beh::COUNT && planBeh != static_cast<Beh>(decreeTarget_)) {
        auto planBoost = [&](Beh b) {
            float& v = s[static_cast<size_t>(b)];
            if (v > 0.f) v = v * PLAN_BOOST_MUL + PLAN_BOOST_ADD;
        };
        planBoost(planBeh);
        if (planBeh == planBehavior(PlanType::Morale)) {
            planBoost(Beh::SleepHut); planBoost(Beh::Socialize);
        }
    }
    // ---- 个体 context：人格与记忆真正参与效用评分 ----
    // 与决议 boost 同口径：只缩放 s[k]>0 的项，绝不越过需求/资源/地形门槛。
    if (id < static_cast<int>(ctx_.size())) {
        const AgentContext& c = ctx_[id];
        const auto trait = [](uint8_t v) { return static_cast<float>(v) / 255.f; };
        const float cau = trait(c.caution), soc = trait(c.sociability),
                    att = trait(c.attachment), ind = trait(c.industry);
        auto scale = [&](Beh b, float factor) {
            float& v = s[static_cast<size_t>(b)];
            if (v > 0.f) v *= factor;
        };
        const float E = CTX_TRAIT_EFFECT, M = CTX_MEMORY_EFFECT;
        // 出生人格：好社交 / 恋家 / 勤勉各自偏向不同行为族
        scale(Beh::Socialize,   1.f + E * (soc - 0.5f));
        scale(Beh::Discuss,     1.f + E * (soc - 0.5f));
        scale(Beh::SleepHut,    1.f + E * (att - 0.5f));
        scale(Beh::SleepGround, 1.f + E * (att - 0.5f));
        scale(Beh::Rest,        1.f + E * (att - 0.5f));
        scale(Beh::EatStock,    1.f + E * 0.5f * (att - 0.5f));
        scale(Beh::Mate,        1.f + E * (att - 0.5f));
        scale(Beh::ChopWood,    1.f + E * (ind - 0.5f));
        scale(Beh::GatherStone, 1.f + E * (ind - 0.5f));
        scale(Beh::BuildHut,    1.f + E * (ind - 0.5f));
        scale(Beh::Fish,        1.f + E * 0.5f * (ind - 0.5f));
        // 谨慎：夜间少游荡；失败回避同时在 startWalk 里生效
        if (nt) scale(Beh::Wander, 1.f - E * 0.8f * cau);
        // 近期成败：成功后更愿意继续探索与劳作，连续失败后趋于保守
        const float outcomeMul = 1.f + M * c.outcome;
        for (Beh b : {Beh::Wander, Beh::Forage, Beh::ChopWood,
                      Beh::GatherStone, Beh::BuildHut, Beh::Fish})
            scale(b, outcomeMul);
        // 长期熟练度 + 已知资源点记忆：小幅强化劳作类行为
        const float skill = 1.f + M * 0.5f * std::min(1.f, c.experience / 120.f);
        const float knownMul = 1.f + M * 0.5f * c.known;
        for (Beh b : {Beh::ChopWood, Beh::GatherStone, Beh::BuildHut, Beh::Fish})
            scale(b, skill * knownMul);
        // 连续成功/失败强化或抑制「最近做过的那类行为」（谨慎者抑制更明显）
        if (c.lastBeh < static_cast<uint8_t>(Beh::COUNT)) {
            const Beh lb = static_cast<Beh>(c.lastBeh);
            if (c.successStreak > 0)
                scale(lb, 1.f + M * std::min(1.f, c.successStreak / 8.f));
            if (c.failStreak > 0)
                scale(lb, 1.f - M * (0.5f + 0.5f * cau)
                              * std::min(1.f, c.failStreak / 8.f));
        }
    }
    // ---- 政体仪式：待办挂在据点状态上，由效用 AI 把对应居民送进「被任命 / 计划」行为 ----
    // 只给高优先级，不绕过 updateNeeds 的紧急打断：饿了仍先去吃饭，仪式留到之后再做。
    const int govCid = colonyOf(id);
    if (govCid >= 0 && govCid < MAX_COLONIES) {
        // 仪式也守需求门槛：否则濒死居民被高优先级来回抢，紧急打断与效用重估互相抖动，
        // 进食/喝水协程永远被重置、谁都完不成。饿了就先活下来，仪式留到之后。
        const bool ceremonyOk = hunger < 70 && thirst < 70 && fatigue < 78;
        const ColonyGov& g = gov_[govCid];
        if (ceremonyOk && g.ceremonyFor == id)
            s[static_cast<size_t>(Beh::Appointed)] = g.ceremonyKind == 0 ? 3.2f : 3.0f;
        else if (ceremonyOk && g.planPending && g.leader == id)
            s[static_cast<size_t>(Beh::Plan)] = 2.6f;
        // 执事带头推行当前计划：给计划目标行为一点额外加成（只放大本就可行项）
        if (g.steward == id && planBeh != Beh::COUNT) {
            float& v = s[static_cast<size_t>(planBeh)];
            if (v > 0.f) v *= STEWARD_PLAN_MUL;
        }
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
    if (id < static_cast<int>(ctx_.size())) ctx_[id].lastBeh = static_cast<uint8_t>(b);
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
        case Beh::Mate:        ag.task[id] = behMate(id); break;
        case Beh::Appointed: {
            const int cid = colonyOf(id);
            const int kind = (cid >= 0 && cid < MAX_COLONIES) ? gov_[cid].ceremonyKind : 0;
            ag.task[id] = behAppointed(id, kind); break;
        }
        case Beh::Plan:        ag.task[id] = behPlan(id); break;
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
        const int x = tileCoord(ag.x[id], WORLD_W) + rng.irange(-12, 12);
        const int y = tileCoord(ag.y[id], WORLD_H) + rng.irange(-12, 12);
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
    const int jx = tileCoord(ag.x[id], WORLD_W) + rng.irange(-4, 4);
    const int jy = tileCoord(ag.y[id], WORLD_H) + rng.irange(-4, 4);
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
    const Vec2 home = colonyCenter(colonyOf(id));
    startWalk(id, tileIdx(static_cast<int>(home.x), static_cast<int>(home.y)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 30;
    if (agentStock(id).food > 0) { --agentStock(id).food; ag.hunger[id] = std::max(0.f, ag.hunger[id] - 45.f); }
}

Task Sim::behDrink(int id) {
    const bool urgent = ag.thirst[id] > 45.f;   // 与效用评分的口渴预警口径一致
    const int spot = findDrinkSpot(id, urgent ? 48 : 20, urgent);
    if (spot < 0) co_return;
    startWalk(id, spot, urgent);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 40;
    ag.thirst[id] = std::max(0.f, ag.thirst[id] - 85.f);
}

Task Sim::behSleep(int id, bool inHut) {
    const Vec2 home = colonyCenter(colonyOf(id));
    const int spot = inHut && ag.hut[id] >= 0 ? ag.hut[id]
        : tileIdx(static_cast<int>(home.x), static_cast<int>(home.y));
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    while (ag.fatigue[id] > 6.f) co_yield 30;   // 睡到解乏（需求层负责下降）
    ag.mood[id] += inHut ? 5.f : 2.f;
}

Task Sim::behSocialize(int id) {
    const int other = hash.nearestOther(ag, id, 10.f);
    if (other < 0) co_return;
    startWalk(id, tileIdx(tileCoord(ag.x[other], WORLD_W), tileCoord(ag.y[other], WORLD_H)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 60;   // 聊天 2s
    if (ag.alive[other] && dist2({ag.x[id], ag.y[id]}, {ag.x[other], ag.y[other]}) < 6.25f) {
        ag.mood[id] += 9.f; ag.mood[other] += 9.f;
        ag.socialCd[id] = 25.f; ag.socialCd[other] = 25.f;
        // 信息交换：聊天双方互相告知附近的采集点，短期看得更远
        if (id < static_cast<int>(sharedVis_.size()))
            sharedVis_[id] = std::max(sharedVis_[id], SOCIAL_SHARE_DURATION);
        if (other < static_cast<int>(sharedVis_.size()))
            sharedVis_[other] = std::max(sharedVis_[other], SOCIAL_SHARE_DURATION);
    }
}

Task Sim::behChop(int id) {
    const int t = nearestFor(id, Res::Tree, decreeRadius(Beh::ChopWood, 16));
    if (t < 0) co_return;
    startWalk(id, t);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;   // 伐木 3s
    if (world.res[t] == static_cast<uint8_t>(Res::Tree)) {
        world.setRes(t, Res::None);
        agentStock(id).wood += 3;
        ag.mood[id] += 1.f;
    }
}

Task Sim::behGather(int id) {
    const int t = nearestFor(id, Res::Stone, decreeRadius(Beh::GatherStone, 16));
    if (t < 0) co_return;
    startWalk(id, t);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 100;
    if (world.res[t] == static_cast<uint8_t>(Res::Stone)) {
        world.setRes(t, Res::None);
        agentStock(id).stone += 2;
    }
}

Task Sim::behBuildHut(int id) {
    if (ag.hut[id] >= 0 || agentStock(id).wood < 6 || agentStock(id).stone < 2) co_return;
    const int site = findHutSite(id);
    if (site < 0) co_return;
    startWalk(id, site);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 150;   // 建造 5s
    if (world.building[site] == 0 && world.res[site] == 0
        && agentStock(id).wood >= 6 && agentStock(id).stone >= 2) {
        agentStock(id).wood -= 6;
        agentStock(id).stone -= 2;
        world.setBuilding(site, Building::Hut, id);
        ++hutCount;
        ag.hut[id] = site;   // tile 索引可到 65535，必须保留 32 位，勿截成 int16_t
        ag.mood[id] += 8.f;
        addLog("建成一座新小屋");
    }
}

Task Sim::behFish(int id) {
    const int pop = std::max(1, stats.pop);
    const float foodSat = clampf(agentStock(id).food / (pop * 1.2f + 40.f), 0.f, 1.f);
    const bool urgent = foodSat < 0.6f;   // 与 evaluateOne 的缺粮口径一致
    const int spot = findDrinkSpot(id, urgent ? 48 : decreeRadius(Beh::Fish, 18), urgent);
    if (spot < 0) co_return;
    startWalk(id, spot, urgent);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;   // 垂钓 3s
    if (rng.f01() < 0.9f) { agentStock(id).food += 1; ag.mood[id] += 2.f; }
    ag.hunger[id] = std::max(0.f, ag.hunger[id] - 8.f);
}

Task Sim::behRest(int id) {
    const Vec2 home = colonyCenter(colonyOf(id));
    const int spot = ag.hut[id] >= 0 ? ag.hut[id]
        : tileIdx(static_cast<int>(home.x), static_cast<int>(home.y));
    startWalk(id, spot);
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 90;
    ag.health[id] = std::min(100.f, ag.health[id] + 12.f);
}

const AgentContext& Sim::agentContext(int id) const {
    static const AgentContext empty{};
    return (id >= 0 && id < static_cast<int>(ctx_.size())) ? ctx_[id] : empty;
}
uint8_t Sim::contextTrait(int id, int k) const {
    const AgentContext& c = agentContext(id);
    switch (k) {
        case 0: return c.caution;
        case 1: return c.sociability;
        case 2: return c.attachment;
        case 3: return c.industry;
        default: return 0;
    }
}

// 行为结束时的统一记忆写入：成功积累熟练度与「已知资源点」，失败记住目标并短期回避。
// 由 resumeTasks 在协程 done 时调用一次，O(1)，不进每帧渲染热路径。
void Sim::rememberOutcome(int id, bool success, int goalTile) {
    if (id < 0 || id >= static_cast<int>(ctx_.size())) return;
    AgentContext& c = ctx_[id];
    if (success) {
        c.successStreak = static_cast<uint8_t>(std::min(15, c.successStreak + 1));
        c.failStreak = 0;
        c.outcome = clampf(c.outcome + 0.20f, -1.f, 1.f);
        c.known = clampf(c.known + 0.06f, 0.f, 1.f);
        if (c.experience < 0xFFFFFFFFu) ++c.experience;
    } else {
        c.failStreak = static_cast<uint8_t>(std::min(15, c.failStreak + 1));
        c.successStreak = 0;
        c.outcome = clampf(c.outcome - 0.25f, -1.f, 1.f);
        if (goalTile >= 0 && goalTile < WORLD_W * WORLD_H) {
            c.lastGoal = static_cast<uint16_t>(goalTile);
            c.goalAvoid = CTX_GOAL_AVOID;
        }
    }
}

// ---------- 单位面积容人限制 ----------
// 缓存由 updateNeeds 每 tick 刷新；效用评分 / 生育判定 / 帧诊断都读同一份口径。
int Sim::colonyCapacity(int colonyId) const {
    if (colonyId < 0 || colonyId >= MAX_COLONIES) return MIN_COLONY_CAPACITY;
    // 载入/换世界后首个 tick 之前缓存尚未刷新：给出不含房屋加成的基础承载量
    if (colonyCaps_[colonyId] > 0) return colonyCaps_[colonyId];
    constexpr float kPi = 3.14159265f;
    return std::max(MIN_COLONY_CAPACITY,
        static_cast<int>(kPi * COLONY_RADIUS * COLONY_RADIUS / COLONY_AREA_PER_PERSON));
}
int Sim::cachedColonyPop(int colonyId) const {
    if (colonyId < 0 || colonyId >= MAX_COLONIES) return 0;
    return colonyPops_[colonyId];
}
float Sim::crowdOf(int colonyId) const {
    if (colonyId < 0 || colonyId >= MAX_COLONIES) return 0.f;
    return colonyCrowd_[colonyId];
}
int Sim::localCrowd(int x, int y) const {
    int n = 0;
    const int r = LOCAL_DENSITY_RADIUS;
    hash.forEachInRect(x - r, y - r, x + r, y + r, [&](int i) { if (ag.alive[i]) ++n; });
    return n;
}

// 每据点独立库存：Colony::stock 是唯一真相。
Stockpile& Sim::colonyStock(int colonyId) {
    Colony* c = world.colony(colonyId);
    return c ? c->stock : world.stock;   // 坏档/越界 id 兜底兼容镜像
}
const Stockpile& Sim::colonyStock(int colonyId) const {
    const Colony* c = world.colony(colonyId);
    return c ? c->stock : world.stock;
}

// 个体视野：夜间 / 恶劣天气 / 年长 / 低健康缩短，议事与社交的信息共享延长。
// 返回切比雪夫半径，与 ResGrid::nearest 的 maxRing 口径一致；不落盘。
int Sim::visionRadius(int id) const {
    if (id < 0 || id >= ag.cap) return VISION_BASE;
    float v = static_cast<float>(VISION_BASE);
    if (night()) v *= VISION_NIGHT_MUL;
    if (isElder(id)) v *= VISION_ELDER_MUL;
    if (ag.health[id] < 50.f) v *= VISION_HEALTH_MUL;
    if (weather == Weather::Fog || weather == Weather::Snow || weather == Weather::Storm)
        v *= VISION_WEATHER_MUL;
    if (sharedVision(id) > 0.f) v += static_cast<float>(VISION_SHARE_BONUS);
    if (agentContext(id).known > 0.5f) v += static_cast<float>(CTX_KNOWN_VISION_BONUS);
    return static_cast<int>(clampf(v, static_cast<float>(VISION_MIN), static_cast<float>(VISION_MAX)));
}

// 决议生效期间只放宽「目标行为」的资源搜索，且评分与协程共用同一加成，
// 否则会出现效用评分选中了行为、协程却因半径 16 找不到资源而空转。
int Sim::decreeRadius(Beh b, int base) const {
    return (decree.type != Decree::None && decreeBehavior(decree.type) == b)
        ? base + DECREE_SEARCH_BONUS : base;
}

// 议题紧迫度：全局缺口的可解释打分。提案与投票共用，避免「一个人拍板」。
std::array<float, static_cast<size_t>(Decree::COUNT)> Sim::decreeUrgency() const {
    constexpr size_t N = static_cast<size_t>(Decree::COUNT);
    std::array<float, N> u{};
    const int pop = std::max(1, stats.pop);
    const int stoneTarget = std::max(8, pop / 12);
    const float foodNeed = pop * 0.3f;
    // 议事由当前聚焦据点的居民发起，议题缺口按该据点自己的库存算
    const Stockpile& st = colonyStock(world.activeColony);
    u[static_cast<size_t>(Decree::None)] = 0.35f;   // 维持现状基线
    u[static_cast<size_t>(Decree::Fish)] =
        clampf((foodNeed - static_cast<float>(st.food)) / (foodNeed + 1.f), 0.f, 1.f) * 1.2f;
    u[static_cast<size_t>(Decree::Quarry)] =
        clampf(static_cast<float>(stoneTarget - st.stone) / (stoneTarget + 1.f), 0.f, 1.f);
    u[static_cast<size_t>(Decree::Lumber)] =
        clampf((30.f - static_cast<float>(st.wood)) / 30.f, 0.f, 1.f) * 0.9f;
    u[static_cast<size_t>(Decree::Build)] =
        (hutCount < std::max(4, pop / 6) && st.wood >= 6 && st.stone >= 2)
        ? 0.55f + 0.35f * clampf(static_cast<float>(std::max(4, pop / 6) - hutCount) / 20.f, 0.f, 1.f)
        : 0.f;
    u[static_cast<size_t>(Decree::Recover)] =
        clampf((70.f - stats.avgHappy) / 70.f, 0.f, 1.f) * 0.8f + (night() ? 0.12f : 0.f);
    return u;
}

// 遵守度：当前行为命中决议目标的人口占比。决议无效时恒为 0。
float Sim::decreeAdherence() const {
    if (decree.type == Decree::None || stats.pop <= 0) return 0.f;
    const Beh target = decreeBehavior(decree.type);
    int hit = 0;
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i]) continue;
        const Beh b = static_cast<Beh>(ag.beh[i]);
        if (b == target) ++hit;
        else if (decree.type == Decree::Recover
                 && (b == Beh::SleepHut || b == Beh::SleepGround || b == Beh::Socialize)) ++hit;
    }
    return 100.f * static_cast<float>(hit) / static_cast<float>(stats.pop);
}

// 会议纪要 + 当前决议诊断：帧 stats 通道与 /api/decree 共用同一份实现
std::string Sim::councilJson() const {
    constexpr size_t N = static_cast<size_t>(Decree::COUNT);
    std::string o = "{\"capacity\":" + std::to_string(COUNCIL_HISTORY_CAPACITY)
        + ",\"count\":" + std::to_string(councilHistory.size())
        + ",\"meetings\":" + std::to_string(decree.meetings)
        + ",\"adherence\":" + std::to_string(decree.adherence)
        + ",\"reason\":\"" + councilReasonName(decree.reason) + "\""
        + ",\"voters\":" + std::to_string(decree.voters)
        + ",\"winnerVotes\":" + std::to_string(decree.winnerVotes)
        + ",\"shared\":" + std::to_string(decree.shared)
        + ",\"votes\":[";
    for (size_t k = 0; k < N; ++k) {
        if (k) o += ',';
        o += std::to_string(decree.votes[k]);
    }
    o += "],\"records\":[";
    for (size_t r = 0; r < councilHistory.size(); ++r) {
        const auto& c = councilHistory[r];
        if (r) o += ',';
        o += "{\"i\":" + std::to_string(c.index)
           + ",\"time\":" + std::to_string(c.time)
           + ",\"day\":" + std::to_string(c.day)
           + ",\"decree\":" + std::to_string(c.decree)
           + ",\"reason\":" + std::to_string(c.reason)
           + ",\"participants\":" + std::to_string(c.participants)
           + ",\"elders\":" + std::to_string(c.elders)
           + ",\"voters\":" + std::to_string(c.voters)
           + ",\"winnerVotes\":" + std::to_string(c.winnerVotes)
           + ",\"shared\":" + std::to_string(c.shared)
           + ",\"votes\":[";
        for (size_t k = 0; k < N; ++k) {
            if (k) o += ',';
            o += std::to_string(c.votes[k]);
        }
        o += "]}";
    }
    return o + "]}";
}

// 议事商量：走到邻居处 → 聚集 → 提案+加权投票 → 形成短期共识 → 广播影响全体行为
Task Sim::behDiscuss(int id) {
    // 决议有效期内不再另开一会；冷却期也不空跑寻路
    if (councilCd_ > 0.f || decree.type != Decree::None) co_return;
    const int other = hash.nearestOther(ag, id, 9.f);
    if (other < 0) co_return;
    startWalk(id, tileIdx(tileCoord(ag.x[other], WORLD_W), tileCoord(ag.y[other], WORLD_H)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield 75;   // 商量 2.5s（协程挂起，不占每帧轮询）
    if (!ag.alive[id]) co_return;
    // 走路期间可能已有别的会议形成决议，重新校验全局状态
    if (councilCd_ > 0.f || decree.type != Decree::None) co_return;

    constexpr size_t N = static_cast<size_t>(Decree::COUNT);
    const float ax = ag.x[id], ay = ag.y[id];
    std::array<int, N> votes{};
    int participants = 0, elders = 0, voters = 0;
    const auto u = decreeUrgency();
    // forEachInRect 按空间格序遍历，顺序确定 → 投票结果可复现
    hash.forEachInRect(static_cast<int>(ax) - 9, static_cast<int>(ay) - 9,
                       static_cast<int>(ax) + 9, static_cast<int>(ay) + 9, [&](int o) {
        if (!ag.alive[o] || dist2({ag.x[o], ag.y[o]}, {ax, ay}) > 81.f) return;
        ++participants;
        ag.mood[o] = std::min(20.f, ag.mood[o] + 4.f);
        ag.socialCd[o] = std::max(ag.socialCd[o], 20.f);
        const bool elder = isElder(o);
        if (elder) ++elders;
        const int w = elder ? COUNCIL_ELDER_VOTE_WEIGHT : 1;
        // 每人一票：全局紧迫度 + 由外观/编号派生的确定性小偏好
        // （偏置幅度远小于缺口差，保证「按缺口议事」而非随机拍脑袋）
        size_t pick = 0; float best = -1.f;
        for (size_t k = 0; k < N; ++k) {
            const uint32_t h = static_cast<uint32_t>(ag.look[o]) * 131u
                + static_cast<uint32_t>(o) * 17u
                + static_cast<uint32_t>(decree.meetings) * 7919u
                + static_cast<uint32_t>(k) * 104729u;
            const float score = u[k] + static_cast<float>(h % 9u) * 0.028f;
            if (score > best) { best = score; pick = k; }
        }
        votes[pick] += w;
        voters += w;
    });
    if (participants < COUNCIL_MIN_PARTICIPANTS || voters <= 0) co_return;

    // 信息共享：把会议圈（半径 9）内可见的资源点汇总给所有参与者。
    // 只在开会时做一次 19×19 扫描，不进逐 tick 热路径；加成是运行态，不落盘。
    int known = 0;
    for (int yy = static_cast<int>(ay) - 9; yy <= static_cast<int>(ay) + 9; ++yy)
        for (int xx = static_cast<int>(ax) - 9; xx <= static_cast<int>(ax) + 9; ++xx) {
            if (!inWorld(xx, yy)) continue;
            const int j = tileIdx(xx, yy);
            if (world.res[j] != 0 && world.walkable(xx, yy)) ++known;
        }
    hash.forEachInRect(static_cast<int>(ax) - 9, static_cast<int>(ay) - 9,
                       static_cast<int>(ax) + 9, static_cast<int>(ay) + 9, [&](int o) {
        if (!ag.alive[o] || o >= static_cast<int>(sharedVis_.size())) return;
        if (dist2({ag.x[o], ag.y[o]}, {ax, ay}) > 81.f) return;
        sharedVis_[o] = std::max(sharedVis_[o], COUNCIL_SHARE_DURATION);
    });

    // 胜出议题按加权票，同票时取紧迫度更高者；须严格过半且不是「维持现状」
    size_t winner = 0;
    for (size_t k = 1; k < N; ++k)
        if (votes[k] > votes[winner]
            || (votes[k] == votes[winner] && u[k] > u[winner])) winner = k;
    const int winnerVotes = votes[winner];
    const bool passed = winner != static_cast<size_t>(Decree::None)
        && winnerVotes > static_cast<int>(static_cast<float>(voters) * COUNCIL_VOTE_QUORUM);
    const Decree d = passed ? static_cast<Decree>(winner) : Decree::None;
    const int index = decree.meetings + 1;

    CouncilRecord rec;
    rec.time = time; rec.day = day; rec.index = index;
    rec.decree = static_cast<int>(d);
    rec.reason = static_cast<int>(reasonForDecree(d));
    rec.participants = participants; rec.elders = elders;
    rec.voters = voters; rec.winnerVotes = winnerVotes; rec.votes = votes;
    rec.shared = known;
    councilHistory.push_back(rec);
    while (councilHistory.size() > COUNCIL_HISTORY_CAPACITY) councilHistory.pop_front();

    ++decree.meetings;
    decree.participants = participants;
    decree.elders = elders;
    decree.voters = voters;
    decree.winnerVotes = winnerVotes;
    decree.votes = votes;
    decree.shared = known;
    decree.reason = reasonForDecree(d);
    // 冷却对「未形成决议」的会议同样生效，避免反复空开刷日志
    councilCd_ = COUNCIL_COOLDOWN;
    if (passed) {
        decree.type = d;
        decree.remain = DECREE_DURATION;
    }
    addLog(std::to_string(participants) + " 位居民（长者 " + std::to_string(elders)
           + "）议事 #" + std::to_string(index) + "："
           + (passed ? "决定" + std::string(decreeName(d)) : "未形成多数意见")
           + " · " + councilReasonName(decree.reason)
           + " · 票 " + std::to_string(winnerVotes) + "/" + std::to_string(voters)
           + " · 共享 " + std::to_string(known) + " 处资源");
}

// 生育：走向自己的小屋与伴侣会合，成功后在屋旁诞下 0 岁新生儿。
// 所有门槛与 evaluateOne 的 Mate 评分同口径；成功前再校验一次，
// 因为协程挂起期间世界可能已经变化（存粮、容量、伴侣生死）。
Task Sim::behMate(int id) {
    const int partner = hash.nearestOther(ag, id, 9.f);
    const int hutTile = ag.hut[id];
    if (partner < 0 || hutTile < 0) co_return;
    // 走向伴侣当前所在格（与 behSocialize 同构）：有房仍是硬门槛，
    // 但不强求双亲都待在屋里，避免 3 秒孕育后伴侣走远导致全员空转。
    startWalk(id, tileIdx(tileCoord(ag.x[partner], WORLD_W), tileCoord(ag.y[partner], WORLD_H)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    if (ag.pathState[id] != 3) co_return;
    co_yield MATE_TICKS;   // 3s 孕育
    if (!ag.alive[id] || !ag.alive[partner]) co_return;
    if (dist2({ag.x[id], ag.y[id]}, {ag.x[partner], ag.y[partner]}) > 81.f) co_return;
    if (ag.birthCd[id] > 0.f || ag.birthCd[partner] > 0.f) co_return;

    const int cid = colonyOf(id);
    const int hx = tileCoord(ag.x[id], WORLD_W), hy = tileCoord(ag.y[id], WORLD_H);
    // 承载量以「拥挤 → 幸福/疫病/生育意愿」的软反馈表达：极端超载压低而非禁止生育，
    // 否则默认人口远超基础承载时 births 恒为 0，人口只减不增。
    // 硬门槛仍是住房、存粮、双方冷却、局部密度与人口上限。
    if (localCrowd(hx, hy) >= LOCAL_DENSITY_MAX + 2) co_return;
    if (stats.pop >= agentCap) co_return;
    Stockpile& st = agentStock(id);
    if (st.food < BIRTH_FOOD_COST || ag.hunger[id] > 60 || ag.thirst[id] > 60
        || ag.health[id] < 45) co_return;
    if (freeSlots_.empty() && ag.cap >= MAX_AGENTS) co_return;

    ag.birthCd[id] = BIRTH_COOLDOWN;
    ag.birthCd[partner] = BIRTH_COOLDOWN;
    st.food -= BIRTH_FOOD_COST;

    // 难产：确定性哈希，不消费全局 rng 流；母体走统一死亡路径并计入死因统计
    const uint64_t roll = climateHash(world.seed ^ static_cast<uint64_t>(id),
                                      static_cast<uint64_t>(animTick_), 77);
    if (static_cast<float>(roll % 10000) / 10000.f < BIRTH_RISK) {
        killAgent(id, "难产", true);   // 自身协程不能自毁帧
        co_return;
    }

    // 找屋旁不超密的落点；纯哈希派生外观，不额外推移 rng 基线
    Vec2 spot{hx + 0.5f, hy + 0.5f};
    bool ok = false;
    for (int t = 0; t < 12; ++t) {
        const uint64_t h = climateHash(world.seed ^ static_cast<uint64_t>(id),
                                       static_cast<uint64_t>(animTick_ * 13 + t), 91);
        const int x = hx + static_cast<int>(h % 7) - 3;
        const int y = hy + static_cast<int>((h >> 8) % 7) - 3;
        if (!world.walkable(x, y) || world.building[tileIdx(x, y)] != 0) continue;
        if (localCrowd(x, y) >= LOCAL_DENSITY_MAX + 2) continue;
        spot = {x + 0.5f, y + 0.5f}; ok = true; break;
    }
    if (!ok) co_return;   // 周围太挤：本次不生育，冷却已生效，避免空转

    // spawnAgent 可能扩容 vector：之后一律用下标重新取数据
    const int baby = spawnAgent(spot, 0.f, cid);
    if (baby < 0) co_return;
    // 新生儿随父母入住同一间小屋（有空位时）：婴儿不必等长大后才排队等房，
    // 也避免「有屋者老去 → 床位空置 → 生育池枯竭」的代际断档。
    parentA_[baby] = id; parentB_[baby] = partner;
    if (hutTile >= 0) {
        int residents = 0;
        for (int k = 0; k < ag.cap; ++k)
            if (ag.alive[k] && ag.hut[k] == hutTile) ++residents;
        if (residents < HUT_RESIDENTS) ag.hut[baby] = hutTile;
    }
    ag.birthCd[baby] = FERTILE_AGE_MIN;
    ++colonyPops_[cid];   // 同 tick 内后续生育立刻看到最新人口，不越过承载量
    colonyCrowd_[cid] = std::min(CROWD_MAX_PRESSURE,
        std::max(0.f, static_cast<float>(colonyPops_[cid]) / static_cast<float>(colonyCapacity(cid)) - 1.f));
    ++stats.births;
    ++stats.pop;    // 同 tick 内后续生育立即看到最新人口，避免重复扩容 ag.task
    ag.mood[id] += 12.f; ag.mood[partner] += 12.f;
    ag.socialCd[id] = 25.f; ag.socialCd[partner] = 25.f;
    addLog("居民 #" + std::to_string(id) + " 与 #" + std::to_string(partner) + " 诞下一名婴儿");
}

// ---------- 政体仪式行为 ----------
// 「被任命」：新首领就任仪式（kind 0）或首领任命的执事受命（kind 1）。
// 「计划」：首领到篝火聚拢居民后正式立项。二者都走 startWalk + co_yield，
// 与其余 15 种行为共用同一套协程 / 记忆 / 渲染协议；状态在协程完成时才提交。
Task Sim::behAppointed(int id, int kind) {
    const int cid = colonyOf(id);
    const Vec2 home = colonyCenter(cid);
    startWalk(id, tileIdx(static_cast<int>(home.x), static_cast<int>(home.y)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    co_yield static_cast<int>(CEREMONY_TICKS);
    if (!ag.alive[id]) co_return;   // 死亡由 tickGovernment 清理待办
    finishCeremony(cid, id, kind);
}

Task Sim::behPlan(int id) {
    const int cid = colonyOf(id);
    const Vec2 home = colonyCenter(cid);
    startWalk(id, tileIdx(static_cast<int>(home.x), static_cast<int>(home.y)));
    while (ag.pathState[id] == 1 || ag.pathState[id] == 2) co_yield 1;
    co_yield static_cast<int>(CEREMONY_TICKS);
    if (!ag.alive[id]) co_return;
    // 立项聚会：把附近居民叫到篝火边，顺带共享已知资源点（与议事同口径）
    const float ax = ag.x[id], ay = ag.y[id];
    const int R = GOV_CEREMONY_RADIUS;
    hash.forEachInRect(static_cast<int>(ax) - R, static_cast<int>(ay) - R,
                       static_cast<int>(ax) + R, static_cast<int>(ay) + R, [&](int o) {
        if (!ag.alive[o] || dist2({ag.x[o], ag.y[o]}, {ax, ay}) > static_cast<float>(R * R)) return;
        ag.mood[o] = std::min(20.f, ag.mood[o] + 3.f);
        if (o < static_cast<int>(sharedVis_.size()))
            sharedVis_[o] = std::max(sharedVis_[o], SOCIAL_SHARE_DURATION);
    });
    finishPlan(cid);
}

// ---------- 据点政体：首领 / 选举 / 据点计划 ----------
// 全部按据点独立运行；只放大「本就可行」的行为，不越过需求/资源/地形门槛。
namespace {
Beh planBehavior(PlanType p) {
    switch (p) {
        case PlanType::Food:    return Beh::Fish;
        case PlanType::Housing: return Beh::BuildHut;
        case PlanType::Stone:   return Beh::GatherStone;
        case PlanType::Timber:  return Beh::ChopWood;
        case PlanType::Morale:  return Beh::Socialize;
        default: return Beh::COUNT;
    }
}
const char* govKindName(int k) {
    switch (k) {
        case 0: return "选举"; case 1: return "继位"; case 2: return "计划达成";
        case 3: return "计划未达成"; case 4: return "立项"; case 5: return "制度变更";
        case 6: return "任命执事"; case 7: return "就任仪式"; default: return "政体事件";
    }
}
}

const std::string& Sim::agentName(int id) const {
    static const std::string empty;
    return (id >= 0 && id < static_cast<int>(names_.size())) ? names_[id] : empty;
}
int Sim::parentOf(int id, int which) const {
    const auto& v = which == 0 ? parentA_ : parentB_;
    return (id >= 0 && id < static_cast<int>(v.size())) ? v[id] : -1;
}
void Sim::setNameStyle(NameStyle s) {
    if (s == nameStyle_ || static_cast<int>(s) >= static_cast<int>(NameStyle::COUNT)) return;
    nameStyle_ = s;
    for (int i = 0; i < ag.cap; ++i)
        names_[i] = makeAgentName(world.seed, ag.look[i], i, nameStyle_);
    addLog("名册风格切换为" + std::string(nameStyleName(nameStyle_)));
}
const Sim::ColonyGov& Sim::gov(int colonyId) const {
    static const ColonyGov empty;
    return (colonyId >= 0 && colonyId < MAX_COLONIES) ? gov_[colonyId] : empty;
}
bool Sim::isLeader(int id) const {
    if (id < 0 || id >= ag.cap || !ag.alive[id]) return false;
    const int cid = colonyOf(id);
    return cid >= 0 && cid < MAX_COLONIES && gov_[cid].leader == id;
}
bool Sim::isSteward(int id) const {
    if (id < 0 || id >= ag.cap || !ag.alive[id]) return false;
    const int cid = colonyOf(id);
    return cid >= 0 && cid < MAX_COLONIES && gov_[cid].steward == id;
}
// 仪式不再后台直接生效：先把「谁该去做什么」挂到政体状态上，由效用 AI 选中该居民，
// 真正执行「被任命」/「计划」行为协程，走到篝火完成后才提交状态与纪要。
void Sim::queueCeremony(int cid, int who, int kind, int stewardElect) {
    if (cid < 0 || cid >= MAX_COLONIES || who < 0) return;
    ColonyGov& g = gov_[cid];
    g.ceremonyFor = who;
    g.ceremonyKind = kind;
    if (kind == 1) g.stewardElect = stewardElect >= 0 ? stewardElect : who;
}
void Sim::finishCeremony(int cid, int who, int kind) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    if (g.ceremonyFor != who || g.ceremonyKind != kind) return;
    g.ceremonyFor = -1;
    const int cidPrev = colonyOf(who);   // 走到半路可能被迁移，仍按仪式发起据点归档
    (void)cidPrev;
    if (kind == 0) {
        appendGovRecord(cid, 7, who, 0, 0, 0, g.dynasty);
        addLog(agentName(who) + " 在篝火前举行就任仪式（第 " + std::to_string(g.dynasty) + " 代）");
    } else {
        g.steward = g.stewardElect >= 0 ? g.stewardElect : who;
        g.stewardElect = -1;
        ++g.appointments;
        appendGovRecord(cid, 6, g.steward, 0, 0, 0, g.appointments);
        addLog("首领 " + (g.leader >= 0 ? agentName(g.leader) : std::string("空缺"))
               + " 任命 " + agentName(g.steward) + " 为执事");
    }
    // 仪式聚拢：附近居民心情 + 短期共享视野（与议事同口径，只在仪式结束时做一次）
    const float ax = ag.x[who], ay = ag.y[who];
    const int R = GOV_CEREMONY_RADIUS;
    hash.forEachInRect(static_cast<int>(ax) - R, static_cast<int>(ay) - R,
                       static_cast<int>(ax) + R, static_cast<int>(ay) + R, [&](int o) {
        if (!ag.alive[o] || dist2({ag.x[o], ag.y[o]}, {ax, ay}) > static_cast<float>(R * R)) return;
        ag.mood[o] = std::min(20.f, ag.mood[o] + 5.f);
        if (o < static_cast<int>(sharedVis_.size()))
            sharedVis_[o] = std::max(sharedVis_[o], SOCIAL_SHARE_DURATION);
    });
    ag.happiness[who] = std::min(100.f, ag.happiness[who] + 6.f);
}
void Sim::finishPlan(int cid) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    if (!g.planPending) return;
    g.planPending = false;
    proposePlan(cid);
}

void Sim::appendGovRecord(int cid, int kind, int leader, int votes, int winnerVotes,
                          int plan, int detail) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    auto& h = gov_[cid].history;
    GovRecord r;
    r.time = time; r.day = day; r.kind = kind; r.colony = cid; r.leader = leader;
    r.votes = votes; r.winnerVotes = winnerVotes; r.plan = plan; r.detail = detail;
    if (leader >= 0) r.leaderName = agentName(leader);
    h.push_back(r);
    while (h.size() > GOV_HISTORY_CAPACITY) h.pop_front();
}

int Sim::planMetric(int cid, PlanType p) const {
    const Stockpile& st = colonyStock(cid);
    switch (p) {
        case PlanType::Food:    return st.food;
        case PlanType::Housing: return (cid >= 0 && cid < MAX_COLONIES) ? colonyHuts_[cid] : 0;
        case PlanType::Stone:   return st.stone;
        case PlanType::Timber:  return st.wood;
        case PlanType::Morale: {
            float sum = 0; int n = 0;
            for (int i = 0; i < ag.cap; ++i)
                if (ag.alive[i] && colonyOf(i) == cid) { sum += ag.happiness[i]; ++n; }
            return n ? static_cast<int>(sum / n) : 0;   // 平均幸福 0..100
        }
        default: return 0;
    }
}

void Sim::proposePlan(int cid) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    if (g.leader < 0 || !world.colony(cid)) { g.plan = PlanState{}; return; }
    const Stockpile& st = colonyStock(cid);
    const int pop = std::max(1, cachedColonyPop(cid));
    std::array<float, static_cast<size_t>(PlanType::COUNT)> u{};
    u[static_cast<size_t>(PlanType::Food)] =
        0.25f + 1.2f * clampf((pop * 0.8f + 20.f - st.food) / (pop * 0.8f + 20.f), 0.f, 1.f);
    u[static_cast<size_t>(PlanType::Housing)] =
        (colonyHuts_[cid] < std::max(4, pop / 6)) ? 0.45f + 0.4f * clampf(st.wood / 24.f, 0.f, 1.f) : 0.05f;
    u[static_cast<size_t>(PlanType::Stone)] =
        clampf((std::max(8, pop / 12) - static_cast<float>(st.stone)) / 20.f, 0.f, 1.f);
    u[static_cast<size_t>(PlanType::Timber)] =
        clampf((24.f - st.wood) / 24.f, 0.f, 1.f) * 0.9f;
    u[static_cast<size_t>(PlanType::Morale)] =
        clampf((70.f - planMetric(cid, PlanType::Morale)) / 70.f, 0.f, 1.f) * 0.8f;
    size_t best = static_cast<size_t>(PlanType::Food);
    for (size_t k = 1; k < u.size(); ++k) if (u[k] > u[best]) best = k;
    const PlanType type = static_cast<PlanType>(best);
    const int base = planMetric(cid, type);
    int delta = 1;
    switch (type) {
        case PlanType::Food:    delta = std::max(12, pop / 2); break;
        case PlanType::Housing: delta = 2; break;
        case PlanType::Stone:   delta = std::max(8, pop / 12); break;
        case PlanType::Timber:  delta = 12; break;
        case PlanType::Morale:  delta = 6; break;
        default: break;
    }
    PlanState p;
    p.type = type; p.baseline = base; p.progress = base;
    p.target = (type == PlanType::Morale) ? std::min(100, base + delta) : base + delta;
    p.duration = PLAN_DURATION; p.remain = PLAN_DURATION; p.proposer = g.leader;
    g.plan = p;
    if (cid >= 0 && cid < MAX_COLONIES) planBeh_[cid] = static_cast<uint8_t>(planBehavior(p.type));
    appendGovRecord(cid, 4, g.leader, 0, 0, static_cast<int>(type), p.target);
    addLog("首领 " + agentName(g.leader) + " 提出据点计划「" + planName(type)
           + "」：" + std::to_string(base) + " → " + std::to_string(p.target));
}

void Sim::updatePlan(int cid, float dt) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    if (g.plan.type == PlanType::None) { g.planPending = true; return; }
    g.plan.progress = planMetric(cid, g.plan.type);
    g.plan.remain -= dt;
    const int done = static_cast<int>(g.plan.ratio() * 100.f);
    if (g.plan.progress >= g.plan.target) {
        ++g.plansDone;
        appendGovRecord(cid, 2, g.leader, 0, 0, static_cast<int>(g.plan.type), done);
        addLog(std::string("据点计划「") + planName(g.plan.type) + "」达成（" + std::to_string(done) + "%）");
        g.plan = PlanState{}; planBeh_[cid] = static_cast<uint8_t>(Beh::COUNT); g.planPending = true;
    } else if (g.plan.remain <= 0.f) {
        ++g.plansFailed;
        appendGovRecord(cid, 3, g.leader, 0, 0, static_cast<int>(g.plan.type), done);
        addLog(std::string("据点计划「") + planName(g.plan.type) + "」任期结束，完成 " + std::to_string(done) + "%");
        g.plan = PlanState{}; planBeh_[cid] = static_cast<uint8_t>(Beh::COUNT); g.planPending = true;
    }
}

void Sim::holdElection(int cid) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    g.electionTimer = ELECTION_INTERVAL;
    // 候选：本据点成年居民；选民与票权沿用议事口径（长者 2 票、普通 1 票）
    std::vector<int> cand, voters;
    for (int i = 0; i < ag.cap; ++i) {
        if (!ag.alive[i] || colonyOf(i) != cid) continue;
        if (ag.age[i] >= FERTILE_AGE_MIN && ag.age[i] < FERTILE_AGE_MAX) {
            cand.push_back(i);
            voters.push_back(i);
        }
    }
    if (cand.empty()) for (int i = 0; i < ag.cap; ++i)
        if (ag.alive[i] && colonyOf(i) == cid) { cand.push_back(i); voters.push_back(i); }
    if (cand.empty()) { g.leader = -1; return; }
    std::vector<int> ballots(cand.size(), 0);
    int total = 0;
    for (int v : voters) {
        int bi = 0; float bestScore = -1e30f;
        for (size_t k = 0; k < cand.size(); ++k) {
            const int c = cand[k];
            const uint64_t h = climateHash(world.seed ^ (static_cast<uint64_t>(v) << 8),
                                          static_cast<int>(animTick_ / 900) + c, 313);
            float score = 0.02f * agentContext(c).experience
                + 0.015f * contextTrait(c, 1)      // 好社交者更得人心
                + (ag.age[c] >= ELDER_AGE ? 3.f : 0.f)
                + (c == g.leader ? 1.f : 0.f)      // 现任者优势
                + static_cast<float>(h % 1000) / 250.f;
            if (score > bestScore) { bestScore = score; bi = static_cast<int>(k); }
        }
        const int w = ag.age[v] >= ELDER_AGE ? COUNCIL_ELDER_VOTE_WEIGHT : 1;
        ballots[static_cast<size_t>(bi)] += w; total += w;
    }
    size_t win = 0;
    for (size_t k = 1; k < ballots.size(); ++k) if (ballots[k] > ballots[win]) win = k;
    g.leader = cand[win];
    ++g.elections;
    appendGovRecord(cid, 0, g.leader, total, ballots[win], 0, g.elections);
    addLog("据点选举：" + agentName(g.leader) + " 以 " + std::to_string(ballots[win])
           + "/" + std::to_string(total) + " 票当选首领");
    queueCeremony(cid, g.leader, 0);
    // 改选不打断进行中的计划：只有无计划时才由新首领重新立项
    if (g.plan.type == PlanType::None) g.planPending = true;
}

void Sim::succeedLeader(int cid, int dead) {
    if (cid < 0 || cid >= MAX_COLONIES) return;
    ColonyGov& g = gov_[cid];
    if (g.leader != dead) return;
    if (g.regime == Regime::Elective) { holdElection(cid); return; }
    int heir = -1; float bestAge = -1.f;
    // 优先直系子女（双亲关系由 AGID 段持久化，跨存档连续）
    for (int k = 0; k < ag.cap; ++k) {
        if (!ag.alive[k] || colonyOf(k) != cid) continue;
        if (parentOf(k, 0) != dead && parentOf(k, 1) != dead) continue;
        if (ag.age[k] >= FERTILE_AGE_MIN && ag.age[k] > bestAge) { bestAge = ag.age[k]; heir = k; }
    }
    if (heir < 0) {   // 无成年子嗣：由同据点最年长的成年人推定继承
        for (int k = 0; k < ag.cap; ++k) {
            if (!ag.alive[k] || colonyOf(k) != cid) continue;
            if (ag.age[k] < FERTILE_AGE_MIN || ag.age[k] >= FERTILE_AGE_MAX) continue;
            if (ag.age[k] > bestAge) { bestAge = ag.age[k]; heir = k; }
        }
    }
    g.leader = heir;
    ++g.dynasty; ++g.successions;
    appendGovRecord(cid, 1, heir, 0, 0, 0, g.dynasty);
    if (heir >= 0)
        addLog("首领 " + agentName(dead) + " 去世，" + agentName(heir)
               + " 依世袭继位（第 " + std::to_string(g.dynasty) + " 代）");
    else addLog("首领 " + agentName(dead) + " 去世，暂无继承人");
    if (heir >= 0) {
        queueCeremony(cid, heir, 0);
        if (g.plan.type == PlanType::None) g.planPending = true;
    }
}

void Sim::initGovernment(int onlyCid) {
    if (onlyCid < 0) {
        gov_ = std::array<ColonyGov, MAX_COLONIES>{};
        planBeh_.fill(static_cast<uint8_t>(Beh::COUNT));
    }
    for (const Colony& c : world.colonies) {
        const int cid = c.id;
        if (cid < 0 || cid >= MAX_COLONIES || (onlyCid >= 0 && cid != onlyCid)) continue;
        if (onlyCid >= 0) gov_[cid] = ColonyGov{};
        ColonyGov& g = gov_[cid];
        g.electionTimer = ELECTION_INTERVAL;
        float bestAge = -1.f;
        for (int i = 0; i < ag.cap; ++i) {
            if (!ag.alive[i] || colonyOf(i) != cid) continue;
            if (ag.age[i] >= FERTILE_AGE_MIN && ag.age[i] > bestAge) {
                bestAge = ag.age[i]; g.leader = i;
            }
        }
        if (g.leader >= 0) {
            g.dynasty = 1;
            appendGovRecord(cid, 1, g.leader, 0, 0, 0, 1);
            addLog("初代首领 " + agentName(g.leader) + " 就任（" + regimeName(g.regime) + "）");
            queueCeremony(cid, g.leader, 0);
            g.planPending = true;
        }
    }
}

void Sim::tickGovernment(float dt) {
    // 计划进度 / 选举计时走 1Hz 低频通道：HUD 与 /api/plan 本来就是 1Hz 更新，
    // 逐 tick 重算指标在 1200 人世界里纯属浪费；效用 boost 只读 plan.type，不受影响。
    govAcc_ += dt;
    const bool lowFreq = govAcc_ >= 1.f;
    const float step = govAcc_;
    if (lowFreq) govAcc_ = 0.f;
    for (const Colony& c : world.colonies) {
        const int cid = c.id;
        if (cid < 0 || cid >= MAX_COLONIES) continue;
        ColonyGov& g = gov_[cid];
        if (g.leader >= 0 && (g.leader >= ag.cap || !ag.alive[g.leader]
                              || colonyOf(g.leader) != cid)) succeedLeader(cid, g.leader);
        if (!lowFreq) continue;
        // 失效的待办仪式 / 执事：当事人死亡或迁走时清掉，避免永久卡住
        if (g.ceremonyFor >= 0 && (g.ceremonyFor >= ag.cap || !ag.alive[g.ceremonyFor]
                                   || colonyOf(g.ceremonyFor) != cid)) {
            g.ceremonyFor = -1; g.stewardElect = -1;
        }
        if (g.steward >= 0 && (g.steward >= ag.cap || !ag.alive[g.steward]
                               || colonyOf(g.steward) != cid)) g.steward = -1;
        if (g.planPending && (g.leader < 0 || !world.colony(cid))) g.planPending = false;
        if (g.regime == Regime::Elective) {
            g.electionTimer -= step;
            if (g.electionTimer <= 0.f) holdElection(cid);
        }
        // 首领任命执事：周期到点选一位非首领的适龄居民，由「被任命」行为完成仪式
        g.appointTimer -= step;
        if (g.appointTimer <= 0.f && g.ceremonyFor < 0 && g.leader >= 0) {
            int pick = -1; float best = -1.f;
            for (int k = 0; k < ag.cap; ++k) {
                if (!ag.alive[k] || colonyOf(k) != cid || k == g.leader) continue;
                if (ag.age[k] < FERTILE_AGE_MIN || ag.age[k] >= FERTILE_AGE_MAX) continue;
                const uint64_t h = climateHash(world.seed ^ (static_cast<uint64_t>(k) << 8),
                                              g.appointments + static_cast<int>(animTick_ / 900), 617);
                const float score = 0.02f * agentContext(k).experience
                    + 0.01f * contextTrait(k, 1) + 0.01f * contextTrait(k, 3)
                    + static_cast<float>(h % 1000) / 250.f;
                if (score > best) { best = score; pick = k; }
            }
            if (pick >= 0) {
                g.steward = -1;
                queueCeremony(cid, pick, 1, pick);
                g.appointTimer = APPOINT_INTERVAL;
            }
        }
        updatePlan(cid, step);
    }
}

bool Sim::setRegime(int colonyId, Regime r) {
    if (!world.colony(colonyId) || colonyId < 0 || colonyId >= MAX_COLONIES) return false;
    if (static_cast<int>(r) >= static_cast<int>(Regime::COUNT)) return false;
    ColonyGov& g = gov_[colonyId];
    if (g.regime == r) return true;
    g.regime = r;
    appendGovRecord(colonyId, 5, g.leader, 0, 0, 0, static_cast<int>(r));
    addLog("据点制度变更为" + std::string(regimeName(r)));
    if (r == Regime::Elective) holdElection(colonyId);
    g.planPending = true;
    return true;
}

std::string Sim::planJson() const {
    auto esc = [](const std::string& v) {
        std::string o = "\"";
        for (unsigned char c : v) {
            if (c == '"' || c == '\\') o += '\\';
            if (c < 0x20) continue;
            o += static_cast<char>(c);
        }
        return o + "\"";
    };
    std::string o = "{\"active\":" + std::to_string(world.activeColony)
        + ",\"style\":" + esc(nameStyleName(nameStyle_))
        + ",\"capacity\":" + std::to_string(GOV_HISTORY_CAPACITY)
        + ",\"list\":[";
    bool firstC = true;
    for (const Colony& c : world.colonies) {
        const int cid = c.id;
        if (cid < 0 || cid >= MAX_COLONIES) continue;
        const ColonyGov& g = gov_[cid];
        if (!firstC) o += ',';
        firstC = false;
        const PlanState& p = g.plan;
        o += "{\"id\":" + std::to_string(cid)
           + ",\"name\":" + esc(world.colonyName(cid))
           + ",\"regime\":" + std::to_string(static_cast<int>(g.regime))
           + ",\"regimeName\":" + esc(regimeName(g.regime))
           + ",\"leader\":" + std::to_string(g.leader)
           + ",\"leaderName\":" + esc(g.leader >= 0 ? agentName(g.leader) : std::string("空缺"))
           + ",\"dynasty\":" + std::to_string(g.dynasty)
           + ",\"elections\":" + std::to_string(g.elections)
           + ",\"successions\":" + std::to_string(g.successions)
           + ",\"appointments\":" + std::to_string(g.appointments)
           + ",\"steward\":" + std::to_string(g.steward)
           + ",\"stewardName\":" + esc(g.steward >= 0 ? agentName(g.steward) : std::string("空缺"))
           + ",\"ceremonyFor\":" + std::to_string(g.ceremonyFor)
           + ",\"ceremonyKind\":" + std::to_string(g.ceremonyKind)
           + ",\"planPending\":" + (g.planPending ? "true" : "false")
           + ",\"plansDone\":" + std::to_string(g.plansDone)
           + ",\"plansFailed\":" + std::to_string(g.plansFailed)
           + ",\"electionTimer\":" + std::to_string(g.electionTimer)
           + ",\"plan\":{\"type\":" + std::to_string(static_cast<int>(p.type))
           + ",\"name\":" + esc(planName(p.type))
           + ",\"behavior\":" + esc(planBehavior(p.type) == Beh::COUNT
                                    ? std::string("无") : behName(planBehavior(p.type)))
           + ",\"target\":" + std::to_string(p.target)
           + ",\"baseline\":" + std::to_string(p.baseline)
           + ",\"progress\":" + std::to_string(p.progress)
           + ",\"ratio\":" + std::to_string(p.ratio())
           + ",\"remain\":" + std::to_string(p.remain)
           + ",\"duration\":" + std::to_string(p.duration)
           + ",\"proposer\":" + std::to_string(p.proposer)
           + ",\"proposerName\":" + esc(p.proposer >= 0 ? agentName(p.proposer) : std::string("—"))
           + "},\"records\":[";
        for (size_t k = 0; k < g.history.size(); ++k) {
            const GovRecord& r = g.history[k];
            if (k) o += ',';
            o += "{\"time\":" + std::to_string(r.time)
               + ",\"day\":" + std::to_string(r.day)
               + ",\"kind\":" + std::to_string(r.kind)
               + ",\"kindName\":" + esc(govKindName(r.kind))
               + ",\"leader\":" + std::to_string(r.leader)
               + ",\"leaderName\":" + esc(r.leaderName)
               + ",\"votes\":" + std::to_string(r.votes)
               + ",\"winnerVotes\":" + std::to_string(r.winnerVotes)
               + ",\"plan\":" + std::to_string(r.plan)
               + ",\"detail\":" + std::to_string(r.detail) + "}";
        }
        o += "]}";
    }
    return o + "]}";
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
        fix(ag.birthCd[i], 0.f, 1e8f, 0.f);
        fix(ag.waitT[i], 0.f, 1e8f, 0.f);
        fix(ag.evalT[i], 0.f, 1e8f, 0.f);
        if (ag.beh[i] >= static_cast<uint8_t>(Beh::COUNT)) {
            ag.beh[i] = static_cast<uint8_t>(Beh::Idle); ++guardRepairs;
        }
        // 索引/状态机类字段：正常演化恒合法，只在坏档或状态错乱时兜底，
        // 避免 target / hut 被当作 tile 索引、pathState 落到未定义分支。
        constexpr int NTILES = WORLD_W * WORLD_H;
        if (ag.target[i] < -1 || ag.target[i] >= NTILES) { ag.target[i] = -1; ++guardRepairs; }
        if (ag.hut[i] < -1 || ag.hut[i] >= NTILES) { ag.hut[i] = -1; ++guardRepairs; }
        if (ag.pathState[i] > 4) { ag.pathState[i] = 0; ++guardRepairs; }
        if (ag.pathAt[i] > ag.path[i].size()) { ag.pathAt[i] = 0; ++guardRepairs; }
    }
    for (auto& c : world.colonies)
        for (int* p : {&c.stock.food, &c.stock.wood, &c.stock.stone})
            if (*p < 0) { *p = 0; ++guardRepairs; }
}

void Sim::sampleHistory() {
    HistorySample s;
    s.time = time; s.day = day;
    s.pop = stats.pop; s.elders = stats.elders; s.huts = hutCount;
    // 统计图口径：当前聚焦据点的库存（分据点后不再有「全局」库存）
    const Stockpile& st = colonyStock(world.activeColony);
    s.food = st.food; s.wood = st.wood; s.stone = st.stone;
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
            // 累计次数与最近一次会议票型属诊断信息，跨决议保留；
            // 生效决议本身（type/remain/participants/adherence）清零。
            const int meetings = decree.meetings, voters = decree.voters;
            const int winnerVotes = decree.winnerVotes, elders = decree.elders;
            const int shared = decree.shared;
            const CouncilReason reason = decree.reason;
            const auto votes = decree.votes;
            decree = DecreeState{};
            decree.meetings = meetings;
            decree.voters = voters; decree.winnerVotes = winnerVotes;
            decree.elders = elders; decree.reason = reason; decree.votes = votes;
            decree.shared = shared;
        }
    }

    decreeTarget_ = static_cast<uint8_t>(decreeBehavior(decree.type));
    // 每 tick 从热更新参数同步寻路预算（核心自治，不依赖服务层调用顺序）
    pf.budgetPerTick = tuning.pathBudgetPerTick;
    pf.queueLimit = tuning.pathQueueLimit;
    // 守卫必须在空间哈希之前：坏坐标一旦先进入 rebuild 的桶计数，
    // float→int 转换本身就是 UB，钳制也就来不及了。
    guardState();          // 先兜住历史/存档带入的异常值
    hash.rebuild(ag);
    updateNeeds(dt);
    pf.process(world, ag);
    moveAgents(dt);
    resumeTasks(dt);
    evaluateAgents(dt);
    decree.adherence = decreeAdherence();   // 决议是否真正落地：可观测，不参与模拟
    tickGovernment(dt);
    guardState();          // 再兜住本 tick 计算产生的异常值

    // 存粮缓慢损耗：给「食物充裕」一个自然上界，避免产出—库存正反馈
    decayAcc_ += dt;
    if (decayAcc_ >= 6.f) {
        decayAcc_ = 0;
        for (auto& c : world.colonies)
            c.stock.food = std::max(0, c.stock.food - std::max(1, c.stock.food / 60));
    }

    // 出生不再由全局计时器凭空刷人：完全交给 Beh::Mate 行为协程，
    // 受住房、存粮、双方冷却、承载量与局部密度的共同约束。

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
constexpr uint32_t COLO_VERSION = 2;   // v2：每条记录追加 12B 该据点独立库存
constexpr size_t COLO_REC_V1 = 4 * 6 + COLONY_NAME_LEN;              // 48
constexpr size_t COLO_REC = COLO_REC_V1 + sizeof(Stockpile);          // 60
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
        put(&c.stock, sizeof(Stockpile));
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

// 第四段（可选）：每居民的个体 context。旧档无此段 → 人格按种子派生、记忆为空。
// 固定 28B 紧凑记录，逐字段写入不依赖结构体 padding，跨平台稳定。
struct CtxSegment { std::vector<uint8_t> bytes; };
CtxSegment makeContextSegment(const std::vector<AgentContext>& ctx, int n) {
    CtxSegment seg;
    auto& buf = seg.bytes;
    auto put = [&](const void* p, size_t k) {
        const auto* q = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), q, q + k);
    };
    const uint32_t magic = AGCTX_MAGIC, ver = AGCTX_VERSION;
    const int32_t count = n;
    put(&magic, 4); put(&ver, 4); put(&count, 4);
    const uint8_t zero[3]{};
    for (int i = 0; i < n; ++i) {
        const AgentContext& c = (i < static_cast<int>(ctx.size())) ? ctx[i] : AgentContext{};
        const uint8_t traits[4] = {c.caution, c.sociability, c.attachment, c.industry};
        put(traits, 4);
        put(&c.lastBeh, 1); put(&c.successStreak, 1); put(&c.failStreak, 1);
        put(&c.lastGoal, 2); put(&c.goalAvoid, 4); put(&c.known, 4);
        put(&c.outcome, 4); put(&c.experience, 4);
        put(zero, 3);   // 保留 / 对齐
    }
    const uint32_t sum = crc32(buf.data(), buf.size());
    put(&sum, 4);
    return seg;
}
}

// 第五段（可选）：个体身份（名称 + 双亲）。旧档无此段 → 名称按种子派生、双亲未知。
// 固定 32B 记录，逐字段写入，不依赖结构体 padding；名称 UTF-8 后补 0。
struct IdentitySegment { std::vector<uint8_t> bytes; };
IdentitySegment makeIdentitySegment(const std::vector<std::string>& names,
                                    const std::vector<int32_t>& pa,
                                    const std::vector<int32_t>& pb, int n,
                                    NameStyle style) {
    IdentitySegment seg;
    auto& buf = seg.bytes;
    auto put = [&](const void* p, size_t k) {
        const auto* q = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), q, q + k);
    };
    const uint32_t magic = AGID_MAGIC, ver = AGID_VERSION;
    const int32_t count = n;
    put(&magic, 4); put(&ver, 4); put(&count, 4);
    const int32_t styleVal = static_cast<int32_t>(style);
    put(&styleVal, 4);
    for (int i = 0; i < n; ++i) {
        const int32_t a = (i < static_cast<int>(pa.size())) ? pa[i] : -1;
        const int32_t b = (i < static_cast<int>(pb.size())) ? pb[i] : -1;
        put(&a, 4); put(&b, 4);
        char name[AGENT_NAME_LEN]{};
        if (i < static_cast<int>(names.size())) {
            const std::string& s = names[i];
            std::memcpy(name, s.data(), std::min(s.size(), sizeof(name) - 1));
        }
        put(name, sizeof(name));
    }
    const uint32_t sum = crc32(buf.data(), buf.size());
    put(&sum, 4);
    return seg;
}

bool Sim::save(const char* path) {
    // 世界段里的 stock 只是旧版兼容镜像：写盘前同步为当前聚焦据点的库存，
    // 真正的分据点库存写在 COLO v2 段。
    world.stock = colonyStock(world.activeColony);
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
    if (ok) {
        const CtxSegment seg = makeContextSegment(ctx_, ag.cap);
        ok = std::fwrite(seg.bytes.data(), 1, seg.bytes.size(), f) == seg.bytes.size();
    }
    if (ok) {
        const IdentitySegment seg = makeIdentitySegment(names_, parentA_, parentB_, ag.cap, nameStyle_);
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
        // speed 不在 r.v 里但会参与每 tick 位移：CRC 合法但内容损坏的档
        // 也不能把 NaN/Inf 带进模拟（与 guardState 同口径）。
        if (!std::isfinite(r.speed) || r.speed < 0.f || r.speed > 1e4f) return false;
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
    std::vector<AgentContext> ctxList;
    std::vector<std::string> idNames;
    std::vector<int32_t> idParentA, idParentB;
    int idStyle = static_cast<int>(NameStyle::Chinese);
    const size_t baseLen = WORLD_LEN + body + 4;
    const size_t remain = file.size() - baseLen;
    constexpr size_t MAX_SEGMENTS = 16 + static_cast<size_t>(MAX_COLONIES) * COLO_REC
        + 4 + MAX_AGENTS + 4                       // COLO v2 段上界
        + 12 + static_cast<size_t>(MAX_AGENTS) * AGCTX_REC + 4   // CTX 段上界
        + 12 + static_cast<size_t>(MAX_AGENTS) * AGID_REC + 4;  // AGID 段上界
    if (remain > 0) {
        const uint8_t* q = file.data() + baseLen;
        constexpr size_t fixed = 20;   // 段头(magic/ver/count/active) + nOwn 最少占位
        uint32_t magic = 0, ver = 0;
        int32_t count = 0, active = 0;
        if (remain < fixed + 4 || remain > MAX_SEGMENTS) return false;
        std::memcpy(&magic, q, 4); std::memcpy(&ver, q + 4, 4);
        std::memcpy(&count, q + 8, 4); std::memcpy(&active, q + 12, 4);
        if (magic != COLO_MAGIC || (ver != 1 && ver != COLO_VERSION)
            || count < 1 || count > MAX_COLONIES
            || active < 0 || active >= MAX_COLONIES) return false;
        const size_t recSize = (ver == 1) ? COLO_REC_V1 : COLO_REC;
        const size_t recEnd = 16 + static_cast<size_t>(count) * recSize;
        if (remain < recEnd + 4 + 4) return false;
        int32_t nOwn = 0;
        std::memcpy(&nOwn, q + recEnd, 4);
        if (nOwn != n || remain < recEnd + 4 + static_cast<size_t>(nOwn) + 4) return false;
        uint32_t cs = 0;
        std::memcpy(&cs, q + recEnd + 4 + nOwn, 4);
        if (cs != crc32(q, recEnd + 4 + nOwn)) return false;
        // 存档不变量：id 必须唯一且落在 [0,count)，因为居民归属 agColony 存的是 id，
        // 且 own 段按 "< count" 校验。旧实现只查 id < MAX_COLONIES，重复/稀疏 id
        // 可造出合法 CRC 的档，让 colony(id) 与 colonyPop 指向错误据点。
        std::array<bool, MAX_COLONIES> seenId{};
        for (int k = 0; k < count; ++k) {
            const uint8_t* r = q + 16 + static_cast<size_t>(k) * recSize;
            Colony c;
            std::memcpy(&c.id, r, 4);
            std::memcpy(&c.center.x, r + 4, 4); std::memcpy(&c.center.y, r + 8, 4);
            std::memcpy(&c.foundedDay, r + 12, 4); std::memcpy(&c.foundedTime, r + 16, 4);
            std::memcpy(&c.tint, r + 20, 4);
            std::memcpy(c.name, r + 24, COLONY_NAME_LEN);
            if (c.id < 0 || c.id >= count || seenId[c.id] || !std::isfinite(c.center.x)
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
            if (ver == COLO_VERSION) {
                std::memcpy(&c.stock, r + COLO_REC_V1, sizeof(Stockpile));
                if (c.stock.food < 0 || c.stock.wood < 0 || c.stock.stone < 0) return false;
            }
            seenId[c.id] = true;
            coloList.push_back(c);
        }
        own.assign(q + recEnd + 4, q + recEnd + 4 + nOwn);
        for (uint8_t v : own) if (v >= count) return false;
        bool hasActive = false;
        for (const auto& c : coloList) if (c.id == active) { coloCamp = c.center; hasActive = true; break; }
        if (!hasActive) return false;
        // v1 旧档没有分据点库存：世界段里的全局库存回填给当时的聚焦据点，
        // 其余据点从默认起步库存开始，不丢粮也不凭空翻倍。
        if (ver == 1) {
            for (auto& c : coloList)
                if (c.id == active) { c.stock = tmpWorld.stock; break; }
        }
        coloActive = active;

        // 3.6) 可选个体 context 段（旧档无此段 → 按种子派生人格、记忆清零）
        const size_t coloLen = recEnd + 4 + static_cast<size_t>(nOwn) + 4;
        const size_t ctxOff = baseLen + coloLen;
        if (file.size() > ctxOff) {
            const size_t ctxRemain = file.size() - ctxOff;
            const size_t want = 12 + static_cast<size_t>(n) * AGCTX_REC + 4;
            if (ctxRemain < want) return false;
            const uint8_t* z = file.data() + ctxOff;
            uint32_t magic = 0, ver = 0; int32_t count = 0;
            std::memcpy(&magic, z, 4); std::memcpy(&ver, z + 4, 4);
            std::memcpy(&count, z + 8, 4);
            if (magic != AGCTX_MAGIC || ver != AGCTX_VERSION || count != n) return false;
            const size_t bodyLen = 12 + static_cast<size_t>(n) * AGCTX_REC;
            uint32_t cs = 0;
            std::memcpy(&cs, z + bodyLen, 4);
            if (cs != crc32(z, bodyLen)) return false;
            ctxList.resize(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                const uint8_t* r = z + 12 + static_cast<size_t>(i) * AGCTX_REC;
                AgentContext& c = ctxList[i];
                c.caution = r[0]; c.sociability = r[1];
                c.attachment = r[2]; c.industry = r[3];
                c.lastBeh = r[4]; c.successStreak = r[5]; c.failStreak = r[6];
                std::memcpy(&c.lastGoal, r + 7, 2);
                std::memcpy(&c.goalAvoid, r + 9, 4);
                std::memcpy(&c.known, r + 13, 4);
                std::memcpy(&c.outcome, r + 17, 4);
                std::memcpy(&c.experience, r + 21, 4);
                if (r[25] || r[26] || r[27]) return false;   // 保留字节必须为 0
                // CRC 合法也要挡住坏字段，避免载入后污染模拟
                if (c.lastBeh >= static_cast<uint8_t>(Beh::COUNT)
                    || c.successStreak > 15 || c.failStreak > 15
                    || (c.lastGoal != 0xFFFFu && c.lastGoal >= WORLD_W * WORLD_H)
                    || !std::isfinite(c.goalAvoid) || c.goalAvoid < 0.f
                    || c.goalAvoid > CTX_GOAL_AVOID
                    || !std::isfinite(c.known) || c.known < 0.f || c.known > 1.f
                    || !std::isfinite(c.outcome) || c.outcome < -1.f || c.outcome > 1.f)
                    return false;
            }
            // 3.7) 可选个体身份段（名称 + 双亲）：世袭链与名册随档往返
            const size_t idRemain = ctxRemain - want;
            if (idRemain > 0) {
                const uint8_t* w = z + want;
                uint32_t magic = 0, verId = 0; int32_t count = 0;
                std::memcpy(&magic, w, 4); std::memcpy(&verId, w + 4, 4);
                std::memcpy(&count, w + 8, 4);
                if (magic != AGID_MAGIC || (verId != 1 && verId != AGID_VERSION)
                    || count != n) return false;
                const size_t hdr = (verId == 1) ? 12u : 16u;
                const size_t wantId = hdr + static_cast<size_t>(n) * AGID_REC + 4;
                if (idRemain != wantId) return false;
                if (verId == AGID_VERSION) {
                    int32_t sv = 0;
                    std::memcpy(&sv, w + 12, 4);
                    if (sv < 0 || sv >= static_cast<int>(NameStyle::COUNT)) return false;
                    idStyle = sv;
                }
                const size_t bodyLen = hdr + static_cast<size_t>(n) * AGID_REC;
                uint32_t cs = 0;
                std::memcpy(&cs, w + bodyLen, 4);
                if (cs != crc32(w, bodyLen)) return false;
                idNames.resize(static_cast<size_t>(n));
                idParentA.assign(static_cast<size_t>(n), -1);
                idParentB.assign(static_cast<size_t>(n), -1);
                for (int i = 0; i < n; ++i) {
                    const uint8_t* r = w + hdr + static_cast<size_t>(i) * AGID_REC;
                    std::memcpy(&idParentA[i], r, 4);
                    std::memcpy(&idParentB[i], r + 4, 4);
                    if ((idParentA[i] < -1 || idParentA[i] >= n)
                        || (idParentB[i] < -1 || idParentB[i] >= n)) return false;
                    char nm[AGENT_NAME_LEN + 1]{};
                    std::memcpy(nm, r + 8, AGENT_NAME_LEN);
                    bool clean = false;
                    for (int k = 0; k < AGENT_NAME_LEN; ++k) {
                        const unsigned char ch = static_cast<unsigned char>(nm[k]);
                        if (ch == 0) { clean = true; break; }
                        if (ch < 0x20 || ch == '"' || ch == '\\') return false;
                    }
                    if (!clean) return false;   // 必须有结尾 0
                    idNames[i] = nm;
                }
            }
        }
    }

    // 4) 校验全部通过 → 一次性提交
    const bool hadColoSegment = !coloList.empty();
    world = std::move(tmpWorld);
    if (!coloList.empty()) {
        world.colonies = std::move(coloList);
        world.activeColony = coloActive;
        world.camp = coloCamp;
        world.terrain.colonyCount = static_cast<uint32_t>(world.colonyCount());
    }
    if (!hadColoSegment) {
        // 无 COLO 段的旧档：ensureMainColony() 建的主殖民地继承世界段的全局库存
        if (Colony* main = world.colony(0)) main->stock = world.stock;
    }
    world.rebuildColonyIndex();   // 提交后的 colonies 覆盖过 World::loadFromBytes 的索引
    world.reachDirty = true;      // 载入后连通掩码按新地形重建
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
    // 议事状态与会议纪要属运行态，不写入存档；载入后重新开会
    councilCd_ = 0; decree = DecreeState{}; councilHistory.clear();
    sharedVis_.assign(static_cast<size_t>(ag.cap), 0.f);
    localCrowd_.assign(static_cast<size_t>(ag.cap), 0.f);
    colonyPops_.fill(0); colonyHuts_.fill(0); colonyCaps_.fill(0); colonyCrowd_.fill(0.f);
    // 个体 context：有 CTX 段则完整恢复人格与记忆；旧档按种子派生人格、记忆清零
    if (!ctxList.empty()) ctx_ = std::move(ctxList);
    else {
        ctx_.assign(static_cast<size_t>(n), AgentContext{});
        for (int i = 0; i < n; ++i) ctx_[i] = deriveContext(ag.look[i], world.seed);
    }
    if (!idNames.empty()) {
        names_ = std::move(idNames);
        parentA_ = std::move(idParentA);
        parentB_ = std::move(idParentB);
    } else {
        names_.assign(static_cast<size_t>(n), std::string());
        parentA_.assign(static_cast<size_t>(n), -1);
        parentB_.assign(static_cast<size_t>(n), -1);
        for (int i = 0; i < n; ++i)
            names_[i] = makeAgentName(world.seed, ag.look[i], i, nameStyle_);
    }
    nameStyle_ = static_cast<NameStyle>(idStyle);
    initGovernment();   // 政体/计划属运行态：载入后按存活居民重建首领与首期计划
    history.clear(); historyHead = 0; sampleAcc_ = 0;
    time = t; day = d;
    caravans.clear(); tradeDeals = 0; caravanAcc_ = 0; govAcc_ = 0;
    weather = weatherForDay(day);      // 天气可由 (seed, day) 纯函数重算，无需占存档
    weatherIntensity = 0.45f + static_cast<float>(climateHash(world.seed, day, 4) % 56) / 100.f;
    selected = -1;
    hutCount = 0;
    for (uint8_t bb : world.building) if (bb == static_cast<uint8_t>(Building::Hut)) ++hutCount;
    pf.clear();
    guardState();       // 提交后先规整，再建空间哈希（与 tick 顺序一致）
    hash.rebuild(ag);
    stats = Stats{};
    stats.pop = 0;
    for (int i = 0; i < ag.cap; ++i) if (ag.alive[i]) ++stats.pop;
    addLog("世界已载入");
    return true;
}

} // namespace col

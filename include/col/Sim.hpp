#pragma once
// ============================================================
// Sim.hpp —— 大规模人群模拟
//  关键优化：
//   1) SoA（Structure-of-Arrays）代理数据布局，needs 连续内存
//   2) 空间哈希：邻居查询 / 社交 / 渲染剔除 O(1) 桶定位
//   3) 时间分片：效用 AI 按 agent 错峰重估（每 ~0.5s 一次）
//   4) 预算制 A*：搜索状态跨帧保留，每 tick 限定节点扩展数
//   5) C++20 协程：行为即 coroutine，co_yield 等待，无状态机爆炸
// ============================================================
#include <col/World.hpp>
#include <coroutine>
#include <queue>
#include <deque>
#include <chrono>
#include <utility>

namespace col {

enum class Beh : uint8_t {
    Idle = 0, Wander, Forage, EatStock, Drink, SleepGround, SleepHut,
    Socialize, ChopWood, GatherStone, BuildHut, Fish, Rest, Discuss, COUNT
};
const char* behName(Beh b);

// 议事决议：居民商量后形成的短期 colony 共识，影响全体效用评分
enum class Decree : uint8_t {
    None = 0, Quarry, Lumber, Fish, Build, Recover, COUNT
};
const char* decreeName(Decree d);

// 统计图数据源：定时采样的时间序列点（核心侧环形缓冲，随帧/API 输出）
struct HistorySample {
    float time = 0;
    int day = 1;
    int pop = 0, elders = 0, huts = 0;
    int food = 0, wood = 0, stone = 0;
    float happy = 0;
    int deaths = 0, meetings = 0;
    int decree = 0;
    int colonyCount = 1;
    int season = 0;              // 采样时的季节（可用于统计图按季着色/统计）
    int tradeDeals = 0;          // 累计商队成交
    std::array<uint16_t, static_cast<size_t>(Beh::COUNT)> beh{};
};
constexpr size_t HISTORY_SAMPLE_SIZE = sizeof(HistorySample);

// ---------- C++20 协程任务：co_yield N → 等待 N 个模拟 tick ----------
struct Task {
    struct promise_type {
        int wait = 0;
        Task get_return_object() { return Task{std::coroutine_handle<promise_type>::from_promise(*this)}; }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { std::terminate(); }
        std::suspend_always yield_value(int ticks) noexcept { wait = ticks; return {}; }
        // 行为协程帧池：同一 agent 同时至多一个 Task，按 id 复用定长槽，
        // 消除每次行为切换的 operator new/delete（热路径上每秒上千次）。
        // 槽不足或超尺寸时透明回退到全局堆，不影响正确性。
        static void* operator new(std::size_t n);
        static void operator delete(void* p, std::size_t n) noexcept;
        static void setSlot(int id) noexcept;
    };
    std::coroutine_handle<promise_type> h{};
    Task() = default;
    explicit Task(std::coroutine_handle<promise_type> hh) : h(hh) {}
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    Task(Task&& o) noexcept : h(std::exchange(o.h, {})) {}
    Task& operator=(Task&& o) noexcept {
        if (this != &o) { reset(); h = std::exchange(o.h, {}); }
        return *this;
    }
    ~Task() { reset(); }
    void reset() { if (h) h.destroy(); h = {}; }
    bool done() const { return !h || h.done(); }
    void resume() { if (h && !h.done()) h.resume(); }
    int wait() const { return h ? h.promise().wait : 0; }
};

// 帧池观测（回归用）：最大协程帧尺寸 / 回退到堆的次数
[[nodiscard]] size_t coroutineFramePoolMaxSize() noexcept;
[[nodiscard]] size_t coroutineFramePoolOverflows() noexcept;

// ---------- SoA 代理存储 ----------
struct Agents {
    std::vector<float> x, y;
    std::vector<float> age;        // 年龄（模拟秒），随 tick 增长，进入老年后逐步衰减并在寿命上限自然死亡
    std::vector<float> hunger, thirst, fatigue, health, happiness;
    std::vector<float> mood;       // 临时心情加成（衰减）
    std::vector<float> speed;
    std::vector<uint8_t> alive;
    std::vector<uint8_t> beh;      // Beh
    std::vector<uint8_t> face;     // 朝向 0..3
    std::vector<uint8_t> anim;     // 行走动画相位
    std::vector<int32_t> hut;      // 拥有小屋的 tile（-1 无）；全图 65536 格需 32 位
    std::vector<int> target;       // 目标 tile（-1 无）
    std::vector<float> waitT;      // 协程等待剩余秒
    std::vector<float> evalT;      // 距下次效用重估
    std::vector<float> socialCd;   // 社交冷却
    std::vector<uint16_t> look;    // 外观种子
    std::vector<Task> task;
    std::vector<std::vector<int>> path;
    std::vector<size_t> pathAt;
    std::vector<uint8_t> pathState; // 0 无 1 排队 2 行进 3 到达 4 失败
    int cap = 0;                    // 已分配槽位

    void resize(int n);
};

// ---------- 代理空间哈希（8 tile 一格） ----------
struct AgentHash {
    static constexpr int CELL = 8;
    static constexpr int CW = WORLD_W / CELL, CH = WORLD_H / CELL;
    static constexpr int CELLS = CW * CH;
    // CSR（压缩行）布局：桶 c 的成员是 entries[offsets[c] .. offsets[c+1])。
    // 每 tick 重建只做三趟线性扫描（计数 / 前缀和 / 填充），
    // 不再 clear 1024 个 vector、不再逐人 push_back 触发容量检查与间接寻址。
    std::array<int, CELLS + 1> offsets{};
    std::array<int, MAX_AGENTS> entries{};
    void rebuild(const Agents& ag);
    int nearestOther(const Agents& ag, int id, float maxDist) const;
    // 只遍历矩形覆盖的桶：渲染剔除 / 调试用，避免 O(N) 全量扫描
    template <IndexVisitor<int> F>
    void forEachInRect(int x0, int y0, int x1, int y1, F&& fn) const {
        const int gx0 = std::max(0, x0 / CELL), gy0 = std::max(0, y0 / CELL);
        const int gx1 = std::min(CW - 1, x1 / CELL), gy1 = std::min(CH - 1, y1 / CELL);
        for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx) {
                const int c = gy * CW + gx;
                for (int k = offsets[c]; k < offsets[c + 1]; ++k) fn(entries[k]);
            }
    }
};

// ---------- 预算制 A*（搜索状态跨帧保留） ----------
class PathFinder {
public:
    std::deque<std::pair<int, int>> queue;   // (agent, goalTile)
    long long expansions = 0;
    long long shortcuts = 0;      // 直线捷径命中数
    long long astarRuns = 0;      // 实际启动 A* 次数
    int budgetPerTick = 6000;
    int queueLimit = 4096;             // 排队上界，防止请求雪崩
    int maxExpansionsPerRequest = 20000; // 单次搜索累计节点上界（复杂地形下防止不可达目标空转）

    // 同一代理只保留一条排队请求；新目标覆盖旧目标，队列满时明确拒绝。
    // 若该代理正处在跨帧 A* 搜索中且目标改变，放弃旧搜索并重新排队。
    bool request(int agent, int goal) {
        if (agent < 0) return false;
        for (auto& [a, g] : queue) if (a == agent) { g = goal; return true; }
        if (active_.valid() && active_.id == agent) {
            if (active_.goal == goal) return true;
            active_ = Active{};
            queue.emplace_front(agent, goal);
            return true;
        }
        if (queue.size() >= static_cast<size_t>(queueLimit)) return false;
        queue.emplace_back(agent, goal);
        return true;
    }
    void process(const World& w, Agents& ag);
    void clear() { queue.clear(); active_ = Active{}; }

private:
    struct Node { int idx; float f, g; };
    struct Cmp { bool operator()(const Node& a, const Node& b) const { return a.f > b.f; } };
    struct Active {
        int id = -1, goal = -1;
        int spent = 0;            // 本次搜索累计扩展节点（跨帧累加）
        std::priority_queue<Node, std::vector<Node>, Cmp> open;
        bool valid() const { return id >= 0; }
    } active_;

    std::vector<float> g_;
    std::vector<int> came_;
    std::vector<uint32_t> stamp_;
    uint32_t cur_ = 0;
    bool lineWalkable(const World& w, int x0, int y0, int x1, int y1) const;
};

// ---------- 模拟主体 ----------
class Sim {
public:
    World world;
    Agents ag;
    AgentHash hash;
    PathFinder pf;
    Rng rng{1};
    float time = 0;
    int day = 1;
    int agentCap = AGENT_CAP_DEFAULT;
    bool paused = false;
    int speedMul = 1;               // 1 / 2 / 4
    int selected = -1;

    struct Stats {
        float tickMs = 0;
        int evals = 0;              // 上 tick 效用评估次数
        int pop = 0;
        int elders = 0;             // 老年居民数
        float avgHappy = 0;
        int births = 0, deaths = 0;
        int deathsHunger = 0, deathsThirst = 0, deathsAge = 0;
        std::array<int, static_cast<size_t>(Beh::COUNT)> behCounts{};
    } stats;

    // 议事状态（决议是全局短期共识；meetings 为累计议事次数）
    struct DecreeState {
        Decree type = Decree::None;
        float remain = 0;
        int participants = 0;
        int meetings = 0;
    } decree;

    std::deque<std::string> log;

    // ---------- 全局大陆 + 殖民地 ----------
    // 与 Agents 的 SoA 列分离：新增归属不改存档代理记录长度（向后兼容）。
    std::vector<uint8_t> agColony;        // 每个槽位所属殖民地 id
    [[nodiscard]] int colonyOf(int id) const {
        return (id >= 0 && id < static_cast<int>(agColony.size())) ? agColony[id] : 0;
    }
    [[nodiscard]] Vec2 colonyCenter(int id) const {
        const Colony* c = world.colony(colonyOf(id));
        return c ? c->center : world.camp;
    }
    // 居民只能在所属殖民地半径内活动：资源/饮水/建屋/社交都受它约束
    [[nodiscard]] bool inColonyRange(int id, int tile) const {
        const Vec2 c = colonyCenter(id);
        return dist2({static_cast<float>(tile % WORLD_W), static_cast<float>(tile / WORLD_W)}, c)
               <= COLONY_RADIUS * COLONY_RADIUS;
    }
    [[nodiscard]] int nearestFor(int id, Res type, int maxRing,
                                 int fromX = -1, int fromY = -1) const {
        const int ax = fromX >= 0 ? fromX : static_cast<int>(ag.x[id]);
        const int ay = fromY >= 0 ? fromY : static_cast<int>(ag.y[id]);
        const int t = world.grid.nearest(ax, ay, type, maxRing);
        return (t >= 0 && inColonyRange(id, t)) ? t : -1;
    }
    // 在 (x,y) 建立新殖民地；成功返回新 id，失败返回 -1（含规则校验、库存扣除与居民迁徙）
    int foundColony(int x, int y);
    // 聚焦某个殖民地：world.camp 随之移动，现有以 camp 为中心的逻辑自动跟随
    bool focusColony(int id);
    [[nodiscard]] int colonyPop(int id) const;
    [[nodiscard]] std::string coloniesJson() const;

    // ---------- 季节 / 天气 / 商队 ----------
    struct Caravan {
        int from = 0, to = 1;
        float t = 0;              // 行程进度 0..1
        int cargo = 0;            // 携带的粮（出发时已从库存扣除）
        int goods = 0;            // 到达时回馈的木/石量
        uint8_t goodsType = 0;    // 1 木 2 石
    };
    std::vector<Caravan> caravans;
    int tradeDeals = 0;           // 累计完成的商队交易
    Weather weather = Weather::Clear;
    float weatherIntensity = 0;

    [[nodiscard]] Season season() const {
        return static_cast<Season>(((day - 1) / SEASON_DAYS) % 4);
    }
    [[nodiscard]] int year() const { return (day - 1) / DAYS_PER_YEAR + 1; }
    [[nodiscard]] float seasonFrac() const {
        return static_cast<float>((day - 1) % SEASON_DAYS) / SEASON_DAYS;
    }
    // 不消耗主随机流的纯函数：同 (seed, day) 必得同一天气
    [[nodiscard]] Weather weatherForDay(int d) const;
    // 天气/季节对移动与心情的合成系数
    [[nodiscard]] float travelFactor() const;
    [[nodiscard]] float moraleBias() const;
    [[nodiscard]] std::string climateJson() const;
    void tickClimate();           // 跨天切换天气 + 商队推进

    // 历史时间序列（环形缓冲）：核心侧采样，帧与 /api/history 共用
    std::vector<HistorySample> history;
    size_t historyHead = 0;        // 最老样本下标
    int sampleAcc_ = 0;
    // 稳定性守卫：累计修复的非有限/越界值数量（正常演化应恒为 0）
    uint64_t guardRepairs = 0;
    uint64_t animTick_ = 0;        // 统一动画时基（tick 计数，前端插值/相位共用）
    [[nodiscard]] float animPhase() const {
        return std::fmod(static_cast<float>(animTick_) * SIM_DT * ANIM_BASE_HZ, 1.f);
    }
    void guardState();              // 每 tick 的数值健康自检与钳制
    void sampleHistory();           // 按 HISTORY_SAMPLE_TICKS 采样
    [[nodiscard]] std::vector<HistorySample> orderedHistory(int limit = 0) const;

    [[nodiscard]] float councilCooldown() const { return councilCd_; }
    [[nodiscard]] float ageOf(int id) const { return ag.age[id]; }
    // 个体寿命上限：基础寿命 + 外观种子派生的小幅浮动（确定性）
    [[nodiscard]] float lifeSpanOf(int id) const {
        return AGE_SPAN + static_cast<float>(ag.look[id] % 7) * DAY_LEN * 0.5f;
    }
    [[nodiscard]] bool isElder(int id) const { return ag.age[id] >= ELDER_AGE; }

    // 诊断：当前空闲槽数（须始终等于 cap 内 !alive 的槽位数）
    [[nodiscard]] size_t freeSlotCount() const { return freeSlots_.size(); }

    void newWorld(uint64_t seed, int initialPop, int cap = AGENT_CAP_DEFAULT);
    int spawnAgent(Vec2 pos);
    void tick();                    // 一个固定步长 SIM_DT
    void addLog(const std::string& s);

    bool save(const char* path);
    bool load(const char* path);

    [[nodiscard]] int agentNear(Vec2 tilePos, float radius) const;
    [[nodiscard]] int findDrinkSpot(int id, int maxR) const;
    int hutCount = 0;
    [[nodiscard]] float dayFrac() const { return std::fmod(time, DAY_LEN) / DAY_LEN; }
    [[nodiscard]] bool night() const { const float f = dayFrac(); return f > 0.72f || f < 0.06f; }
    [[nodiscard]] const char* clockStr() const;

private:
    float natureAcc_ = 0, birthAcc_ = 0, decayAcc_ = 0, caravanAcc_ = 0;
    float councilCd_ = 0;           // 全局议事冷却（模拟秒）
    // 最小 id 优先的空闲槽堆：spawnAgent 从 O(cap) 线性扫描降为 O(log n)，
    // 且保持与原实现一致的 id 分配顺序（确定性）。
    std::priority_queue<int, std::vector<int>, std::greater<int>> freeSlots_;
    void rebuildFreeSlots();

    void updateNeeds(float dt);
    void moveAgents(float dt);
    void resumeTasks(float dt);
    void evaluateAgents(float dt);
    void startBehavior(int id, Beh b);
    void evaluateOne(int id);
    int findHutSite(int id) const;
    void startWalk(int id, int goalTile);
    void killAgent(int id, const char* cause);

    // 行为协程
    Task behWander(int id);
    Task behForage(int id);
    Task behEatStock(int id);
    Task behDrink(int id);
    Task behSleep(int id, bool inHut);
    Task behSocialize(int id);
    Task behChop(int id);
    Task behGather(int id);
    Task behBuildHut(int id);
    Task behFish(int id);
    Task behRest(int id);
    Task behDiscuss(int id);
};

} // namespace col

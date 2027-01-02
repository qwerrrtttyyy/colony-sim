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
#include <col/Tuning.hpp>
#include <coroutine>
#include <queue>
#include <deque>
#include <chrono>
#include <utility>

namespace col {

enum class Beh : uint8_t {
    Idle = 0, Wander, Forage, EatStock, Drink, SleepGround, SleepHut,
    Socialize, ChopWood, GatherStone, BuildHut, Fish, Rest, Discuss, Mate,
    Appointed, Plan, COUNT
};
const char* behName(Beh b);

// 个体 context：出生人格（稳定） + 记忆经验（事件写入、随时间衰减）。
// 与 Agents 的 SoA 列分离，避免改动存档代理记录长度；整段独立持久化。
struct AgentContext {
    // 人格 0..255 → [0,1]；出生时由 rng 派生，终身不变
    uint8_t caution = 0;        // 谨慎：失败回避、夜间收敛
    uint8_t sociability = 0;    // 好社交：社交 / 议事偏好
    uint8_t attachment = 0;     // 恋家：回据点、睡眠、休养
    uint8_t industry = 0;       // 勤勉：采集、建造、垂钓
    // 记忆：全部随档持久化，热载入后个体经历延续
    uint8_t lastBeh = 0;        // 最近一次行为（Beh 枚举）
    uint8_t successStreak = 0;  // 连续成功（饱和 15）
    uint8_t failStreak = 0;     // 连续失败（饱和 15）
    uint16_t lastGoal = 0xFFFF; // 最近失败的目标 tile，0xFFFF 表示无
    float goalAvoid = 0.f;      // 回避该目标剩余秒
    float known = 0.f;          // 已知资源点记忆强度 0..1
    float outcome = 0.f;        // 近期成败倾向 -1..1
    uint32_t experience = 0;    // 累计完成的行为数（长期熟练度）
};

// 议事决议：居民商量后形成的短期 colony 共识，影响全体效用评分
enum class Decree : uint8_t {
    None = 0, Quarry, Lumber, Fish, Build, Recover, COUNT
};
const char* decreeName(Decree d);
// 决议 → 该决议鼓励的行为；None 返回 Beh::COUNT（哨兵）
Beh decreeBehavior(Decree d);

// 议题成因：会议纪要里「为什么这么决定」的可枚举理由
enum class CouncilReason : uint8_t {
    StatusQuo = 0, FoodShortage, StoneShortage, WoodShortage,
    HousingShortage, LowMorale, COUNT
};
const char* councilReasonName(CouncilReason r);
CouncilReason reasonForDecree(Decree d);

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
        // 协程内异常不再 terminate 整个进程：吞掉并计数，
        // 协程进入 final suspend 后由 resumeTasks 正常回收（见 Sim.cpp）。
        void unhandled_exception() noexcept;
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
[[nodiscard]] size_t coroutineExceptions() noexcept;   // 被安全吞掉的协程异常数（正常恒 0）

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
    std::vector<float> birthCd;    // 生育冷却（运行态，不进存档代理记录）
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
    // 热更新脚本参数（默认值等于加固前常量）；跨 newWorld / load 保留
    TuningParams tuning;

    struct Stats {
        float tickMs = 0;
        int evals = 0;              // 上 tick 效用评估次数
        int pop = 0;
        int elders = 0;             // 老年居民数
        float avgHappy = 0;
        int births = 0, deaths = 0;
        int deathsHunger = 0, deathsThirst = 0, deathsAge = 0;
        // 新增死因：疫病（拥挤）、失温、过劳、难产
        int deathsDisease = 0, deathsCold = 0, deathsExhaustion = 0, deathsBirth = 0;
        std::array<int, static_cast<size_t>(Beh::COUNT)> behCounts{};
    } stats;

    // 议事状态（决议是全局短期共识；meetings 为累计议事次数）
    struct DecreeState {
        Decree type = Decree::None;
        float remain = 0;
        int participants = 0;
        int meetings = 0;
        int elders = 0;              // 本届会议长者数
        CouncilReason reason = CouncilReason::StatusQuo;
        float adherence = 0;         // 遵守度 0..100：当前行为命中决议目标的人口占比
        int voters = 0;              // 加权总票数
        int winnerVotes = 0;         // 胜出议题得票
        int shared = 0;              // 本届会议共享的已知资源点数
        std::array<int, static_cast<size_t>(Decree::COUNT)> votes{};  // 各议题加权票
    } decree;

    // 会议纪要：环形缓冲，运行态可观测；不写入存档（载入/换世界重置）
    struct CouncilRecord {
        float time = 0;
        int day = 1;
        int index = 0;               // 第几次会议
        int decree = 0;
        int reason = 0;
        int participants = 0, elders = 0;
        int voters = 0, winnerVotes = 0;
        int shared = 0;              // 议事共享的已知资源点数
        std::array<int, static_cast<size_t>(Decree::COUNT)> votes{};
    };
    std::deque<CouncilRecord> councilHistory;

    // ---------- 据点政体：首领（世袭/选举）与可公示的据点计划 ----------
    // 运行态：制度、首领、计划与政体纪要不写入存档（与议事状态同口径），
    // 但个体名称与双亲关系由 AGID 段持久化，保证世袭链跨存档连续。
    struct PlanState {
        PlanType type = PlanType::None;
        int target = 0;          // 明确的目标数值（粮/屋/石/木/幸福点）
        int baseline = 0;        // 立项时的指标值
        int progress = 0;        // 当前指标值
        float remain = 0.f;      // 剩余任期（模拟秒）
        float duration = 0.f;    // 本届总任期
        int proposer = -1;       // 提出计划的首领 id
        [[nodiscard]] float ratio() const {
            const float d = static_cast<float>(target - baseline);
            return d > 0.f ? clampf((progress - baseline) / d, 0.f, 1.f) : 0.f;
        }
    };
    struct GovRecord {
        float time = 0;
        int day = 1;
        int kind = 0;            // 0 选举 1 继位 2 计划达成 3 计划未达成 4 立项 5 制度变更 6 任命执事 7 就任仪式
        int colony = 0;
        int leader = -1;
        int votes = 0, winnerVotes = 0;
        int plan = 0;
        int detail = 0;          // 纪要根据 kind 的附加数值（朝代 / 目标 / 完成率）
        std::string leaderName;  // 记下当时的名字：槽位复用后纪要仍可读
    };
    struct ColonyGov {
        Regime regime = Regime::Hereditary;
        int leader = -1;
        int dynasty = 0;         // 世系代数（含初代首领）
        int elections = 0, successions = 0, plansDone = 0, plansFailed = 0;
        int appointments = 0;   // 累计任命执事次数
        int steward = -1;       // 现任执事（首领任命，参与计划推行）
        float electionTimer = ELECTION_INTERVAL;
        float appointTimer = APPOINT_INTERVAL;
        // 待办仪式：由效用 AI 选中对应居民执行「被任命」/「计划」行为，不再后台直接生效
        int ceremonyFor = -1;   // 要执行「被任命」的居民 id
        int ceremonyKind = 0;   // 0 就任仪式（新首领） / 1 被任命为执事
        int stewardElect = -1;  // 已选定、等待被任命的执事人选
        bool planPending = false;  // 首领需到篝火主持立项
        PlanState plan;
        std::deque<GovRecord> history;
    };
    std::array<ColonyGov, MAX_COLONIES> gov_;
    NameStyle nameStyle_ = NameStyle::Chinese;
    std::vector<std::string> names_;      // 每槽位名称（AGID 段持久化）
    std::vector<int32_t> parentA_, parentB_;  // 双亲 id（-1 无），世袭继位依据

    [[nodiscard]] const std::string& agentName(int id) const;
    [[nodiscard]] int parentOf(int id, int which) const;
    [[nodiscard]] NameStyle nameStyle() const { return nameStyle_; }
    void setNameStyle(NameStyle s);
    [[nodiscard]] const ColonyGov& gov(int colonyId) const;
    [[nodiscard]] bool isLeader(int id) const;
    [[nodiscard]] bool isSteward(int id) const;
    void queueCeremony(int cid, int who, int kind, int stewardElect = -1);
    void finishCeremony(int cid, int who, int kind);
    void finishPlan(int cid);
    [[nodiscard]] std::string planJson() const;   // 制度 / 首领 / 计划 / 政体纪要
    bool setRegime(int colonyId, Regime r);

    std::deque<std::string> log;

    // ---------- 全局大陆 + 殖民地 ----------
    // 与 Agents 的 SoA 列分离：新增归属不改存档代理记录长度（向后兼容）。
    std::vector<uint8_t> agColony;        // 每个槽位所属殖民地 id
    void initGovernment(int onlyCid = -1);  // 换世界/载入/建据点后建立首领与首期计划
    void tickGovernment(float dt);        // 推进选举计时、计划进度与达成判定
    float govAcc_ = 0.f;                 // 政体低频通道累积秒（1s 一次）
    // 每人每次效用评估都要读目标行为：缓存成小数组，避免访问体积较大的政体对象
    std::array<uint8_t, MAX_COLONIES> planBeh_{};
    uint8_t decreeTarget_ = static_cast<uint8_t>(Beh::COUNT);
    void holdElection(int cid);
    void succeedLeader(int cid, int dead);
    void proposePlan(int cid);
    void updatePlan(int cid, float dt);
    void appendGovRecord(int cid, int kind, int leader, int votes, int winnerVotes,
                         int plan, int detail);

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
        const int ax = fromX >= 0 ? fromX : tileCoord(ag.x[id], WORLD_W);
        const int ay = fromY >= 0 ? fromY : tileCoord(ag.y[id], WORLD_H);
        // 个体视野是 tile 级硬上限：居民只知道附近资源，不再对整块据点半径全知。
        const int t = world.grid.nearest(ax, ay, type, maxRing, visionRadius(id));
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
    // 每据点独立库存：Colony::stock 是唯一真相；找不到据点时回退兼容镜像。
    [[nodiscard]] Stockpile& colonyStock(int colonyId);
    [[nodiscard]] const Stockpile& colonyStock(int colonyId) const;
    [[nodiscard]] Stockpile& agentStock(int agentId) { return colonyStock(colonyOf(agentId)); }
    [[nodiscard]] const Stockpile& agentStock(int agentId) const { return colonyStock(colonyOf(agentId)); }
    // 个体视野：基础半径受夜间 / 天气 / 年龄 / 健康 / 信息共享修正，运行态推导不落盘
    [[nodiscard]] int visionRadius(int agentId) const;
    [[nodiscard]] float sharedVision(int agentId) const {
        return (agentId >= 0 && agentId < static_cast<int>(sharedVis_.size())) ? sharedVis_[agentId] : 0.f;
    }
    // 个体 context（人格 + 记忆）：只读用于 API/诊断，写入统一走 rememberOutcome
    [[nodiscard]] const AgentContext& agentContext(int agentId) const;
    [[nodiscard]] uint8_t contextTrait(int agentId, int k) const;
    // 决议生效时，对应行为的资源搜索半径放宽（评分与执行必须用同一口径）
    [[nodiscard]] int decreeRadius(Beh b, int base) const;
    // 各议题紧迫度（确定性，由库存/人口/房屋/心情推出）——提案与投票的公共基准
    [[nodiscard]] std::array<float, static_cast<size_t>(Decree::COUNT)> decreeUrgency() const;
    [[nodiscard]] float decreeAdherence() const;   // 当前人口对生效决议的遵守度 0..100
    [[nodiscard]] std::string councilJson() const; // 会议纪要 + 当前决议诊断
    [[nodiscard]] float ageOf(int id) const { return ag.age[id]; }
    // 个体寿命上限：基础寿命 + 外观种子派生的小幅浮动（确定性）
    [[nodiscard]] float lifeSpanOf(int id) const {
        return AGE_SPAN + static_cast<float>(ag.look[id] % 7) * DAY_LEN * 0.5f;
    }
    [[nodiscard]] bool isElder(int id) const { return ag.age[id] >= ELDER_AGE; }

    // 诊断：当前空闲槽数（须始终等于 cap 内 !alive 的槽位数）
    [[nodiscard]] size_t freeSlotCount() const { return freeSlots_.size(); }

    void newWorld(uint64_t seed, int initialPop, int cap = AGENT_CAP_DEFAULT);
    // age >= 0 时为新生儿（年龄 0 起算、婴儿体质）；否则按初始世界口径随机年龄。
    // colony >= 0 时把新生儿记入指定据点（生育发生在双亲所属据点，未必是当前聚焦据点）。
    int spawnAgent(Vec2 pos, float age = -1.f, int colony = -1);

    // ---------- 单位面积容人限制（承载量 / 局部密度） ----------
    // 据点承载量 = 圆形活动面积 / 每人格数 + 本据点房屋加成；由每 tick 的统计缓存驱动。
    [[nodiscard]] int colonyCapacity(int colonyId) const;
    [[nodiscard]] int cachedColonyPop(int colonyId) const;   // O(1) 读每 tick 缓存
    [[nodiscard]] float crowdOf(int colonyId) const;   // 拥挤超量比例，0 = 未超载
    [[nodiscard]] int localCrowd(int x, int y) const;  // (2r+1)² 局部窗口内的活人数
    void tick();                    // 一个固定步长 SIM_DT
    void addLog(const std::string& s);

    bool save(const char* path);
    bool load(const char* path);

    [[nodiscard]] int agentNear(Vec2 tilePos, float radius) const;
    // urgent=true 时按求生本能放宽到 maxR（饮水是生存需求，不受个体视野/记忆限制），
    // 普通决策仍受 visionRadius 硬上限约束。
    [[nodiscard]] int findDrinkSpot(int id, int maxR, bool urgent = false) const;
    int hutCount = 0;
    [[nodiscard]] float dayFrac() const { return std::fmod(time, DAY_LEN) / DAY_LEN; }
    [[nodiscard]] bool night() const { const float f = dayFrac(); return f > 0.72f || f < 0.06f; }
    [[nodiscard]] const char* clockStr() const;

private:
    float natureAcc_ = 0, decayAcc_ = 0, caravanAcc_ = 0;
    // 每 tick 在 updateNeeds 的既有 O(cap) 遍历里刷新，供效用评分 / 生育 / HUD O(1) 读取
    std::array<int, MAX_COLONIES> colonyPops_{}, colonyHuts_{}, colonyCaps_{};
    std::array<float, MAX_COLONIES> colonyCrowd_{};
    std::vector<float> localCrowd_;   // 局部拥挤度缓存（每 12 tick 错峰刷新，避免每人每帧扫桶）
    // 房屋去重位图：承载量按「小屋座数」而非「有房人数」统计，支持一屋多住。
    std::vector<uint32_t> hutSeen_;
    uint32_t hutSeenStamp_ = 0;
    void assignHutResidents();   // 低频把空闲床位分配给同据点成年居民
    float councilCd_ = 0;           // 全局议事冷却（模拟秒）
    // 议事 / 社交带来的短期「已知资源点」共享加成剩余秒（运行态，独立于 SoA 列，
    // 不改存档代理记录长度；newWorld / spawn / load 时重置）。
    std::vector<float> sharedVis_;
    // 个体 context：每居民一份人格与记忆，完整随档持久化（CTX 段）
    std::vector<AgentContext> ctx_;
    void rememberOutcome(int id, bool success, int goalTile);
    [[nodiscard]] int planMetric(int cid, PlanType p) const;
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
    void startWalk(int id, int goalTile, bool urgent = false);
        // selfCoroutine：调用者就是 id 自己的行为协程（难产）。此时不能销毁协程帧，
    // 否则 co_return 写回帧会踩已释放内存；帧由 resumeTasks 在 done 后回收。
    void killAgent(int id, const char* cause, bool selfCoroutine = false);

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
    Task behMate(int id);
    Task behAppointed(int id, int kind);   // 0 就任仪式 / 1 被任命为执事
    Task behPlan(int id);                  // 首领主持立项
};

} // namespace col

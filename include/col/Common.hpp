#pragma once
// ============================================================
// Common.hpp —— 公共类型 / 常量 / 随机数 / 噪声（C++20）
// ============================================================
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <vector>
#include <array>
#include <string>
#include <span>
#include <concepts>
#include <ranges>
#include <algorithm>
#include <functional>
#include <numeric>

namespace col {

// ---------- 世界常量 ----------
inline constexpr int WORLD_W = 256;
inline constexpr int WORLD_H = 256;
inline constexpr int CHUNK = 16;                 // 渲染区块边长（tile）
inline constexpr int TILE_W = 32;                // 等距菱形宽（像素）
inline constexpr int TILE_H = 16;                // 等距菱形高
inline constexpr int ELEV_PX = 6;                // 每级海拔的屏幕抬升
inline constexpr float DAY_LEN = 150.f;          // 一天时长（模拟秒）
inline constexpr float SIM_DT = 1.f / 30.f;      // 固定模拟步长
inline constexpr int MAX_AGENTS = 2400;
inline constexpr int AGENT_CAP_DEFAULT = 32;      // 小社群：默认几十人，--agents 可覆盖到 MAX_AGENTS

// ---------- 生命周期与议事（单位：模拟秒；1 天 = DAY_LEN 秒） ----------
inline constexpr float ELDER_AGE = 10.f * DAY_LEN;       // 进入老年：白发 / 拐杖 / 步速下降
inline constexpr float AGE_SPAN = 16.f * DAY_LEN;        // 基础寿命，叠加外观派生的个体浮动
inline constexpr float SPAWN_AGE_MIN = 1.f * DAY_LEN;    // 新居民初始年龄范围（初始世界即有长者）
inline constexpr float SPAWN_AGE_MAX = 13.f * DAY_LEN;
inline constexpr float COUNCIL_COOLDOWN = 45.f;          // 全局议事冷却
inline constexpr float DECREE_DURATION = 60.f;           // 议事决议有效期
// 议事投票：长者票权 2、普通 1；加权票需过半才形成决议
inline constexpr int COUNCIL_ELDER_VOTE_WEIGHT = 2;
inline constexpr int COUNCIL_MIN_PARTICIPANTS = 2;       // 法定参与人数
inline constexpr float COUNCIL_VOTE_QUORUM = 0.5f;       // 胜出需严格过半加权票
inline constexpr int COUNCIL_HISTORY_CAPACITY = 24;      // 会议纪要环形上限（运行态，不进存档）
// 决议只放大「本就可行」的行为，不越过需求/资源/地形门槛
inline constexpr float DECREE_BOOST_MUL = 1.8f;
inline constexpr float DECREE_BOOST_ADD = 0.06f;
// 决议生效期间，居民对目标资源的搜索半径加成（评分与协程一致，避免「选中却找不到」）
inline constexpr int DECREE_SEARCH_BONUS = 6;

// ---------- 个体视野（切比雪夫半径，tile；运行态推导，不落盘） ----------
// 居民只知道「自己视野内」的资源/饮水点，取代据点半径内的全知查询。
inline constexpr int VISION_BASE = 9;
inline constexpr int VISION_MIN = 4;
inline constexpr int VISION_MAX = 16;
inline constexpr float VISION_NIGHT_MUL = 0.70f;    // 夜间看不远
inline constexpr float VISION_ELDER_MUL = 0.85f;    // 年长视力下降
inline constexpr float VISION_HEALTH_MUL = 0.85f;   // 健康 < 50 时
inline constexpr float VISION_WEATHER_MUL = 0.80f;  // 雾 / 雪 / 风暴
inline constexpr int VISION_SHARE_BONUS = 3;        // 议事 / 社交信息共享加成
inline constexpr float COUNCIL_SHARE_DURATION = 30.f;
inline constexpr float SOCIAL_SHARE_DURATION = 18.f;

// ---------- 个体 context：人格 + 记忆经验 ----------
// 记忆随时间衰减，全部字段随档持久化；人格由出生种子派生，终身稳定。
inline constexpr float CTX_KNOWN_DECAY = 180.f;    // 已知资源点记忆半衰尺度（模拟秒）
inline constexpr float CTX_OUTCOME_DECAY = 90.f;   // 近期成败倾向衰减尺度
inline constexpr float CTX_GOAL_AVOID = 20.f;      // 失败目标回避时长
inline constexpr float CTX_TRAIT_EFFECT = 0.45f;  // 人格对效用评分的最大相对影响
inline constexpr float CTX_MEMORY_EFFECT = 0.30f;  // 记忆/熟练度对效用评分的最大相对影响
inline constexpr int CTX_KNOWN_VISION_BONUS = 1;   // 记得资源点时的视野加成
inline constexpr uint32_t AGCTX_MAGIC = 0x54585443; // "CTXT"
inline constexpr uint32_t AGCTX_VERSION = 1;
inline constexpr size_t AGCTX_REC = 28;            // 固定长度紧凑记录（不含 padding）

// ---------- 历史采样 / 动画 / 稳定性 ----------
inline constexpr int HISTORY_SAMPLE_TICKS = 60;   // 每 60 tick（2 模拟秒）采一次样
inline constexpr int HISTORY_CAPACITY = 180;     // 环形缓冲容量（约 6 分钟模拟时间）
inline constexpr float ANIM_BASE_HZ = 6.f;       // 统一动画基准频率（篝火 / 行走 / 气泡共用）
inline constexpr size_t MAX_HTTP_BODY = 1024 * 1024;      // HTTP 请求体上限
inline constexpr size_t MAX_HTTP_RAW = 2 * 1024 * 1024;   // 单次收包累积上限
inline constexpr size_t MAX_WS_MESSAGE = 512 * 1024;      // 单条 WS 消息上限

// ---------- 全局大陆 + 殖民地模式 ----------
// 大陆是全图 256×256；殖民地只是大陆上一个半径有限的据点。
inline constexpr float COLONY_RADIUS = 22.f;      // 居民活动半径（tile）
inline constexpr float COLONY_MIN_GAP = 56.f;     // 两个殖民地中心最小间距
inline constexpr int MAX_COLONIES = 24;           // 殖民地数量上限
inline constexpr int COLONY_NAME_LEN = 24;        // 固定长度名称（存档/JSON 友好）
inline constexpr int COLONY_FOOD_COST = 12;       // 建立新殖民地消耗的库存
inline constexpr int COLONY_WOOD_COST = 8;
inline constexpr int COLONY_STONE_COST = 4;
inline constexpr int COLONY_SETTLERS = 18;        // 从原殖民地迁出的居民数

// ---------- 单位面积容人限制 / 承载量 ----------
// 据点是半径 COLONY_RADIUS 的圆，面积 πr²；每 COLONY_AREA_PER_PERSON 格面积容纳 1 人。
// 小屋提供额外居住面积，让「建屋 — 承载量 — 人口」形成反馈环。
inline constexpr float COLONY_AREA_PER_PERSON = 12.f;
inline constexpr int HUT_CAPACITY_BONUS = 4;        // 每间小屋 +4 人
inline constexpr int HUT_RESIDENTS = 4;              // 每间小屋可住人数（与承载加成对齐）
inline constexpr int HUT_ASSIGN_PERIOD = 60;         // 入住分配周期（tick，错峰低频）
inline constexpr int MIN_COLONY_CAPACITY = 8;
inline constexpr int LOCAL_DENSITY_RADIUS = 2;      // 5×5 = 25 格的局部面积窗口
inline constexpr int LOCAL_DENSITY_MAX = 6;         // 窗口内最多 6 人（0.24 人/格）
inline constexpr float CROWD_MAX_PRESSURE = 1.5f;   // 拥挤超量钳位，避免初始大人口世界瞬间崩盘
inline constexpr float CROWD_HEALTH_DRAIN = 0.55f;  // 拥挤疫病对健康的每秒衰减（慢性压力，非开局屠杀）
inline constexpr float CROWD_MOOD_PENALTY = 20.f;   // 拥挤对幸福目标的惩罚

// ---------- 新增死亡因素 ----------
inline constexpr float COLD_HEALTH_DRAIN = 1.10f;   // 失温：冬/雪/风暴 + 夜间 + 无屋
inline constexpr float EXHAUST_HEALTH_DRAIN = 0.80f;// 过劳：疲劳 > 92 且未休息
inline constexpr float EXHAUST_FATIGUE = 92.f;

// ---------- 生育 ----------
inline constexpr float FERTILE_AGE_MIN = 1.f * DAY_LEN;   // 成年（模拟秒）
inline constexpr float FERTILE_AGE_MAX = ELDER_AGE;       // 老年之前（与老年起点对齐）
inline constexpr float BIRTH_COOLDOWN = 90.f;             // 双亲生育冷却
inline constexpr int BIRTH_FOOD_COST = 6;                 // 一次生育消耗的据点存粮
inline constexpr float BIRTH_RISK = 0.06f;                // 难产概率（确定性哈希，不动 rng 流）
inline constexpr int MATE_TICKS = 90;                     // 生育行为协程动作时长（tick）

// ---------- 季节 / 天气 / 商队 ----------
inline constexpr int SEASON_DAYS = 4;            // 每季天数（16 天 = 1 年，与寿命尺度对齐）
inline constexpr int DAYS_PER_YEAR = 4 * SEASON_DAYS;
inline constexpr float CARAVAN_INTERVAL = 45.f;  // 商队派发间隔（模拟秒）
inline constexpr float CARAVAN_TRIP = 60.f;      // 单程时长（模拟秒）
inline constexpr int CARAVAN_FOOD_COST = 3;      // 每次出行的粮耗
inline constexpr int MAX_CARAVANS = 8;

// ---------- 据点政体 / 首领 / 据点计划 ----------
enum class Regime : uint8_t { Hereditary = 0, Elective, COUNT };   // 世袭首领制 / 选举制
const char* regimeName(Regime r);
enum class PlanType : uint8_t {
    None = 0, Food, Housing, Stone, Timber, Morale, COUNT
};
const char* planName(PlanType p);
inline constexpr int AGENT_NAME_LEN = 24;        // 名称存档固定长度（UTF-8，含结尾 0）
inline constexpr uint32_t AGID_MAGIC = 0x44494741; // "AGID" 身份段（名称 + 双亲）
inline constexpr uint32_t AGID_VERSION = 2;   // v2：段头追加名册风格字段
inline constexpr size_t AGID_REC = 4 + 4 + AGENT_NAME_LEN;  // parentA/parentB/name
inline constexpr float PLAN_DURATION = 2.f * DAY_LEN;        // 一届据点计划任期
inline constexpr float APPOINT_INTERVAL = 3.f * DAY_LEN;    // 首领任命执事的周期
inline constexpr float CEREMONY_TICKS = 90;                  // 被任命 / 立项仪式时长（tick）
inline constexpr int GOV_CEREMONY_RADIUS = 9;                // 仪式聚拢半径（tile）
inline constexpr float STEWARD_PLAN_MUL = 1.15f;             // 执事对当前计划目标行为的加成
inline constexpr float ELECTION_INTERVAL = 2.f * DAY_LEN;    // 选举制改选周期
inline constexpr float PLAN_BOOST_MUL = 1.25f;               // 计划是长期倾向：温和放大，不盖过议事决议
inline constexpr float PLAN_BOOST_ADD = 0.03f;
inline constexpr int GOV_HISTORY_CAPACITY = 12;              // 每据点政体纪要环形上限
// 个体名称生成器：由 (世界种子, 外观种子, id, 风格) 纯函数派生，不消费 rng 流。
enum class NameStyle : uint8_t { Chinese = 0, Western, COUNT };
const char* nameStyleName(NameStyle s);
std::string makeAgentName(uint64_t seed, uint16_t look, int id, NameStyle style);

enum class Season : uint8_t { Spring = 0, Summer, Autumn, Winter, COUNT };
enum class Weather : uint8_t { Clear = 0, Rain, Snow, Fog, Storm, COUNT };
const char* seasonName(Season s);
const char* weatherName(Weather w);

// ---------- 基础类型 ----------
struct Vec2 {
    float x = 0, y = 0;
    constexpr auto operator<=>(const Vec2&) const = default;   // C++20 三路比较
    constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
};

[[nodiscard]] inline constexpr int tileIdx(int x, int y) { return y * WORLD_W + x; }
[[nodiscard]] inline constexpr bool inWorld(int x, int y) {
    return x >= 0 && y >= 0 && x < WORLD_W && y < WORLD_H;
}
[[nodiscard]] inline constexpr float dist2(Vec2 a, Vec2 b) {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

enum class Biome : uint8_t {
    DeepWater = 0, Water, Sand, Grass, Forest, Hill, Mountain, Snow, COUNT
};
enum class Res : uint8_t { None = 0, Tree, Berry, Stone };
enum class Building : uint8_t { None = 0, Hut, Campfire };

[[nodiscard]] inline constexpr bool isWater(Biome b) {
    return b == Biome::DeepWater || b == Biome::Water;
}
[[nodiscard]] inline constexpr bool walkableBiome(Biome b) {
    return !isWater(b) && b != Biome::Mountain;
}

// ---------- 随机数（splitmix64，确定性） ----------
struct Rng {
    uint64_t s;
    explicit constexpr Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    [[nodiscard]] constexpr uint64_t next() {
        s += 0x9E3779B97F4A7C15ull;
        uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    [[nodiscard]] constexpr float f01() { return static_cast<float>(next() >> 40) / 16777216.f; }
    [[nodiscard]] constexpr float range(float a, float b) { return a + (b - a) * f01(); }
    [[nodiscard]] constexpr int irange(int a, int b) { return a + static_cast<int>(next() % static_cast<uint64_t>(b - a + 1)); }
    [[nodiscard]] constexpr uint64_t state() const { return s; }
    constexpr void setState(uint64_t v) { s = v; }
};

// CRC32（IEEE 802.3 多项式），存档两段共用
[[nodiscard]] uint32_t crc32(std::span<const uint8_t> data);
[[nodiscard]] inline uint32_t crc32(const uint8_t* data, size_t n) {
    return crc32(std::span<const uint8_t>(data, n));
}

// ---------- 值噪声 + fBm ----------
class Noise {
public:
    explicit Noise(uint64_t seed) {
        Rng r(seed);
        auto first = p_.begin();
        std::iota(first, first + 256, uint8_t{0});
        for (int i = 255; i > 0; --i) std::swap(p_[i], p_[r.next() % (i + 1)]);
        for (int i = 0; i < 512; ++i) p_[i] = p_[i & 255];
    }
    [[nodiscard]] float n2(float x, float y) const {
        const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
        const float xf = x - xi, yf = y - yi;
        const float u = xf * xf * (3 - 2 * xf), v = yf * yf * (3 - 2 * yf);
        const float a = h2(xi, yi), b = h2(xi + 1, yi), c = h2(xi, yi + 1), d = h2(xi + 1, yi + 1);
        return (a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v) * 2.f - 1.f;
    }
    [[nodiscard]] float fbm(float x, float y, int oct) const {
        float sum = 0, amp = 1, freq = 1, norm = 0;
        for (int i = 0; i < oct; ++i) {
            sum += n2(x * freq, y * freq) * amp;
            norm += amp; amp *= 0.5f; freq *= 2.f;
        }
        return sum / norm;
    }
private:
    [[nodiscard]] float h2(int x, int y) const { return p_[(p_[x & 255] + y) & 255] / 255.f; }
    std::array<uint8_t, 512> p_{};
};

// ---------- C++20 concept：空间桶遍历回调 ----------
// 用于约束 AgentHash::forEachInRect 等热路径，编译期给出清晰的错误信息。
template <class F, class... Args>
concept IndexVisitor = std::invocable<F&, Args...>;

// ---------- 工具 ----------
[[nodiscard]] inline constexpr float clampf(float v, float a, float b) {
    return v < a ? a : (v > b ? b : v);
}
[[nodiscard]] inline constexpr float lerpf(float a, float b, float t) { return a + (b - a) * t; }
[[nodiscard]] inline constexpr float smooth01(float a, float b, float x) {
    const float t = clampf((x - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

// 坐标取整：float→int 对 NaN/Inf/越界值是未定义行为（UBSan float-cast-overflow）。
// 所有由代理坐标推导 tile 的热路径统一走这里，先钳进世界域再转换。
[[nodiscard]] inline int tileCoord(float v, int hi) noexcept {
    if (!std::isfinite(v)) return 0;
    return static_cast<int>(clampf(v, 0.f, static_cast<float>(hi - 1)));
}

// 中文行为名 / 生物群系名（HUD 用）
const char* biomeName(Biome b);
const char* biomeNameEn(Biome b);

} // namespace col

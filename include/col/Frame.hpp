#pragma once
// ============================================================
// Frame.hpp —— 前端无关的「帧快照协议」与「输入命令协议」
//
// 核心只产出不可变快照，不持有任何 SDL / 浏览器对象；
// 每个前端插件消费同一份 Frame，各自决定如何画。
// ============================================================
#include <col/Common.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace col {

class Sim;   // 仅前向声明：协议头不拉入模拟实现

// ---------- 网络输入约束 ----------
constexpr int MAX_VIEWPORT_HALF = 64;       // 单侧视口半径上限（tile）
constexpr int MAX_TICKS_PER_COMMAND = 600;  // 单条 Tick 命令上界
constexpr uint32_t FRAME_PROTOCOL_VERSION = 2;

// 帧增量标志：哪些降频字段本次要发
struct DeltaFlags {
    bool meta = true;
    bool dots = true;
    bool log = true;
    bool stats = true;   // 历史序列通道（低频，供统计图使用）
};

// 静态地形（运行时不变，仅换世界/载入时重建一次）。
// 像素前端用它烘焙区块纹理；JSON 前端不需要，故不序列化。
struct TerrainSnapshot {
    std::vector<uint8_t> biome;   // 全图 WORLD_W*WORLD_H
    std::vector<uint8_t> elev;
    uint64_t revision = 0;
};
std::shared_ptr<const TerrainSnapshot> makeTerrainSnapshot(const Sim& sim);

// ---------- 命令：所有前端的输入统一归一化为 Command ----------
enum class Cmd : uint8_t {
    None = 0,
    Pause, Speed1, Speed2, Speed4,
    Save, Load, NewWorld,
    ZoomIn, ZoomOut, Pan, PanPixels, Select, Follow,
    ToggleHelp, ToggleDebug, Screenshot, Escape,
    SetViewport, Tick,
    FoundColony, FocusColony,     // 全局大陆上建立 / 聚焦殖民据点
    SetRegime, SetNameStyle,      // 切换据点制度 / 名册风格（管理员）
    COUNT
};
struct Command {
    Cmd type = Cmd::None;
    float a = 0, b = 0;          // 泛用浮点参数（平移量 / tile 坐标 / 相机）
    int i = 0, j = 0, k = 0;     // 泛用整数参数（速度 / zoom / 视口尺寸）
};
// 网络侧允许的命令（观赛型：只改自己的视口/选中）；管理员命令需 privileged=true
bool networkCommandAllowed(Cmd c);
// 统一校验：枚举范围、浮点有限性、整数范围、视口面积上界、tick 上界
bool validateCommand(const Command& c, bool privileged);
const char* cmdName(Cmd c);

// ---------- 视口：前端告诉核心「我要看哪块瓦片」 ----------
struct Viewport {
    int x0 = 0, y0 = 0, x1 = 47, y1 = 47;  // 含端点的 tile 范围
    float camX = WORLD_W / 2.f, camY = WORLD_H / 2.f;
    int zoom = 2;
    int hx = 24, hy = 24;                   // 非对称视口半径（tile）
    [[nodiscard]] constexpr int w() const { return x1 - x0 + 1; }
    [[nodiscard]] constexpr int h() const { return y1 - y0 + 1; }
};

// 唯一的视口钳制实现：相机 / 缩放 / 非对称半径 / 矩形边界。
// App（本地路径）与 Session（网络会话）共用，避免两份逻辑漂移。
void clampViewport(Viewport& vp);

// ---------- 精灵种类（与具体纹理实现解耦） ----------
enum class SprKind : uint8_t {
    TreeA = 0, TreeB, BushRipe, BushEmpty, Stone, Hut,
    FireA, FireB, Agent, COUNT
};
// flip 字节复用未使用位，保持 9B 精灵记录与 7 元 JSON 数组不变：
//   bit0 水平翻转；bit2 年长外观（白发 / 拐杖 / 微驼背）
constexpr uint8_t SPR_FLIP_MASK = 0x01;
constexpr uint8_t SPR_FLIP_ELDER = 0x04;
constexpr uint8_t SPR_FLIP_LEADER = 0x08;   // 据点首领（王冠标记）
constexpr uint8_t SPR_FLIP_STEWARD = 0x10;  // 首领任命的执事（青色徽记）
// sprite 打包里 overlay 只有 2 bit（variant 占 6 bit）；第 3 位借用 flip 的空闲位，
// 让 overlay 4..7（货包 / 任命 / 立项）在增量帧与关键帧都能无损往返。
constexpr uint8_t SPR_FLIP_OVERLAY_HI = 0x20;
[[nodiscard]] inline uint8_t packSpriteFlip(uint8_t flip, uint8_t overlay) {
    return static_cast<uint8_t>((flip & SPR_FLIP_MASK)
        | (flip & (SPR_FLIP_ELDER | SPR_FLIP_LEADER | SPR_FLIP_STEWARD))
        | ((overlay & 4) ? SPR_FLIP_OVERLAY_HI : 0));
}
[[nodiscard]] inline uint8_t unpackSpriteFlip(uint8_t packed) {
    return static_cast<uint8_t>(packed & ~SPR_FLIP_OVERLAY_HI);
}
[[nodiscard]] inline uint8_t unpackSpriteOverlay(uint8_t variantByte, uint8_t flipByte) {
    return static_cast<uint8_t>(((variantByte >> 6) & 3)
        | ((flipByte & SPR_FLIP_OVERLAY_HI) ? 4 : 0));
}

struct Sprite {
    float x = 0, y = 0;      // tile 坐标（浮点）
    float key = 0;           // 深度排序键（x+y 系）
    SprKind kind = SprKind::TreeA;
    uint8_t variant = 0;     // Agent: model*6 + facing*2 + frame（8 种外观模型）
    uint8_t overlay = 0;     // 0 无 1 Zzz 2 聊天气泡 3 议事气泡
    uint8_t flip = 0;        // SPR_FLIP_MASK | SPR_FLIP_ELDER
    int id = -1;             // 关联的 agent id（-1 表示资源/建筑）
    bool shadow = false;
};

struct SelectedView {
    bool valid = false;
    int id = -1;
    std::string title;       // "居民 #12 · 伐木"
    std::string subtitle;    // "草原 · 有屋 · (128,128)"
    float bars[5] = {0, 0, 0, 0, 0};  // 饥饿/口渴/疲劳/健康/幸福，0..1
};

// ---------- 帧快照 ----------
struct Frame {
    uint32_t version = 1;
    // 网络语义：帧序号 / 模拟 tick / 服务端时钟 / 会话 / 地形版本
    uint64_t seq = 0;
    uint64_t tick = 0;
    uint64_t serverTimeMs = 0;
    uint64_t sessionId = 0;
    uint64_t terrainRevision = 0;
    std::shared_ptr<const TerrainSnapshot> terrain;  // 可选，像素前端用
    // 世界元数据
    float time = 0;
    int day = 1;
    float dayFrac = 0;
    bool night = false;
    int phase = 1;               // 昼夜阶段 0黎明 1白天 2黄昏 3夜晚
    float elapsedDays = 0;       // 累计模拟天数（浮点）
    std::string dayLabel;        // "第 3 天 · 07:12"
    float animPhase = 0;         // 统一动画相位 0..1
    uint64_t repairs = 0;        // 稳定性守卫累计修复数
    std::string historyJson;     // 统计图的时序数据（降频通道）
    std::string coloniesJson;    // 全局大陆上的殖民地清单（降频通道）
    std::string climateJson;     // 季节/天气/商队路线（降频通道）
    std::string councilJson;     // 会议纪要 + 当前决议诊断（stats 降频通道，关键帧必带）
    std::string planJson;        // 政体 / 首领 / 据点计划 + 政体纪要（stats 降频通道）
    int activeColony = 0;        // 当前聚焦的殖民地
    int colonyCount = 1;
    int season = 0;              // Season 枚举值
    const char* seasonLabel = "春";
    int year = 1;
    float seasonFrac = 0;
    int weather = 0;             // Weather 枚举值
    const char* weatherLabel = "晴";
    float weatherIntensity = 0;
    int caravans = 0;            // 在途商队数
    int tradeDeals = 0;          // 累计完成交易
    int pop = 0, births = 0, deaths = 0, huts = 0;
    int elders = 0;              // 老年居民数
    // 单位面积容人限制 / 新增死因 / 生育诊断（随 meta 通道降频同步）
    int carrying = 0;            // 当前聚焦据点承载量
    float crowd = 0;             // 拥挤超量比例，0 = 未超载
    int fertile = 0;             // 当前具备生育条件的居民数
    int deathsHunger = 0, deathsThirst = 0, deathsAge = 0;
    int deathsDisease = 0, deathsCold = 0, deathsExhaustion = 0, deathsBirth = 0;
    int decree = 0;              // Decree 枚举值（0 无决议）
    float decreeRemain = 0;      // 决议剩余秒
    int councilMeetings = 0;     // 累计议事次数
    float avgVision = 0;         // 全体平均视野半径（tile，个体状态 + 信息共享推导）
    float avgKnown = 0;          // 全体平均「已知资源点」记忆强度 0..1
    float avgExperience = 0;     // 全体平均累计完成行为数（长期熟练度）
    float decreeAdherence = 0;   // 遵守度 0..100（当前行为命中决议目标的人口占比）
    int decreeReason = 0;        // CouncilReason 枚举值（最近一次会议）
    int decreeVoters = 0, decreeWinnerVotes = 0;   // 最近一次会议加权票型摘要
    // 据点政体与计划摘要（完整信息在 planJson 通道 / /api/plan）
    int regime = 0, leader = -1, elections = 0;
    int plan = 0;                // PlanType 枚举值
    float planRatio = 0, planRemain = 0;
    std::string leaderName, planName;
    float avgHappy = 0, tickMs = 0;
    int food = 0, wood = 0, stone = 0;
    bool paused = false;
    int speedMul = 1;
    int evals = 0;
    size_t pathQueue = 0;
    long long expansions = 0;
    std::string clock;       // "HH:MM"
    // 调试 / 展示辅助
    int selected = -1;
    bool showHelp = false, showDebug = false;
    float fps = 0, frameMs = 0;
    float camX = 0, camY = 0;
    int zoom = 2;
    // 视口瓦片通道（行主序，长度 = viewport.w()*viewport.h()）
    Viewport viewport;
    std::vector<uint8_t> biome, elev, res, ripe, building;
    // 小地图（128×128 biome 索引，2×2 采样）
    std::vector<uint8_t> minimap;
    // 精灵 + 小地图上的代理点
    std::vector<Sprite> sprites;
    std::vector<std::pair<float, float>> agentDots;  // tile 坐标
    SelectedView selectedView;
    std::vector<std::string> log;
    float firePhase = 0;     // 篝火帧相位
    float nightAlpha = 0;    // 0..1
};

// 昼夜阶段名（0黎明 1白天 2黄昏 3夜晚）
const char* phaseName(int p);
// 把核心历史环形缓冲序列化为统计图数据源；limit>0 取最近 limit 条
std::string historyToJson(const Sim& sim, int limit = 0);

// 由模拟状态构建一帧；核心侧唯一的数据出口（离线快照 / 单会话路径）。
Frame buildFrame(const Sim& sim, const Viewport& vp,
                 std::optional<int> selected = std::nullopt);
// 拆分的两个阶段：世界级数据可按 tick 缓存一次，视口投影每会话各做一次。
// withMinimap=false 用于网络路径（静态小地图由握手提供，无需每帧重采样 128×128）。
void fillWorldFrame(const Sim& sim, Frame& f);
void projectViewport(const Sim& sim, const Viewport& vp, Frame& f,
                     std::optional<int> selected = std::nullopt, bool withMinimap = true);
// 序列化为完整帧 JSON（瓦片/小地图通道用 base64），离线快照 / 回放 / 回归用
std::string frameToJson(const Frame& f);
// 连接握手：一次性的静态数据（全图地形/海拔、小地图、常量、地形版本）
std::string handshakeToJson(const Sim& sim, uint64_t revision);
// 增量帧：不含静态通道，精灵二进制打包，按 DeltaFlags 降频 meta/dots/log
struct DeltaPacket;
// pkt 非空且非关键帧时输出 tdelta/sdelta 差分，否则输出全量通道
std::string frameToDeltaJson(const Frame& f, const DeltaFlags& flags,
                            const DeltaPacket* pkt = nullptr);
// base64 工具（Web 前端与测试共用同一编码约定）
std::string base64Encode(const uint8_t* data, size_t n);
// 精灵打包：每精灵 9 字节（定点坐标 + 属性 + flip 标志 + id），供增量帧使用
std::string packSprites(const std::vector<Sprite>& sprites);

} // namespace col

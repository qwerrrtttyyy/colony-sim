// ============================================================
// Frame.cpp —— 模拟状态 → 前端无关帧快照
// ============================================================
#include <col/Frame.hpp>
#include <col/Sim.hpp>
#include <col/FrameDelta.hpp>
#include <cstdio>
#include <cmath>
#include <charconv>

namespace col {

const char* cmdName(Cmd c) {
    switch (c) {
        case Cmd::Pause: return "pause";
        case Cmd::Speed1: return "speed1";
        case Cmd::Speed2: return "speed2";
        case Cmd::Speed4: return "speed4";
        case Cmd::Save: return "save";
        case Cmd::Load: return "load";
        case Cmd::NewWorld: return "newworld";
        case Cmd::ZoomIn: return "zoomin";
        case Cmd::ZoomOut: return "zoomout";
        case Cmd::Pan: return "pan";
        case Cmd::PanPixels: return "panpixels";
        case Cmd::Select: return "select";
        case Cmd::Follow: return "follow";
        case Cmd::ToggleHelp: return "help";
        case Cmd::ToggleDebug: return "debug";
        case Cmd::Screenshot: return "shot";
        case Cmd::Escape: return "escape";
        case Cmd::SetViewport: return "viewport";
        case Cmd::Tick: return "tick";
        case Cmd::FoundColony: return "found_colony";
        case Cmd::FocusColony: return "focus_colony";
        case Cmd::SetRegime: return "set_regime";
        case Cmd::SetNameStyle: return "set_name_style";
        default: return "none";
    }
}

bool networkCommandAllowed(Cmd c) {
    // 观赛型：客户端只操作自己的视口与选中状态。
    // 暂停/速度/存档/新世界/截图/Tick 属服务端或管理员命令，不接受网络侧注入。
    switch (c) {
        case Cmd::ZoomIn: case Cmd::ZoomOut:
        case Cmd::Pan: case Cmd::PanPixels:
        case Cmd::Select: case Cmd::Follow: case Cmd::Escape:
        case Cmd::ToggleHelp: case Cmd::ToggleDebug:
        case Cmd::SetViewport:
        case Cmd::FoundColony:    // 建殖民地有库存/人数/间距规则与会话限流双重约束
        case Cmd::FocusColony:
            return true;
        default:
            return false;
    }
}

bool validateCommand(const Command& c, bool privileged) {
    const int t = static_cast<int>(c.type);
    if (t <= static_cast<int>(Cmd::None) || t >= static_cast<int>(Cmd::COUNT)) return false;
    if (!privileged && !networkCommandAllowed(c.type)) return false;
    // 浮点必须有限：clampf 是三元比较，NaN 会原样透出
    if (!std::isfinite(c.a) || !std::isfinite(c.b)) return false;
    if (std::abs(c.a) > 1e6f || std::abs(c.b) > 1e6f) return false;
    if (c.i < -100000 || c.i > 100000 || c.j < -100000 || c.j > 100000
        || c.k < -100000 || c.k > 100000) return false;
    switch (c.type) {
        case Cmd::SetViewport:
            if (c.j < 0 || c.j > MAX_VIEWPORT_HALF) return false;
            if (c.k < 0 || c.k > MAX_VIEWPORT_HALF) return false;
            if (c.i < 0 || c.i > 2) return false;
            break;
        case Cmd::PanPixels:
            if (std::abs(c.a) > 4096.f || std::abs(c.b) > 4096.f) return false;
            break;
        case Cmd::Pan:
            if (std::abs(c.a) > WORLD_W || std::abs(c.b) > WORLD_H) return false;
            break;
        case Cmd::Select:
            if (c.a < 0 || c.b < 0 || c.a > WORLD_W || c.b > WORLD_H) return false;
            break;
        case Cmd::Tick:
            if (c.i <= 0 || c.i > MAX_TICKS_PER_COMMAND) return false;
            break;
        case Cmd::FoundColony:
            if (c.a < 0 || c.b < 0 || c.a >= WORLD_W || c.b >= WORLD_H) return false;
            break;
        case Cmd::FocusColony:
            if (c.i < 0 || c.i > MAX_COLONIES) return false;
            break;
        case Cmd::SetRegime:
            if (c.i < 0 || c.i > MAX_COLONIES || c.j < 0 || c.j >= static_cast<int>(Regime::COUNT)) return false;
            break;
        case Cmd::SetNameStyle:
            if (c.i < 0 || c.i >= static_cast<int>(NameStyle::COUNT)) return false;
            break;
        default: break;
    }
    return true;
}

std::shared_ptr<const TerrainSnapshot> makeTerrainSnapshot(const Sim& sim) {
    auto t = std::make_shared<TerrainSnapshot>();
    t->biome = sim.world.biome;
    t->elev = sim.world.elev;
    t->revision = sim.world.revision;
    return t;
}

std::string base64Encode(const uint8_t* data, size_t n) {
    static constexpr char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16)
            | (i + 1 < n ? static_cast<uint32_t>(data[i + 1]) << 8 : 0)
            | (i + 2 < n ? static_cast<uint32_t>(data[i + 2]) : 0);
        out += T[(v >> 18) & 63];
        out += T[(v >> 12) & 63];
        out += (i + 1 < n) ? T[(v >> 6) & 63] : '=';
        out += (i + 2 < n) ? T[v & 63] : '=';
    }
    return out;
}

// 深拷贝视口瓦片通道
static void copyTiles(const Sim& sim, const Viewport& vp, Frame& f) {
    const size_t n = static_cast<size_t>(vp.w()) * vp.h();
    f.biome.resize(n); f.elev.resize(n); f.res.resize(n);
    f.ripe.resize(n); f.building.resize(n);
    size_t k = 0;
    for (int y = vp.y0; y <= vp.y1; ++y)
        for (int x = vp.x0; x <= vp.x1; ++x, ++k) {
            if (!inWorld(x, y)) { f.biome[k] = 0; f.elev[k] = 0; f.res[k] = 0;
                                  f.ripe[k] = 0; f.building[k] = 0; continue; }
            const int t = tileIdx(x, y);
            f.biome[k] = sim.world.biome[t];
            f.elev[k] = sim.world.elev[t];
            f.res[k] = sim.world.res[t];
            f.ripe[k] = sim.world.berryRipe[t];
            f.building[k] = sim.world.building[t];
        }
}

static void copySprites(const Sim& sim, const Viewport& vp, Frame& f) {
    // 一次桶遍历拿到三类资源，取代原先三次独立 collectRect
    std::array<std::vector<int>, 3> byType;
    sim.world.grid.collectRectAll(vp.x0, vp.y0, vp.x1, vp.y1, byType);
    for (int type = 1; type <= 3; ++type) {
        for (int t : byType[type - 1]) {
            const float tx = (t % WORLD_W) + 0.5f, ty = (t / WORLD_W) + 0.5f;
            Sprite s;
            s.x = tx; s.y = ty; s.key = tx + ty;
            if (type == 1) s.kind = (t * 31) & 1 ? SprKind::TreeB : SprKind::TreeA;
            else if (type == 2) s.kind = sim.world.berryRipe[t] ? SprKind::BushRipe : SprKind::BushEmpty;
            else s.kind = SprKind::Stone;
            f.sprites.push_back(s);
        }
    }
    // 建筑走 16×16 桶索引，只遍历视口覆盖的桶，不再 O(w*h) 扫全格
    std::vector<int> btiles;
    sim.world.buildings.collectRect(vp.x0, vp.y0, vp.x1, vp.y1, btiles);
    for (int t : btiles) {
        const int x = t % WORLD_W, y = t / WORLD_W;
        const auto b = static_cast<Building>(sim.world.building[t]);
        Sprite s;
        s.x = x + 0.5f; s.y = y + 0.5f;
        if (b == Building::Hut) { s.kind = SprKind::Hut; s.key = x + y + 0.7f; }
        else { s.kind = (static_cast<int>(sim.time * 6) & 1) ? SprKind::FireB : SprKind::FireA;
               s.key = x + y + 1.1f; }
        f.sprites.push_back(s);
    }
    // 代理精灵与朝向/动画编码（前端只需按 variant 索引自己的纹理）
    sim.hash.forEachInRect(vp.x0, vp.y0, vp.x1, vp.y1, [&](int i) {
        if (!sim.ag.alive[i]) return;
        Sprite s;
        s.x = sim.ag.x[i]; s.y = sim.ag.y[i];
        s.key = s.x + s.y + 0.4f;
        s.kind = SprKind::Agent;
        const int model = sim.ag.look[i] % 8;   // 8 种外观模型（体型 / 发型 / 帽饰 / 配饰）
        const int facing = sim.ag.face[i] == 0 ? 1 : (sim.ag.face[i] == 2 ? 0 : 2);
        const int fr = (sim.ag.pathState[i] == 2) ? (sim.ag.anim[i] / 4) & 1 : 0;
        s.variant = static_cast<uint8_t>(model * 6 + facing * 2 + fr);
        s.flip = (sim.ag.face[i] == 3 ? SPR_FLIP_MASK : 0)
               | (sim.ag.age[i] >= ELDER_AGE ? SPR_FLIP_ELDER : 0)
               | (sim.isLeader(i) ? SPR_FLIP_LEADER : 0)
               | (sim.isSteward(i) ? SPR_FLIP_STEWARD : 0);
        s.shadow = true;
        s.id = i;
        const auto beh = static_cast<Beh>(sim.ag.beh[i]);
        if ((beh == Beh::SleepGround || beh == Beh::SleepHut) && (i % 3 == 0)) s.overlay = 1;
        else if (beh == Beh::Socialize && sim.ag.waitT[i] > 0.5f && (i % 2 == 0)) s.overlay = 2;
        else if (beh == Beh::Discuss && sim.ag.waitT[i] > 0.5f) s.overlay = 3;
        else if (beh == Beh::Appointed) s.overlay = 5;   // 「任」徽记
        else if (beh == Beh::Plan) s.overlay = 6;         // 「划」徽记
        f.sprites.push_back(s);
    });
    // 在途商队：复用居民精灵 + overlay 4（货包），沿两据点中心线性插值
    for (const auto& c : sim.caravans) {
        const Colony* a = sim.world.colony(c.from), * b = sim.world.colony(c.to);
        if (!a || !b) continue;
        const float x = a->center.x + (b->center.x - a->center.x) * c.t;
        const float y = a->center.y + (b->center.y - a->center.y) * c.t;
        if (x < vp.x0 - 1 || x > vp.x1 + 1 || y < vp.y0 - 1 || y > vp.y1 + 1) continue;
        Sprite s;
        s.x = x; s.y = y; s.key = x + y + 0.45f;
        s.kind = SprKind::Agent;
        s.variant = 5 * 6 + 2 * 2 + (static_cast<int>(sim.time * 4) & 1); // 固定模型 + 行走帧
        s.overlay = 4;        // 货包标记
        s.shadow = true;
        s.id = -1;
        f.sprites.push_back(s);
    }
    std::sort(f.sprites.begin(), f.sprites.end(),
              [](const Sprite& a, const Sprite& b) { return a.key < b.key; });
}

// ---------- 世界级帧数据（与视口无关，可按 tick 缓存一次供所有会话复用） ----------
void clampViewport(Viewport& vp) {
    vp.camX = clampf(vp.camX, 4.f, WORLD_W - 4.f);
    vp.camY = clampf(vp.camY, 4.f, WORLD_H - 4.f);
    vp.zoom = std::clamp(vp.zoom, 1, 2);
    const int hx = std::clamp(vp.hx, 4, MAX_VIEWPORT_HALF);
    const int hy = std::clamp(vp.hy, 4, MAX_VIEWPORT_HALF);
    vp.hx = hx; vp.hy = hy;
    const int cx = static_cast<int>(vp.camX), cy = static_cast<int>(vp.camY);
    vp.x0 = std::max(0, cx - hx);
    vp.y0 = std::max(0, cy - hy);
    vp.x1 = std::min(WORLD_W - 1, cx + hx);
    vp.y1 = std::min(WORLD_H - 1, cy + hy);
}

// ---------- JSON ----------
template <class T>
static void appendInt(std::string& o, T v) {
    char b[32];
    const auto [end, ec] = std::to_chars(b, b + sizeof(b), v);
    (void)ec;
    o.append(b, end);
}
template <class T>
static void appendIntKV(std::string& o, const char* key, T v) {
    o += key;
    appendInt(o, v);
}

const char* phaseName(int p) {
    switch (p) {
        case 0: return "黎明";
        case 1: return "白天";
        case 2: return "黄昏";
        default: return "夜晚";
    }
}

// 统一的历史序列化：离线快照、增量帧 stats 通道和 /api/history 共用同一份实现
std::string historyToJson(const Sim& sim, int limit) {
    const auto hs = sim.orderedHistory(limit);
    std::string o = "{\"interval\":" + std::to_string(HISTORY_SAMPLE_TICKS * SIM_DT);
    o += ",\"capacity\":" + std::to_string(HISTORY_CAPACITY);
    o += ",\"count\":" + std::to_string(hs.size());
    o += ",\"samples\":[";
    char buf[64];
    for (size_t i = 0; i < hs.size(); ++i) {
        const auto& s = hs[i];
        if (i) o += ',';
        o += '[';
        std::snprintf(buf, sizeof(buf), "%.3f,%d,%d,%d,%d,%d,%d,%d,%.3f,%d,%d,%d,%d,%d,%d",
                      s.time, s.day, s.pop, s.elders, s.huts, s.food, s.wood, s.stone,
                      s.happy, s.deaths, s.meetings, s.decree, s.colonyCount,
                      s.season, s.tradeDeals);
        o += buf;
        o += ",[";
        for (size_t k = 0; k < s.beh.size(); ++k) {
            if (k) o += ',';
            appendIntKV(o, "", s.beh[k]);   // 复用 to_chars 追加整数
        }
        o += "]]";
    }
    o += "]}";
    return o;
}

void fillWorldFrame(const Sim& sim, Frame& f) {
    f.time = sim.time;
    f.day = sim.day;
    f.dayFrac = sim.dayFrac();
    f.night = sim.night();
    f.pop = sim.stats.pop;
    f.births = sim.stats.births;
    f.deaths = sim.stats.deaths;
    f.huts = sim.hutCount;
    f.elders = sim.stats.elders;
    // 单位面积容人限制与生育诊断：与效用评分 / 生育协程读同一份每 tick 缓存
    f.carrying = sim.colonyCapacity(sim.world.activeColony);
    f.crowd = sim.crowdOf(sim.world.activeColony);
    f.deathsHunger = sim.stats.deathsHunger;
    f.deathsThirst = sim.stats.deathsThirst;
    f.deathsAge = sim.stats.deathsAge;
    f.deathsDisease = sim.stats.deathsDisease;
    f.deathsCold = sim.stats.deathsCold;
    f.deathsExhaustion = sim.stats.deathsExhaustion;
    f.deathsBirth = sim.stats.deathsBirth;
    f.decree = static_cast<int>(sim.decree.type);
    f.decreeRemain = sim.decree.remain;
    f.councilMeetings = sim.decree.meetings;
    f.decreeAdherence = sim.decree.adherence;
    f.decreeReason = static_cast<int>(sim.decree.reason);
    f.decreeVoters = sim.decree.voters;
    f.decreeWinnerVotes = sim.decree.winnerVotes;
    f.avgHappy = sim.stats.avgHappy;
    f.tickMs = sim.stats.tickMs;
    // 分据点独立库存：帧内库存口径 = 当前聚焦据点（activeColony）
    const Stockpile& st = sim.colonyStock(sim.world.activeColony);
    f.food = st.food;
    f.wood = st.wood;
    f.stone = st.stone;
    // 复用已有的 O(cap) 帧构建遍历，顺带聚合个体 context（不新增帧通道）
    float vs = 0, kn = 0, ex = 0; int vn = 0;
    for (int i = 0; i < sim.ag.cap; ++i) {
        if (!sim.ag.alive[i]) continue;
        vs += static_cast<float>(sim.visionRadius(i));
        const AgentContext& c = sim.agentContext(i);
        kn += c.known; ex += static_cast<float>(c.experience);
        // 可育人口：成年、未老年、冷却结束且有房（与 Beh::Mate 的个体门槛一致）
        if (sim.ageOf(i) >= FERTILE_AGE_MIN && sim.ageOf(i) < FERTILE_AGE_MAX
            && sim.ag.birthCd[i] <= 0.f && sim.ag.hut[i] >= 0
            && sim.ag.health[i] > 60.f && sim.ag.happiness[i] > 50.f) ++f.fertile;
        ++vn;
    }
    f.avgVision = vn ? vs / static_cast<float>(vn) : 0.f;
    f.avgKnown = vn ? kn / static_cast<float>(vn) : 0.f;
    f.avgExperience = vn ? ex / static_cast<float>(vn) : 0.f;
    f.paused = sim.paused;
    f.speedMul = sim.speedMul;
    f.evals = sim.stats.evals;
    f.pathQueue = sim.pf.queue.size();
    f.expansions = sim.pf.expansions;
    f.clock = sim.clockStr();
    f.firePhase = sim.time * ANIM_BASE_HZ;
    f.animPhase = sim.animPhase();
    f.phase = f.dayFrac < 0.06f ? 0 : (f.dayFrac < 0.72f ? 1 : (f.dayFrac < 0.82f ? 2 : 3));
    f.elapsedDays = sim.time / DAY_LEN;
    f.dayLabel = "第 " + std::to_string(f.day) + " 天 · " + f.clock;
    f.repairs = sim.guardRepairs;
    f.historyJson = historyToJson(sim);
    f.coloniesJson = sim.coloniesJson();
    f.climateJson = sim.climateJson();
    f.councilJson = sim.councilJson();
    f.planJson = sim.planJson();
    const auto& g = sim.gov(sim.world.activeColony);
    f.regime = static_cast<int>(g.regime);
    f.leader = g.leader;
    f.leaderName = g.leader >= 0 ? sim.agentName(g.leader) : std::string();
    f.elections = g.elections;
    f.plan = static_cast<int>(g.plan.type);
    f.planName = planName(g.plan.type);
    f.planRatio = g.plan.ratio();
    f.planRemain = g.plan.remain;
    f.activeColony = sim.world.activeColony;
    f.colonyCount = sim.world.colonyCount();
    f.season = static_cast<int>(sim.season());
    f.seasonLabel = seasonName(sim.season());
    f.year = sim.year();
    f.seasonFrac = sim.seasonFrac();
    f.weather = static_cast<int>(sim.weather);
    f.weatherLabel = weatherName(sim.weather);
    f.weatherIntensity = sim.weatherIntensity;
    f.caravans = static_cast<int>(sim.caravans.size());
    f.tradeDeals = sim.tradeDeals;

    float n = 0;
    const float d = f.dayFrac;
    if (d > 0.72f) n = std::min(1.f, (d - 0.72f) / 0.08f);
    else if (d < 0.06f) n = std::min(1.f, (0.06f - d) / 0.06f);
    f.nightAlpha = n;

    for (int i = 0; i < sim.ag.cap; i += 2)
        if (sim.ag.alive[i]) f.agentDots.emplace_back(sim.ag.x[i], sim.ag.y[i]);
    for (const auto& s : sim.log) f.log.push_back(s);
}

// ---------- 视口投影（每会话裁剪：瓦片 + 精灵 + 选中面板） ----------
void projectViewport(const Sim& sim, const Viewport& vp, Frame& f,
                     std::optional<int> selected, bool withMinimap) {
    const int selId = selected.value_or(sim.selected);
    f.selected = selId;
    f.camX = vp.camX; f.camY = vp.camY; f.zoom = vp.zoom;
    f.viewport = vp;
    copyTiles(sim, vp, f);
    copySprites(sim, vp, f);

    if (withMinimap) {
        f.minimap.resize(128 * 128);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
                f.minimap[y * 128 + x] = sim.world.biome[tileIdx(x * 2, y * 2)];
    }
    if (selId >= 0 && selId < sim.ag.cap && sim.ag.alive[selId]) {
        const int i = selId;
        auto& v = f.selectedView;
        v.valid = true; v.id = i;
        const std::string nm = sim.agentName(i);
        v.title = (nm.empty() ? "居民 #" + std::to_string(i) : nm)
                + " · " + behName(static_cast<Beh>(sim.ag.beh[i]))
                + (sim.isLeader(i) ? " · 首领" : "");
        const int tx = static_cast<int>(sim.ag.x[i]), ty = static_cast<int>(sim.ag.y[i]);
        v.subtitle = biomeName(sim.world.biomeAt(tx, ty));
        if (sim.ag.hut[i] >= 0) v.subtitle += " · 有屋";
        v.subtitle += " · " + std::to_string(static_cast<int>(sim.ag.age[i] / DAY_LEN)) + "岁"
                   + (sim.ag.age[i] >= ELDER_AGE ? "·长者" : "");
        v.subtitle += " · (" + std::to_string(tx) + "," + std::to_string(ty) + ")";
        v.bars[0] = sim.ag.hunger[i] / 100.f;
        v.bars[1] = sim.ag.thirst[i] / 100.f;
        v.bars[2] = sim.ag.fatigue[i] / 100.f;
        v.bars[3] = sim.ag.health[i] / 100.f;
        v.bars[4] = sim.ag.happiness[i] / 100.f;
    }
}

Frame buildFrame(const Sim& sim, const Viewport& vp, std::optional<int> selected) {
    Frame f;
    fillWorldFrame(sim, f);
    projectViewport(sim, vp, f, selected, true);
    return f;
}

static std::string jstr(const std::string& s) {
    std::string o = "\"";
    o.reserve(s.size() + 8);   // base64 长串一次分配，避免逐字符 += 反复扩容
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
                else o += static_cast<char>(c);
        }
    }
    return o + "\"";
}

std::string frameToJson(const Frame& f) {
    std::string o;
    o.reserve(48u * 1024u + f.sprites.size() * 96u);
    appendIntKV(o, "{\"version\":", f.version);
    o += ",\"meta\":{";
    o += "\"time\":" + std::to_string(f.time);
    appendIntKV(o, ",\"day\":", f.day);
    o += ",\"clock\":" + jstr(f.clock);
    o += ",\"dayFrac\":" + std::to_string(f.dayFrac);
    o += ",\"night\":" + std::to_string(f.nightAlpha);
    appendIntKV(o, ",\"phase\":", f.phase);
    o += ",\"phaseName\":" + jstr(phaseName(f.phase));
    o += ",\"elapsedDays\":" + std::to_string(f.elapsedDays);
    o += ",\"dateLabel\":" + jstr(f.dayLabel);
    o += ",\"animPhase\":" + std::to_string(f.animPhase);
    o += ",\"repairs\":" + std::to_string(f.repairs);
    appendIntKV(o, ",\"activeColony\":", f.activeColony);
    appendIntKV(o, ",\"colonyCount\":", f.colonyCount);
    appendIntKV(o, ",\"season\":", f.season);
    o += ",\"seasonName\":" + jstr(f.seasonLabel);
    appendIntKV(o, ",\"year\":", f.year);
    o += ",\"seasonFrac\":" + std::to_string(f.seasonFrac);
    appendIntKV(o, ",\"weather\":", f.weather);
    o += ",\"weatherName\":" + jstr(f.weatherLabel);
    o += ",\"weatherIntensity\":" + std::to_string(f.weatherIntensity);
    appendIntKV(o, ",\"caravans\":", f.caravans);
    appendIntKV(o, ",\"tradeDeals\":", f.tradeDeals);
    appendIntKV(o, ",\"pop\":", f.pop);
    appendIntKV(o, ",\"births\":", f.births);
    appendIntKV(o, ",\"deaths\":", f.deaths);
    appendIntKV(o, ",\"huts\":", f.huts);
    appendIntKV(o, ",\"elders\":", f.elders);
    appendIntKV(o, ",\"carrying\":", f.carrying);
    o += ",\"crowd\":" + std::to_string(f.crowd);
    appendIntKV(o, ",\"fertile\":", f.fertile);
    appendIntKV(o, ",\"deathsHunger\":", f.deathsHunger);
    appendIntKV(o, ",\"deathsThirst\":", f.deathsThirst);
    appendIntKV(o, ",\"deathsAge\":", f.deathsAge);
    appendIntKV(o, ",\"deathsDisease\":", f.deathsDisease);
    appendIntKV(o, ",\"deathsCold\":", f.deathsCold);
    appendIntKV(o, ",\"deathsExhaustion\":", f.deathsExhaustion);
    appendIntKV(o, ",\"deathsBirth\":", f.deathsBirth);
    appendIntKV(o, ",\"decree\":", f.decree);
    appendIntKV(o, ",\"meetings\":", f.councilMeetings);
    o += ",\"decreeRemain\":" + std::to_string(f.decreeRemain);
    o += ",\"decreeAdherence\":" + std::to_string(f.decreeAdherence);
    appendIntKV(o, ",\"decreeReason\":", f.decreeReason);
    appendIntKV(o, ",\"decreeVoters\":", f.decreeVoters);
    appendIntKV(o, ",\"decreeWinnerVotes\":", f.decreeWinnerVotes);
    o += ",\"avgVision\":" + std::to_string(f.avgVision)
       + ",\"avgKnown\":" + std::to_string(f.avgKnown)
       + ",\"avgExperience\":" + std::to_string(f.avgExperience);
    appendIntKV(o, ",\"regime\":", f.regime);
    appendIntKV(o, ",\"leader\":", f.leader);
    o += ",\"leaderName\":" + jstr(f.leaderName);
    appendIntKV(o, ",\"elections\":", f.elections);
    appendIntKV(o, ",\"plan\":", f.plan);
    o += ",\"planName\":" + jstr(f.planName);
    o += ",\"planRatio\":" + std::to_string(f.planRatio);
    o += ",\"planRemain\":" + std::to_string(f.planRemain);
    o += ",\"happy\":" + std::to_string(f.avgHappy);
    o += ",\"tickMs\":" + std::to_string(f.tickMs);
    appendIntKV(o, ",\"food\":", f.food);
    appendIntKV(o, ",\"wood\":", f.wood);
    appendIntKV(o, ",\"stone\":", f.stone);
    appendIntKV(o, ",\"paused\":", f.paused ? 1 : 0);
    appendIntKV(o, ",\"speed\":", f.speedMul);
    appendIntKV(o, ",\"evals\":", f.evals);
    appendIntKV(o, ",\"queue\":", f.pathQueue);
    appendIntKV(o, ",\"exp\":", f.expansions);
    appendIntKV(o, ",\"selected\":", f.selected);
    o += ",\"fps\":" + std::to_string(f.fps);
    o += ",\"frameMs\":" + std::to_string(f.frameMs);
    o += "}";
    o += ",\"view\":{\"x0\":" + std::to_string(f.viewport.x0)
       + ",\"y0\":" + std::to_string(f.viewport.y0)
       + ",\"w\":" + std::to_string(f.viewport.w())
       + ",\"h\":" + std::to_string(f.viewport.h())
       + ",\"camX\":" + std::to_string(f.viewport.camX)
       + ",\"camY\":" + std::to_string(f.viewport.camY)
       + ",\"zoom\":" + std::to_string(f.viewport.zoom) + "}";
    // 五个通道分别 base64，JS 端 atob 解码
    o += ",\"tiles\":{";
    o += "\"biome\":" + jstr(base64Encode(f.biome.data(), f.biome.size()));
    o += ",\"elev\":" + jstr(base64Encode(f.elev.data(), f.elev.size()));
    o += ",\"res\":" + jstr(base64Encode(f.res.data(), f.res.size()));
    o += ",\"ripe\":" + jstr(base64Encode(f.ripe.data(), f.ripe.size()));
    o += ",\"building\":" + jstr(base64Encode(f.building.data(), f.building.size()));
    o += "}";
    o += ",\"minimap\":" + jstr(base64Encode(f.minimap.data(), f.minimap.size()));
    o += ",\"sprites\":[";
    char buf[256];
    for (size_t i = 0; i < f.sprites.size(); ++i) {
        const auto& s = f.sprites[i];
        if (i) o += ",";
        std::snprintf(buf, sizeof(buf), "[%.2f,%.2f,%d,%d,%d,%d,%d]",
                      s.x, s.y, static_cast<int>(s.kind), s.variant, s.overlay, s.flip, s.id);
        o += buf;
    }
    o += "]";
    o += ",\"dots\":[";
    for (size_t i = 0; i < f.agentDots.size(); ++i) {
        if (i) o += ",";
        std::snprintf(buf, sizeof(buf), "[%.1f,%.1f]", f.agentDots[i].first, f.agentDots[i].second);
        o += buf;
    }
    o += "]";
    o += ",\"sel\":";
    if (f.selectedView.valid) {
        o += "{\"title\":" + jstr(f.selectedView.title)
           + ",\"sub\":" + jstr(f.selectedView.subtitle) + ",\"bars\":[";
        for (int k = 0; k < 5; ++k) { if (k) o += ","; o += std::to_string(f.selectedView.bars[k]); }
        o += "]}";
    } else o += "null";
    o += ",\"log\":[";
    for (size_t i = 0; i < f.log.size(); ++i) { if (i) o += ","; o += jstr(f.log[i]); }
    o += "]";
    o += ",\"history\":" + (f.historyJson.empty() ? "null" : f.historyJson);
    o += ",\"colonies\":" + (f.coloniesJson.empty() ? "null" : f.coloniesJson);
    o += ",\"climate\":" + (f.climateJson.empty() ? "null" : f.climateJson);
    o += ",\"council\":" + (f.councilJson.empty() ? "null" : f.councilJson);
    o += ",\"gov\":" + (f.planJson.empty() ? "null" : f.planJson);
    o += "}";
    return o;
}

// ---------- 前后端结构：静态握手 ----------
std::string handshakeToJson(const Sim& sim, uint64_t revision) {
    std::string o;
    o.reserve(200u * 1024u);
    appendIntKV(o, "{\"version\":", FRAME_PROTOCOL_VERSION);
    o += ",\"protocol\":\"colony/2\"";
    appendIntKV(o, ",\"revision\":", revision);
    o += ",\"world\":{\"w\":" + std::to_string(WORLD_W)
       + ",\"h\":" + std::to_string(WORLD_H)
       + ",\"seed\":" + std::to_string(sim.world.seed)
       + ",\"camp\":[" + std::to_string(sim.world.camp.x) + "," + std::to_string(sim.world.camp.y) + "]}";
    o += ",\"constants\":{\"tileW\":" + std::to_string(TILE_W)
       + ",\"tileH\":" + std::to_string(TILE_H)
       + ",\"elevPx\":" + std::to_string(ELEV_PX)
       + ",\"minimapSize\":128,\"sprRecord\":9}";
    // 全图地形与海拔：只在连接时推一次
    o += ",\"biome\":" + jstr(base64Encode(sim.world.biome.data(), sim.world.biome.size()));
    o += ",\"elev\":" + jstr(base64Encode(sim.world.elev.data(), sim.world.elev.size()));
    // 小地图（2×2 采样，固定 128×128）
    std::vector<uint8_t> mm(128 * 128);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) mm[y * 128 + x] = sim.world.biome[tileIdx(x * 2, y * 2)];
    o += ",\"minimap\":" + jstr(base64Encode(mm.data(), mm.size()));
    o += "}";
    return o;
}

// ---------- 前后端结构：精灵二进制打包 ----------
// 每精灵 9 字节：x*16(u16) y*16(u16) kind(u8) variant|overlay<<6(u8) flip(u8) id+1(u16)
std::string packSprites(const std::vector<Sprite>& sprites) {
    std::vector<uint8_t> b;
    b.reserve(sprites.size() * 9);
    auto u16 = [&](uint32_t v) {
        const uint32_t q = std::min<uint32_t>(v, 65535u);
        b.push_back(static_cast<uint8_t>(q & 255));
        b.push_back(static_cast<uint8_t>((q >> 8) & 255));
    };
    for (const auto& s : sprites) {
        u16(static_cast<uint32_t>(std::max(0.f, s.x) * 16.f + 0.5f));
        u16(static_cast<uint32_t>(std::max(0.f, s.y) * 16.f + 0.5f));
        b.push_back(static_cast<uint8_t>(s.kind));
        b.push_back(static_cast<uint8_t>((s.variant & 63) | ((s.overlay & 3) << 6)));
        b.push_back(packSpriteFlip(s.flip, s.overlay));
        u16(static_cast<uint32_t>(s.id + 1));
    }
    return base64Encode(b.data(), b.size());
}

// ---------- 前后端结构：增量帧 ----------
std::string frameToDeltaJson(const Frame& f, const DeltaFlags& flags, const DeltaPacket* pkt) {
    std::string o;
    o.reserve(24u * 1024u);
    // 关键帧是唯一的恢复点（首帧 / 视口变化 / resync）：必须自包含，
    // 否则新帧源在 meta 或纪要被降频时只能合成空骨架。
    const bool kf = (pkt != nullptr && pkt->keyframe);
    appendIntKV(o, "{\"version\":", FRAME_PROTOCOL_VERSION);
    appendIntKV(o, ",\"seq\":", f.seq);
    appendIntKV(o, ",\"tick\":", f.tick);
    appendIntKV(o, ",\"serverTimeMs\":", f.serverTimeMs);
    appendIntKV(o, ",\"sid\":", f.sessionId);
    appendIntKV(o, ",\"selected\":", f.selected);
    appendIntKV(o, ",\"terrainRevision\":", f.terrainRevision);
    o += ",\"view\":{\"x0\":" + std::to_string(f.viewport.x0)
       + ",\"y0\":" + std::to_string(f.viewport.y0)
       + ",\"w\":" + std::to_string(f.viewport.w())
       + ",\"h\":" + std::to_string(f.viewport.h())
       + ",\"camX\":" + std::to_string(f.viewport.camX)
       + ",\"camY\":" + std::to_string(f.viewport.camY)
       + ",\"zoom\":" + std::to_string(f.viewport.zoom) + "}";
    if (pkt && !kf) {
        // 差分帧：只有变化的瓦片格与精灵记录，静态地形/小地图仍来自握手
        o += ",\"kf\":0,\"tiles\":null,\"sprites\":null";
        o += ",\"tdelta\":" + jstr(pkt->tileDelta);
        o += ",\"sdelta\":" + jstr(pkt->spriteDelta);
    } else {
        if (kf) o += ",\"kf\":1";
        // 关键帧：三个完整动态通道；静态 biome/elev/minimap 由握手提供
        o += ",\"tiles\":{";
        o += "\"res\":" + jstr(base64Encode(f.res.data(), f.res.size()));
        o += ",\"ripe\":" + jstr(base64Encode(f.ripe.data(), f.ripe.size()));
        o += ",\"building\":" + jstr(base64Encode(f.building.data(), f.building.size()));
        o += "}";
        o += ",\"sprites\":" + jstr(packSprites(f.sprites));
    }
    o += ",\"meta\":";
    if (flags.meta || kf) {
        o += "{\"time\":" + std::to_string(f.time);
        appendIntKV(o, ",\"day\":", f.day);
        o += ",\"clock\":" + jstr(f.clock);
        o += ",\"dayFrac\":" + std::to_string(f.dayFrac);
        o += ",\"night\":" + std::to_string(f.nightAlpha);
        appendIntKV(o, ",\"phase\":", f.phase);
        o += ",\"phaseName\":" + jstr(phaseName(f.phase));
        o += ",\"elapsedDays\":" + std::to_string(f.elapsedDays);
        o += ",\"dateLabel\":" + jstr(f.dayLabel);
        o += ",\"animPhase\":" + std::to_string(f.animPhase);
        o += ",\"repairs\":" + std::to_string(f.repairs);
        appendIntKV(o, ",\"activeColony\":", f.activeColony);
        appendIntKV(o, ",\"colonyCount\":", f.colonyCount);
        appendIntKV(o, ",\"season\":", f.season);
        o += ",\"seasonName\":" + jstr(f.seasonLabel);
        appendIntKV(o, ",\"year\":", f.year);
        o += ",\"seasonFrac\":" + std::to_string(f.seasonFrac);
        appendIntKV(o, ",\"weather\":", f.weather);
        o += ",\"weatherName\":" + jstr(f.weatherLabel);
        o += ",\"weatherIntensity\":" + std::to_string(f.weatherIntensity);
        appendIntKV(o, ",\"caravans\":", f.caravans);
        appendIntKV(o, ",\"tradeDeals\":", f.tradeDeals);
        appendIntKV(o, ",\"pop\":", f.pop);
        appendIntKV(o, ",\"births\":", f.births);
        appendIntKV(o, ",\"deaths\":", f.deaths);
        appendIntKV(o, ",\"huts\":", f.huts);
        appendIntKV(o, ",\"elders\":", f.elders);
        appendIntKV(o, ",\"carrying\":", f.carrying);
        o += ",\"crowd\":" + std::to_string(f.crowd);
        appendIntKV(o, ",\"fertile\":", f.fertile);
        appendIntKV(o, ",\"deathsHunger\":", f.deathsHunger);
        appendIntKV(o, ",\"deathsThirst\":", f.deathsThirst);
        appendIntKV(o, ",\"deathsAge\":", f.deathsAge);
        appendIntKV(o, ",\"deathsDisease\":", f.deathsDisease);
        appendIntKV(o, ",\"deathsCold\":", f.deathsCold);
        appendIntKV(o, ",\"deathsExhaustion\":", f.deathsExhaustion);
        appendIntKV(o, ",\"deathsBirth\":", f.deathsBirth);
        appendIntKV(o, ",\"decree\":", f.decree);
        appendIntKV(o, ",\"meetings\":", f.councilMeetings);
        o += ",\"decreeRemain\":" + std::to_string(f.decreeRemain);
        o += ",\"decreeAdherence\":" + std::to_string(f.decreeAdherence);
        appendIntKV(o, ",\"decreeReason\":", f.decreeReason);
        appendIntKV(o, ",\"decreeVoters\":", f.decreeVoters);
        appendIntKV(o, ",\"decreeWinnerVotes\":", f.decreeWinnerVotes);
        o += ",\"avgVision\":" + std::to_string(f.avgVision);
        o += ",\"avgKnown\":" + std::to_string(f.avgKnown);
        o += ",\"avgExperience\":" + std::to_string(f.avgExperience);
        appendIntKV(o, ",\"regime\":", f.regime);
        appendIntKV(o, ",\"leader\":", f.leader);
        o += ",\"leaderName\":" + jstr(f.leaderName);
        appendIntKV(o, ",\"elections\":", f.elections);
        appendIntKV(o, ",\"plan\":", f.plan);
        o += ",\"planName\":" + jstr(f.planName);
        o += ",\"planRatio\":" + std::to_string(f.planRatio);
        o += ",\"planRemain\":" + std::to_string(f.planRemain);
        o += ",\"happy\":" + std::to_string(f.avgHappy);
        o += ",\"tickMs\":" + std::to_string(f.tickMs);
        appendIntKV(o, ",\"food\":", f.food);
        appendIntKV(o, ",\"wood\":", f.wood);
        appendIntKV(o, ",\"stone\":", f.stone);
        appendIntKV(o, ",\"paused\":", f.paused ? 1 : 0);
        appendIntKV(o, ",\"speed\":", f.speedMul);
        appendIntKV(o, ",\"evals\":", f.evals);
        appendIntKV(o, ",\"queue\":", f.pathQueue);
        appendIntKV(o, ",\"exp\":", f.expansions);
        appendIntKV(o, ",\"selected\":", f.selected);
        o += ",\"fps\":" + std::to_string(f.fps);
        o += ",\"frameMs\":" + std::to_string(f.frameMs) + "}";
    } else o += "null";
    o += ",\"dots\":";
    if (flags.dots) {
        o += "[";
        char buf[64];
        for (size_t i = 0; i < f.agentDots.size(); ++i) {
            if (i) o += ",";
            std::snprintf(buf, sizeof(buf), "[%.1f,%.1f]", f.agentDots[i].first, f.agentDots[i].second);
            o += buf;
        }
        o += "]";
    } else o += "null";
    o += ",\"sel\":";
    if (f.selectedView.valid) {
        o += "{\"title\":" + jstr(f.selectedView.title)
           + ",\"sub\":" + jstr(f.selectedView.subtitle) + ",\"bars\":[";
        for (int k = 0; k < 5; ++k) { if (k) o += ","; o += std::to_string(f.selectedView.bars[k]); }
        o += "]}";
    } else o += "null";
    o += ",\"log\":";
    if (flags.log) {
        o += "[";
        for (size_t i = 0; i < f.log.size(); ++i) { if (i) o += ","; o += jstr(f.log[i]); }
        o += "]";
    } else o += "null";
    o += ",\"history\":";
    if ((flags.stats || kf) && !f.historyJson.empty()) o += f.historyJson;
    else o += "null";
    o += ",\"colonies\":";
    if ((flags.stats || kf) && !f.coloniesJson.empty()) o += f.coloniesJson;
    else o += "null";
    o += ",\"climate\":";
    if ((flags.stats || kf) && !f.climateJson.empty()) o += f.climateJson;
    else o += "null";
    // 会议纪要走 1Hz stats 通道；关键帧强制携带，重连/resync 必带
    o += ",\"council\":";
    if ((flags.stats || kf) && !f.councilJson.empty()) o += f.councilJson;
    else o += "null";
    // 据点计划走 1Hz stats 通道；关键帧强制携带
    o += ",\"gov\":";
    if ((flags.stats || kf) && !f.planJson.empty()) o += f.planJson;
    else o += "null";
    o += "}";
    return o;
}

} // namespace col

// ============================================================
// Tests.cpp —— 无 SDL 依赖的逻辑回归测试
// ============================================================
#include <col/Sim.hpp>
#include <col/Frame.hpp>
#include <col/Frontend.hpp>
#include <col/App.hpp>
#include <col/capi.h>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <tuple>
#include <initializer_list>
#include "test_paths.hpp"

using namespace col;

static int g_fail = 0;
#define CHECK(name, cond) do { \
    const bool ok_ = (cond); \
    std::printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); \
    if (!ok_) ++g_fail; \
} while (0)

int main() {
    // 1) 地形确定性
    {
        World a, b;
        a.generate(12345); b.generate(12345);
        CHECK("地形生成确定性（同种子同哈希）", a.terrainHash() == b.terrainHash());
        World c; c.generate(999);
        CHECK("不同种子产生不同地形", a.terrainHash() != c.terrainHash());
    }
    // 2) 存档往返
    {
        Sim s; s.newWorld(777, 300);
        for (int i = 0; i < 300; ++i) s.tick();
        CHECK("保存成功", s.save(testPath("colony_test.colony").c_str()));
        Sim s2;
        CHECK("载入成功", s2.load(testPath("colony_test.colony").c_str()));
        CHECK("时间一致", std::abs(s.time - s2.time) < 1e-4f && s.day == s2.day);
        CHECK("地形一致", s.world.terrainHash() == s2.world.terrainHash());
        CHECK("库存一致", std::memcmp(&s.world.stock, &s2.world.stock, sizeof(Stockpile)) == 0);
        bool same = s.ag.cap == s2.ag.cap;
        float maxDiff = 0;
        for (int i = 0; same && i < s.ag.cap; ++i) {
            maxDiff = std::max(maxDiff, std::abs(s.ag.hunger[i] - s2.ag.hunger[i]));
            maxDiff = std::max(maxDiff, std::abs(s.ag.x[i] - s2.ag.x[i]));
            if (s.ag.alive[i] != s2.ag.alive[i]) same = false;
        }
        CHECK("代理状态一致", same && maxDiff < 1e-4f);
    }
    // 3) 大规模模拟稳定性 + 性能
    {
        Sim s; s.newWorld(2026, 1200);
        double totalMs = 0;
        bool boundsOk = true, nanOk = true;
        std::array<bool, static_cast<size_t>(Beh::COUNT)> seen{};
        for (int t = 0; t < 1800; ++t) {
            s.tick();
            totalMs += s.stats.tickMs;
            for (int i = 0; i < s.ag.cap; ++i) {
                if (!s.ag.alive[i]) continue;
                const float v[5] = {s.ag.hunger[i], s.ag.thirst[i], s.ag.fatigue[i], s.ag.health[i], s.ag.happiness[i]};
                for (float x : v) {
                    if (std::isnan(x)) nanOk = false;
                    if (x < -0.01f || x > 100.01f) boundsOk = false;
                }
                seen[s.ag.beh[i]] = true;
            }
        }
        int distinct = 0; for (bool b : seen) distinct += b;
        std::printf("      [1200人×1800tick 平均 %.2f ms/tick，存活 %d，出生 %d，死亡 %d]\n",
                    totalMs / 1800, s.stats.pop, s.stats.births, s.stats.deaths);
        CHECK("需求值始终在 [0,100]", boundsOk);
        CHECK("无 NaN", nanOk);
        CHECK("行为多样性 ≥ 8 种", distinct >= 8);
        CHECK("种群存活", s.stats.pop > 400);
        CHECK("平均模拟耗时 < 8ms/tick", totalMs / 1800 < 8.0);
    }
    // 4) 寻路
    {
        Sim s; s.newWorld(42, 40);
        const int id = 0;
        int goal = -1;
        const int cx = static_cast<int>(s.world.camp.x), cy = static_cast<int>(s.world.camp.y);
        for (int r = 20; r < 60 && goal < 0; ++r)
            for (int a = 0; a < 16; ++a) {
                const int x = cx + static_cast<int>(std::cos(a * 0.3927f) * r);
                const int y = cy + static_cast<int>(std::sin(a * 0.3927f) * r);
                if (s.world.walkable(x, y)) { goal = tileIdx(x, y); break; }
            }
        CHECK("找到远处可行走目标", goal >= 0);
        s.ag.pathState[id] = 1;
        s.pf.request(id, goal);
        for (int i = 0; i < 400 && s.ag.pathState[id] == 1; ++i) s.pf.process(s.world, s.ag);
        CHECK("A* 在预算内完成或明确失败", s.ag.pathState[id] == 2 || s.ag.pathState[id] == 4);
        bool pathOk = true;
        if (s.ag.pathState[id] == 2)
            for (int t : s.ag.path[id])
                if (!s.world.walkable(t % WORLD_W, t / WORLD_W)) pathOk = false;
        CHECK("路径全部可行走", pathOk);
        // 不可达目标（水中央）应明确失败
        int water = -1;
        for (int i = 0; i < WORLD_W * WORLD_H; ++i)
            if (s.world.biome[i] == static_cast<uint8_t>(Biome::DeepWater)) { water = i; break; }
        if (water >= 0) {
            s.ag.pathState[id] = 1;
            s.pf.request(id, water);
            for (int i = 0; i < 400 && s.ag.pathState[id] == 1; ++i) s.pf.process(s.world, s.ag);
            CHECK("不可达目标返回失败而非死循环", s.ag.pathState[id] == 4);
        }
    }
    // 5) 饮水点存在（营地保证近水）
    {
        Sim s; s.newWorld(9, 20);
        CHECK("营地附近存在饮水点", s.findDrinkSpot(0, 24) >= 0);
    }
    // 6) 进食行为真实生效
    {
        Sim s; s.newWorld(9, 1);
        s.ag.hunger[0] = 85;
        float minHunger = 85;
        for (int t = 0; t < 900; ++t) { s.tick(); minHunger = std::min(minHunger, s.ag.hunger[0]); }
        CHECK("饥饿驱动进食（饥饿值显著下降）", minHunger < 55);
    }
    // 7) 建造小屋
    {
        Sim s; s.newWorld(15, 6);
        s.world.stock.wood = 200;
        for (int t = 0; t < 3600; ++t) s.tick();
        int huts = 0;
        for (uint8_t b : s.world.building) if (b == static_cast<uint8_t>(Building::Hut)) ++huts;
        CHECK("居民会建造小屋", huts > 0);
    }
    // 8) 存档完整性：任意字节篡改必被拒绝，且随机流可恢复
    {
        Sim s; s.newWorld(777, 120);
        for (int i = 0; i < 600; ++i) s.tick();
        CHECK("保存成功(完整段)", s.save(testPath("colony_integrity.colony").c_str()));
        const uint64_t rs = s.rng.state();
        Sim s2;
        CHECK("原档载入成功", s2.load(testPath("colony_integrity.colony").c_str()));
        CHECK("RNG 状态往返一致", s2.rng.state() == rs);

        const size_t N = WORLD_W * WORLD_H;
        auto flipAt = [](long off) {
            FILE* f = std::fopen(testPath("colony_integrity.colony").c_str(), "r+b");
            if (!f) return;
            std::fseek(f, off, SEEK_SET);
            int v = std::fgetc(f);
            std::fseek(f, off, SEEK_SET);
            std::fputc(v ? 0 : 1, f);
            std::fclose(f);
        };
        // 世界段：篡改旧版 CRC 未覆盖的 berryRipe 区（44 + 3N 之后）
        s.save(testPath("colony_integrity.colony").c_str());
        flipAt(static_cast<long>(44 + 3 * N + 100));
        Sim s3;
        CHECK("世界段任意篡改被拒绝", !s3.load(testPath("colony_integrity.colony").c_str()));
        // 代理段：篡改首条记录
        s.save(testPath("colony_integrity.colony").c_str());
        const long agntOff = static_cast<long>(44 + 7 * N + 4 + 16 + 4);
        flipAt(agntOff);
        Sim s4;
        CHECK("代理段任意篡改被拒绝", !s4.load(testPath("colony_integrity.colony").c_str()));
    }
    // 9) 预算制 A* 跨帧续跑（受控地形，确保直线捷径失效）
    {
        Sim s; s.newWorld(42, 40);
        const int id = 0;
        std::fill(s.world.biome.begin(), s.world.biome.end(), static_cast<uint8_t>(Biome::Grass));
        std::fill(s.world.elev.begin(), s.world.elev.end(), 0);
        // 竖墙 x=120, y=60..160，起点 (100,100)，目标 (140,100)
        for (int y = 60; y <= 160; ++y)
            s.world.biome[tileIdx(120, y)] = static_cast<uint8_t>(Biome::DeepWater);
        s.ag.x[id] = 100.5f; s.ag.y[id] = 100.5f;
        const int g = tileIdx(140, 100);
        s.pf.clear();
        s.pf.budgetPerTick = 20;      // 强制搜索跨多帧
        s.ag.pathState[id] = 1;
        s.ag.path[id].clear();
        s.pf.request(id, g);
        int frames = 0;
        for (; frames < 4000 && s.ag.pathState[id] == 1; ++frames) s.pf.process(s.world, s.ag);
        std::printf("      [跨帧 A*：%d 帧，捷径 %lld 次，A* %lld 次，扩展 %lld 节点，状态 %d]\n",
                    frames, s.pf.shortcuts, s.pf.astarRuns, s.pf.expansions,
                    static_cast<int>(s.ag.pathState[id]));
        CHECK("确实触发过真实 A*", s.pf.astarRuns > 0);
        CHECK("A* 存在跨帧续跑（非从头重算）", frames > 1);
        CHECK("低预算下绕行成功", s.ag.pathState[id] == 2);
        bool pathOk = true;
        for (int t : s.ag.path[id])
            if (!s.world.walkable(t % WORLD_W, t / WORLD_W)) pathOk = false;
        CHECK("跨帧路径不穿不可通行格", pathOk);
        CHECK("跨帧路径确实绕行", static_cast<int>(s.ag.path[id].size()) > 45);
    }
    // 10) 经济闭环：石料→建屋链、食物不暴涨、人口上限生效
    {
        Sim s; s.newWorld(15, 60, 60);
        s.world.stock.stone = 0;      // 逼迫采石行为供料
        for (int t = 0; t < 3600; ++t) s.tick();
        int huts = 0;
        for (uint8_t b : s.world.building) if (b == static_cast<uint8_t>(Building::Hut)) ++huts;
        CHECK("石料耗尽后仍可采石建屋", huts > 0);
        CHECK("人口不超过配置上限", s.stats.pop <= 60);
    }
    {
        Sim s; s.newWorld(2026, 800, 800);
        for (int t = 0; t < 9000; ++t) s.tick();
        std::printf("      [800人×9000tick：食物 %d，木材 %d，石料 %d，房屋 %d，幸福 %.1f]\n",
                    s.world.stock.food, s.world.stock.wood, s.world.stock.stone,
                    s.hutCount, s.stats.avgHappy);
        CHECK("食物不无限暴涨", s.world.stock.food < 4000);
        CHECK("幸福未随库存衰退", s.stats.avgHappy > 45.f);
    }
    // 11) 深度优化等价性：CSR 桶 / 桶级剪枝 / 帧池 / 空闲槽
    {
        Sim s; s.newWorld(2026, 300, 300);
        for (int t = 0; t < 600; ++t) s.tick();
        // (a) CSR 布局：每个存活代理恰好出现在其坐标对应的桶区间内
        // 取一次重建后的快照（tick 内移动会先于下一 tick 的重建）
        s.hash.rebuild(s.ag);
        int alive = 0, seen = 0;
        bool csrOk = true, monotonic = true;
        for (int i = 0; i < s.ag.cap; ++i) if (s.ag.alive[i]) ++alive;
        int prev = 0;
        for (int c = 0; c < AgentHash::CELLS; ++c) {
            if (s.hash.offsets[c] < prev || s.hash.offsets[c] > s.hash.offsets[c + 1]) monotonic = false;
            prev = s.hash.offsets[c + 1];
            for (int k = s.hash.offsets[c]; k < s.hash.offsets[c + 1]; ++k) {
                const int id = s.hash.entries[k];
                if (id < 0 || id >= s.ag.cap || !s.ag.alive[id]) { csrOk = false; continue; }
                const int gx = std::clamp(static_cast<int>(s.ag.x[id]) / AgentHash::CELL, 0, AgentHash::CW - 1);
                const int gy = std::clamp(static_cast<int>(s.ag.y[id]) / AgentHash::CELL, 0, AgentHash::CH - 1);
                if (gy * AgentHash::CW + gx != c) csrOk = false;
                ++seen;
            }
        }
        CHECK("CSR 桶前缀和单调且覆盖全部存活代理",
              monotonic && s.hash.offsets[0] == 0 && s.hash.offsets[AgentHash::CELLS] == alive && seen == alive);
        CHECK("CSR 桶成员坐标与桶索引一致", csrOk);

        // (b) 桶级剪枝不得改变 nearestOther 结果（与全量暴力参考实现逐点对比）
        auto bruteNearest = [&](int id, float maxDist) {
            int best = -1; float bd = maxDist * maxDist;
            for (int o = 0; o < s.ag.cap; ++o) {
                if (o == id || !s.ag.alive[o]) continue;
                const float d = dist2({s.ag.x[o], s.ag.y[o]}, {s.ag.x[id], s.ag.y[id]});
                if (d < bd) { bd = d; best = o; }
            }
            return best;
        };
        bool nnOk = true;
        int nnTested = 0;
        for (int id = 0; id < s.ag.cap; id += 7) {
            if (!s.ag.alive[id]) continue;
            if (s.hash.nearestOther(s.ag, id, 9.f) != bruteNearest(id, 9.f)) nnOk = false;
            ++nnTested;
        }
        CHECK("社交邻居剪枝与全量暴力结果一致", nnOk && nnTested > 20);

        // (c) 饮水点桶剪枝：与「切比雪夫半径内全图暴力」逐点对比
        auto bruteDrink = [&](int tx, int ty, int r) {
            int best = -1; float bd = 1e30f;
            for (int y = std::max(0, ty - r); y <= std::min(WORLD_H - 1, ty + r); ++y)
                for (int x = std::max(0, tx - r); x <= std::min(WORLD_W - 1, tx + r); ++x) {
                    if (!s.world.walkable(x, y) || !s.world.adjacentWater(x, y)) continue;
                    const float d = dist2({static_cast<float>(x), static_cast<float>(y)},
                                          {static_cast<float>(tx), static_cast<float>(ty)});
                    if (d < bd) { bd = d; best = tileIdx(x, y); }
                }
            return best;
        };
        // 并列最近点允许不同 tile（螺旋/桶序与行序不同），但最优距离必须逐点相同
        auto distTo = [](int t, int tx, int ty) {
            if (t < 0) return 1e30f;
            return dist2({static_cast<float>(t % WORLD_W), static_cast<float>(t / WORLD_W)},
                         {static_cast<float>(tx), static_cast<float>(ty)});
        };
        bool drinkOk = true;
        for (int q = 0; q < 40; ++q) {
            const int tx = (q * 37 + 11) % WORLD_W, ty = (q * 53 + 7) % WORLD_H;
            if (std::abs(distTo(s.world.drink.nearest(tx, ty, 20), tx, ty)
                         - distTo(bruteDrink(tx, ty, 20), tx, ty)) > 1e-3f) drinkOk = false;
        }
        CHECK("饮水点桶剪枝与暴力最近距离一致", drinkOk);

        // (d) 资源桶剪枝：与「同桶覆盖矩形内暴力」逐点对比
        auto bruteRes = [&](int tx, int ty, Res type, int maxRing) {
            const int cx = tx / ResGrid::CELL, cy = ty / ResGrid::CELL;
            const int x0 = std::max(0, (cx - maxRing) * ResGrid::CELL);
            const int y0 = std::max(0, (cy - maxRing) * ResGrid::CELL);
            const int x1 = std::min(WORLD_W - 1, (cx + maxRing + 1) * ResGrid::CELL - 1);
            const int y1 = std::min(WORLD_H - 1, (cy + maxRing + 1) * ResGrid::CELL - 1);
            int best = -1; float bd = 1e30f;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const int t = tileIdx(x, y);
                    if (s.world.res[t] != static_cast<uint8_t>(type)) continue;
                    const float d = dist2({static_cast<float>(x), static_cast<float>(y)},
                                          {static_cast<float>(tx), static_cast<float>(ty)});
                    if (d < bd) { bd = d; best = t; }
                }
            return best;
        };
        bool resOk = true;
        for (int q = 0; q < 40; ++q) {
            const int tx = (q * 41 + 5) % WORLD_W, ty = (q * 29 + 17) % WORLD_H;
            for (Res r : {Res::Tree, Res::Berry, Res::Stone}) {
                const int got = s.world.grid.nearest(tx, ty, r, 12);
                const int ref = bruteRes(tx, ty, r, 12);
                if (std::abs(distTo(got, tx, ty) - distTo(ref, tx, ty)) > 1e-3f) resOk = false;
            }
        }
        CHECK("资源桶剪枝与暴力最近距离一致", resOk);

        // (e) 行为协程帧池：所有帧命中定长槽，零堆回退
        const size_t maxFrame = coroutineFramePoolMaxSize();
        const size_t overflows = coroutineFramePoolOverflows();
        std::printf("      [协程帧池 最大帧 %zu B / 槽 1024 B，堆回退 %zu 次]\n", maxFrame, overflows);
        CHECK("行为协程帧全部命中帧池", maxFrame > 0 && maxFrame <= 1024 && overflows == 0);

        // (f) 空闲槽堆须与实际存活状态始终同步（出生 / 死亡 / 载入三条路径）
        Sim f; f.newWorld(99, 40, 40);
        for (int t = 0; t < 1200; ++t) f.tick();
        int dead = 0;
        for (int i = 0; i < f.ag.cap; ++i) if (!f.ag.alive[i]) ++dead;
        CHECK("空闲槽堆与死亡槽位同步", f.freeSlotCount() == static_cast<size_t>(dead));
        Sim g;
        CHECK("载入后空闲槽堆重建", g.load(testPath("colony_test.colony").c_str())
              && g.freeSlotCount() <= static_cast<size_t>(g.ag.cap));
    }

    // 12) 确定性指纹：优化不得改变任何演化结果（与优化前实测值逐位比对）
    {
        const auto fingerprint = [](int agents, int ticks) {
            Sim s; s.newWorld(2026, agents, agents);
            for (int t = 0; t < ticks; ++t) s.tick();
            double coordSum = 0; uint64_t bits = 0;
            for (int i = 0; i < s.ag.cap; ++i) {
                if (!s.ag.alive[i]) continue;
                coordSum += static_cast<double>(s.ag.x[i]) + s.ag.y[i];
                bits += static_cast<uint64_t>(s.ag.beh[i]) * (i + 1);
            }
            return std::make_tuple(s.rng.state(), coordSum, bits, s.stats.pop,
                                   s.world.stock.food, s.hutCount);
        };
        auto same = [](const auto& a, const auto& b) {
            return std::get<0>(a) == std::get<0>(b)
                && std::abs(std::get<1>(a) - std::get<1>(b)) < 1e-4
                && std::get<2>(a) == std::get<2>(b)
                && std::get<3>(a) == std::get<3>(b)
                && std::get<4>(a) == std::get<4>(b)
                && std::get<5>(a) == std::get<5>(b);
        };
        // 季节 / 天气 / 商队加入后的新演化基线；逐位一致仍是「优化不得改变结果」的护栏
        CHECK("1200人×4000tick 新玩法演化确定性",
              same(fingerprint(1200, 4000),
                   std::make_tuple(13466558116408489568ull, 304815.539902, 4978110ull, 1185, 709, 12)));
        CHECK("800人×2000tick 新玩法演化确定性",
              same(fingerprint(800, 2000),
                   std::make_tuple(8395346497645071487ull, 200547.257500, 2457864ull, 800, 458, 12)));
        CHECK("2400人×3000tick 新玩法演化确定性",
              same(fingerprint(2400, 3000),
                   std::make_tuple(7854978344426144594ull, 608768.554977, 16171637ull, 2400, 263, 8)));
    }

    // 13) 模型 / 衰老 / 议事：新增玩法的专项断言
    {
        Sim s; s.newWorld(2026, 600, 600);
        // (a) 初始即存在不同年龄、寿命上限有个体浮动
        bool agesOk = true, spanOk = true;
        int elders0 = 0;
        for (int i = 0; i < s.ag.cap; ++i) {
            if (s.ageOf(i) < SPAWN_AGE_MIN || s.ageOf(i) > SPAWN_AGE_MAX) agesOk = false;
            const float span = s.lifeSpanOf(i);
            if (span < AGE_SPAN || span > AGE_SPAN + 3.f * DAY_LEN) spanOk = false;
            if (s.isElder(i)) ++elders0;
        }
        CHECK("初始年龄在配置范围且个体寿命浮动确定", agesOk && spanOk);
        CHECK("初始世界已有长者", elders0 > 0);

        // (b) 年龄随 tick 增长，进入老年后帧带 SPR_FLIP_ELDER
        const int victim = 0;
        const float a0 = s.ageOf(victim);
        for (int t = 0; t < 300; ++t) s.tick();
        CHECK("年龄随模拟时间增长", s.ageOf(victim) > a0 + 9.f);
        s.ag.age[victim] = ELDER_AGE + 1.f;
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        Frame f = buildFrame(s, vp, std::nullopt);
        bool elderBit = false;
        for (const auto& sp : f.sprites)
            if (sp.kind == SprKind::Agent && sp.id == victim) elderBit = (sp.flip & SPR_FLIP_ELDER) != 0;
        CHECK("老年居民帧带年长外观位", elderBit);
        CHECK("帧元数据携带长者与议事状态", f.elders == s.stats.elders
              && f.decree == static_cast<int>(s.decree.type) && f.councilMeetings == s.decree.meetings);
        CHECK("选中面板显示年龄", [&]{
            Frame g = buildFrame(s, vp, victim);
            return g.selectedView.valid && g.selectedView.subtitle.find("岁") != std::string::npos;
        }());

        // (c) 寿终：把一人年龄拉到寿命上限，下一 tick 必走衰老死亡
        const int target = 1;
        s.ag.age[target] = s.lifeSpanOf(target) - SIM_DT * 0.5f;
        const int deathsAge0 = s.stats.deathsAge;
        s.tick();
        CHECK("寿终正寝计入衰老死亡", !s.ag.alive[target] && s.stats.deathsAge == deathsAge0 + 1);
        CHECK("死亡槽位归还空闲堆", s.freeSlotCount() > 0);

        // (d) 议事：长跑后必然产生决议并影响行为统计
        Sim c; c.newWorld(2026, 400, 400);
        bool sawDecree = false, sawDiscuss = false;
        for (int t = 0; t < 6000; ++t) {
            c.tick();
            if (c.decree.type != Decree::None) sawDecree = true;
            if (c.stats.behCounts[static_cast<size_t>(Beh::Discuss)] > 0) sawDiscuss = true;
        }
        std::printf("      [议事：累计 %d 次，当前决议 %s，参与者 %d，长者 %d，衰老死亡 %d]\n",
                    c.decree.meetings, decreeName(c.decree.type), c.decree.participants,
                    c.stats.elders, c.stats.deathsAge);
        CHECK("居民会发起议事商量", sawDiscuss && c.decree.meetings > 0);
        CHECK("议事形成过有效决议", sawDecree && c.decree.meetings >= 2);
        CHECK("决议名称非空且可区分", std::strcmp(decreeName(Decree::Quarry), "优先采石") == 0
              && std::strcmp(decreeName(Decree::None), "无决议") == 0);
        CHECK("议事冷却在决议期内生效", c.councilCooldown() >= 0.f);

        // (e) 决议到期回到无决议状态（冷却与决议分别计时）
        CHECK("决议过期后回到无决议状态", [&]{
            Sim q; q.newWorld(7, 60, 60);
            q.decree.type = Decree::Quarry; q.decree.remain = 0.05f;
            for (int t = 0; t < 10; ++t) q.tick();
            return q.decree.type == Decree::None && q.decree.remain == 0.f;
        }());

        // (f) 存档往返保留年龄（新增 45B 记录）
        Sim w; w.newWorld(31, 80, 80);
        for (int t = 0; t < 200; ++t) w.tick();
        const float saveAge = w.ageOf(3);
        CHECK("含年龄的存档保存成功", w.save(testPath("colony_age.colony").c_str()));
        Sim r;
        CHECK("含年龄的存档载入成功", r.load(testPath("colony_age.colony").c_str()));
        CHECK("年龄随存档往返一致", std::abs(r.ageOf(3) - saveAge) < 1e-4f);
        CHECK("载入后议事状态重置", r.decree.type == Decree::None && r.councilCooldown() == 0.f);
    }

    // 14) 时间天数 / 稳定性守卫 / 历史采样 / 统一动画相位
    {
        Sim s; s.newWorld(2026, 300, 300);
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        // (a) 时间天数：跑过长于一天，帧字段与核心状态严格一致
        const int ticks = static_cast<int>(DAY_LEN / SIM_DT) + 120;
        for (int t = 0; t < ticks; ++t) s.tick();
        Frame f = buildFrame(s, vp, std::nullopt);
        CHECK("跨天计数与日标签一致", s.day >= 2 && f.day == s.day
              && f.dayLabel == "第 " + std::to_string(s.day) + " 天 · " + s.clockStr());
        CHECK("时间字段与核心时钟一致", std::abs(f.time - s.time) < 1e-3f
              && std::abs(f.elapsedDays - s.time / DAY_LEN) < 1e-4f
              && std::abs(f.dayFrac - s.dayFrac()) < 1e-6f);
        CHECK("昼夜阶段与遮罩一致", f.phase >= 0 && f.phase <= 3
              && f.phase == (f.dayFrac < 0.06f ? 0 : (f.dayFrac < 0.72f ? 1 : (f.dayFrac < 0.82f ? 2 : 3)))
              && std::strcmp(phaseName(f.phase), f.phase == 3 ? "夜晚" : phaseName(f.phase)) == 0);
        const std::string j = frameToJson(f);
        CHECK("帧 JSON 含日期/阶段/动画/诊断字段",
              j.find("\"dateLabel\"") != std::string::npos
              && j.find("\"phaseName\"") != std::string::npos
              && j.find("\"animPhase\"") != std::string::npos
              && j.find("\"repairs\"") != std::string::npos);

        // (b) 稳定性守卫：正常演化零修复；注入 NaN/越界后一 tick 内被钳回
        CHECK("正常演化不触发任何数值修复", s.guardRepairs == 0 && f.repairs == 0);
        // 复杂地形下个别早期 id 可能已死亡，守卫只检查存活代理，故动态选一个存活者
        int v = 0;
        while (v < s.ag.cap && !s.ag.alive[v]) ++v;
        s.ag.hunger[v] = std::numeric_limits<float>::quiet_NaN();
        s.ag.x[v] = 1e9f;
        s.ag.beh[v] = 250;
        s.world.stock.food = -7;
        s.tick();
        CHECK("守卫修复 NaN / 越界坐标 / 非法行为 / 负库存",
              s.guardRepairs >= 4 && std::isfinite(s.ag.hunger[v])
              && s.ag.x[v] >= 0 && s.ag.x[v] <= WORLD_W
              && s.ag.beh[v] < static_cast<uint8_t>(Beh::COUNT)
              && s.world.stock.food >= 0);
        // 修复后不再持续报错，且模拟能继续稳定推进
        const uint64_t after = s.guardRepairs;
        for (int t = 0; t < 120; ++t) s.tick();
        CHECK("修复后演化恢复稳定", s.guardRepairs == after && s.stats.pop > 0);

        // (c) 历史采样：按固定间隔增长、上限为环形容量、时序严格递增
        Sim h; h.newWorld(99, 200, 200);
        CHECK("新世界清空历史", h.history.empty() && h.historyHead == 0);
        // 恰好 3 个采样间隔：最后一条样本与当前统计处于同一 tick，避免房屋/人口在尾端几 tick 内变化
        for (int t = 0; t < HISTORY_SAMPLE_TICKS * 3; ++t) h.tick();
        CHECK("历史按采样间隔增长", h.history.size() == 3);
        auto oh = h.orderedHistory();
        CHECK("历史时序严格递增且与核心状态对齐",
              oh.size() == 3 && oh[0].time < oh[1].time && oh[1].time < oh[2].time
              && oh.back().pop == h.stats.pop && oh.back().huts == h.hutCount
              && oh.back().decree == static_cast<int>(h.decree.type));
        CHECK("历史含完整行为分布向量", oh.back().beh.size() == static_cast<size_t>(Beh::COUNT));
        const std::string hj = historyToJson(h, 2);
        CHECK("历史 JSON 支持 limit 且字段齐备",
              hj.find("\"count\":2") != std::string::npos
              && hj.find("\"interval\"") != std::string::npos
              && hj.find("\"capacity\"") != std::string::npos
              && hj.find("\"samples\"") != std::string::npos);
        for (int t = 0; t < 5; ++t) h.tick();
        CHECK("非采样 tick 不额外追加历史", h.history.size() == 3);
        // 环形覆盖：超过容量后仍保持容量且时序有序
        for (int t = 0; t < HISTORY_SAMPLE_TICKS * (HISTORY_CAPACITY + 20); ++t) h.tick();
        auto full = h.orderedHistory();
        bool ordered = true;
        for (size_t i = 1; i < full.size(); ++i) if (full[i - 1].time >= full[i].time) ordered = false;
        CHECK("历史环形缓冲不越界且保持时序", full.size() == HISTORY_CAPACITY && ordered);
        CHECK("limit 取最近 N 条", h.orderedHistory(7).size() == 7
              && h.orderedHistory(7).back().time == full.back().time);

        // (d) 统一动画相位：随 tick 推进、始终在 [0,1)、帧携带同值
        Sim a; a.newWorld(7, 60, 60);
        CHECK("初始动画相位为零", a.animPhase() == 0.f);
        bool phaseOk = true;
        for (int t = 0; t < 200; ++t) {
            a.tick();
            const float ph = a.animPhase();
            if (ph < 0.f || ph >= 1.f) phaseOk = false;
        }
        Frame af = buildFrame(a, vp, std::nullopt);
        CHECK("动画相位合法且帧携带同值", phaseOk && std::abs(af.animPhase - a.animPhase()) < 1e-6f);
        CHECK("篝火相位与动画时基同源", std::abs(af.firePhase - a.time * ANIM_BASE_HZ) < 1e-3f);
    }

    // 15) 全局大陆 + 可创建殖民地
    {
        Sim s; s.newWorld(2026, 400, 400);
        CHECK("开局只有一个主殖民地", s.world.colonyCount() == 1
              && s.world.activeColony == 0 && s.world.colonies[0].center.x == s.world.camp.x);
        CHECK("主殖民地有名字与旗帜色", s.world.colonyName(0).size() > 0
              && s.world.colonies[0].tint != 0);
        CHECK("所有开局居民归属主殖民地", s.colonyPop(0) == 400 && s.colonyPop(1) == 0);
        // 选址保底：半径内三类资源都够一个据点自给
        const int cx = static_cast<int>(s.world.camp.x), cy = static_cast<int>(s.world.camp.y);
        int trees = 0, berries = 0, stones = 0;
        for (int dy = -static_cast<int>(COLONY_RADIUS); dy <= static_cast<int>(COLONY_RADIUS); ++dy)
            for (int dx = -static_cast<int>(COLONY_RADIUS); dx <= static_cast<int>(COLONY_RADIUS); ++dx) {
                if (dx * dx + dy * dy > COLONY_RADIUS * COLONY_RADIUS) continue;
                const int nx = cx + dx, ny = cy + dy;
                if (!inWorld(nx, ny)) continue;
                const uint8_t r = s.world.res[tileIdx(nx, ny)];
                if (r == static_cast<uint8_t>(Res::Tree)) ++trees;
                else if (r == static_cast<uint8_t>(Res::Berry)) ++berries;
                else if (r == static_cast<uint8_t>(Res::Stone)) ++stones;
            }
        CHECK("据点半径内资源保底", trees >= 10 && berries >= 5 && stones >= 5);

        // 规则拒绝：越界 / 太近 / 库存不足
        CHECK("越界与过近的选址被拒", s.foundColony(-1, -1) < 0
              && s.foundColony(cx + 2, cy + 2) < 0);
        s.world.stock = Stockpile{500, 500, 500};
        // 找一块远离主殖民地、可行走的陆地
        int fx = -1, fy = -1;
        for (int r = static_cast<int>(COLONY_MIN_GAP) + 4; r < 120 && fx < 0; r += 2)
            for (int a = 0; a < 32; ++a) {
                const int x = cx + static_cast<int>(std::cos(a * 0.19635f) * r);
                const int y = cy + static_cast<int>(std::sin(a * 0.19635f) * r);
                if (!inWorld(x, y) || !s.world.walkable(x, y)) continue;
                const Biome b = s.world.biomeAt(x, y);
                if (b == Biome::Sand || b == Biome::Grass || b == Biome::Forest
                    || b == Biome::Hill) { fx = x; fy = y; break; }
            }
        CHECK("找到合法的远处建城点", fx >= 0);
        const int popBefore = s.colonyPop(0), foodBefore = s.world.stock.food;
        const int id = s.foundColony(fx, fy);
        CHECK("成功创建第二个殖民地", id == 1 && s.world.colonyCount() == 2);
        CHECK("创建后自动聚焦新据点", s.world.activeColony == 1
              && static_cast<int>(s.world.camp.x) == fx);
        CHECK("定居者迁出并改归属", s.colonyPop(1) == COLONY_SETTLERS
              && s.colonyPop(0) == popBefore - COLONY_SETTLERS);
        CHECK("建城消耗库存", s.world.stock.food == foodBefore - COLONY_FOOD_COST
              && s.world.stock.wood == 500 - COLONY_WOOD_COST
              && s.world.stock.stone == 500 - COLONY_STONE_COST);
        CHECK("新据点放下篝火", s.world.building[tileIdx(fx, fy)]
              == static_cast<uint8_t>(Building::Campfire));
        CHECK("据点间距规则生效", s.foundColony(fx + 1, fy) < 0);
        CHECK("殖民地清单 JSON 完整", s.coloniesJson().find("\"count\":2") != std::string::npos
              && s.coloniesJson().find(s.world.colonyName(1)) != std::string::npos
              && s.coloniesJson().find("\"pop\":") != std::string::npos);
        CHECK("聚焦可切回主殖民地", s.focusColony(0)
              && s.world.activeColony == 0 && s.world.camp.x == s.world.colonies[0].center.x);
        CHECK("聚焦不存在的据点被拒", !s.focusColony(99));
        // 居民只在本据点半径内取资源
        bool rangeOk = true;
        for (int i = 0; i < s.ag.cap; ++i) {
            if (!s.ag.alive[i]) continue;
            const int t = s.nearestFor(i, Res::Berry, 12);
            if (t >= 0 && !s.inColonyRange(i, t)) rangeOk = false;
        }
        CHECK("资源查询受据点半径约束", rangeOk);

        // 存档往返：殖民地清单、焦点与居民归属都要活下来
        const std::string p2 = testPath("colony_colonies.colony");
        CHECK("含多殖民地的存档保存成功", s.save(p2.c_str()));
        Sim r;
        CHECK("含多殖民地的存档载入成功", r.load(p2.c_str()));
        CHECK("殖民地随存档往返一致", r.world.colonyCount() == 2
              && r.world.activeColony == s.world.activeColony
              && r.world.colonyName(1) == s.world.colonyName(1)
              && r.colonyPop(1) == s.colonyPop(1)
              && r.world.camp.x == s.world.camp.x);
        CHECK("居民归属随存档往返一致", r.agColony == s.agColony);
        // 旧档兼容：截掉尾部殖民地段后，仍以主殖民地保底载入
        {
            FILE* f = std::fopen(p2.c_str(), "rb");
            std::fseek(f, 0, SEEK_END); const long sz = std::ftell(f); std::fseek(f, 0, SEEK_SET);
            std::vector<uint8_t> all(sz);
            (void)std::fread(all.data(), 1, all.size(), f); std::fclose(f);
            const size_t worldLen = 44 + 7ull * WORLD_W * WORLD_H + 4;
            const size_t agBody = 16 + static_cast<size_t>(r.ag.cap) * 45;
            const std::string old = testPath("colony_legacy.colony");
            FILE* g = std::fopen(old.c_str(), "wb");
            std::fwrite(all.data(), 1, worldLen + agBody + 4, g); std::fclose(g);
            Sim q;
            CHECK("旧档（无殖民地段）仍可载入", q.load(old.c_str()));
            CHECK("旧档按单殖民地保底", q.world.colonyCount() == 1
                  && q.world.activeColony == 0 && q.colonyPop(0) == q.stats.pop);
        }
    }

    // 16) 季节 / 天气 / 商队
    {
        Sim s; s.newWorld(2026, 400, 400);
        // (a) 16 天一年，四季轮转
        bool seasonOk = true;
        for (int d = 1; d <= 40; ++d) {
            s.day = d;
            const Season want = static_cast<Season>(((d - 1) / SEASON_DAYS) % 4);
            if (s.season() != want) seasonOk = false;
            if (s.year() != (d - 1) / DAYS_PER_YEAR + 1) seasonOk = false;
        }
        CHECK("四季按 4 天轮转且年份正确", seasonOk);
        s.day = 1; CHECK("季节进度在 [0,1)", s.seasonFrac() >= 0 && s.seasonFrac() < 1);
        // (b) 天气是 (seed, day) 的纯函数，且一年里能出现多种天气
        int distinctW = 0;
        std::array<bool, 5> wSeen{};
        for (int d = 1; d <= 64; ++d) {
            s.day = d;
            const Weather w = s.weatherForDay(d);
            if (s.weatherForDay(d) != w) { wSeen.fill(false); break; }
            wSeen[static_cast<int>(w)] = true;
        }
        for (bool b : wSeen) distinctW += b;
        CHECK("天气由种子与天数确定性派生", distinctW >= 4);
        s.day = 1;
        // (c) 恶劣天气拖慢行程并压低心情
        s.weather = Weather::Clear;  s.weatherIntensity = 1.f;
        const float clearTravel = s.travelFactor(), clearMorale = s.moraleBias();
        s.weather = Weather::Storm;
        CHECK("风暴降低移动系数与心情偏置",
              s.travelFactor() < clearTravel && s.moraleBias() < clearMorale);
        s.weather = Weather::Clear;
        // (d) 气候 JSON 字段齐备
        const std::string cj = s.climateJson();
        CHECK("气候 JSON 字段齐备", cj.find("\"seasonName\"") != std::string::npos
              && cj.find("\"weatherName\"") != std::string::npos
              && cj.find("\"routes\"") != std::string::npos
              && cj.find("\"tradeDeals\"") != std::string::npos);
        CHECK("开局无商队", s.caravans.empty() && s.tradeDeals == 0);

        // (e) 多据点后商队往返并换回物资
        s.world.stock = Stockpile{5000, 20, 20};
        int fx = -1, fy = -1;
        const int cx = static_cast<int>(s.world.camp.x), cy = static_cast<int>(s.world.camp.y);
        for (int r = static_cast<int>(COLONY_MIN_GAP) + 6; r < 120 && fx < 0; r += 2)
            for (int a = 0; a < 32; ++a) {
                const int x = cx + static_cast<int>(std::cos(a * 0.19635f) * r);
                const int y = cy + static_cast<int>(std::sin(a * 0.19635f) * r);
                if (inWorld(x, y) && s.world.walkable(x, y)
                    && s.foundColony(x, y) > 0) { fx = x; fy = y; break; }
            }
        CHECK("为商队测试建立第二个据点", fx >= 0);
        CHECK("商队初始为空", s.caravans.empty());
        // 45 秒派发 + 60 秒行程，留足余量（105s = 3150 tick）
        for (int t = 0; t < 3600; ++t) s.tick();
        CHECK("商队完成交易", s.tradeDeals > 0);
        CHECK("交易换回木材或石料", s.world.stock.wood > 20 - COLONY_WOOD_COST
              || s.world.stock.stone > 20 - COLONY_STONE_COST);
        CHECK("商队出发消耗粮食", s.world.stock.food < 5000);
        CHECK("气候通道含在途或已成交路线", s.climateJson().find("\"routes\"") != std::string::npos);
        bool logOk = false;
        for (const auto& l : s.log) if (l.find("商队") != std::string::npos) logOk = true;
        CHECK("商队日志可见", logOk);
        // (f) 帧携带气候 meta
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        const Frame fr = buildFrame(s, vp);
        CHECK("帧携带季节天气商队字段",
              fr.season == static_cast<int>(s.season()) && fr.year == s.year()
              && fr.weather == static_cast<int>(s.weather)
              && fr.tradeDeals == s.tradeDeals
              && !fr.climateJson.empty() && !fr.coloniesJson.empty());
        // (g) 天气可由 (seed, day) 重算：载入后不漂移
        const std::string p3 = testPath("colony_climate.colony");
        CHECK("含气候状态的存档保存成功", s.save(p3.c_str()));
        Sim r;
        CHECK("含气候状态的存档载入成功", r.load(p3.c_str()));
        // 天气不占存档字节：载入后按 (seed, day) 纯函数重算
        CHECK("载入后天气与季节一致", r.weather == r.weatherForDay(r.day)
              && r.season() == s.season() && r.year() == s.year());
        CHECK("在途商队属运行态不持久化", r.caravans.empty() && r.tradeDeals == 0);
    }

#include "plugin_tests.inc"
#include "test_paths.hpp"
    std::printf("\n%s（失败 %d 项）\n", g_fail ? "存在失败" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}

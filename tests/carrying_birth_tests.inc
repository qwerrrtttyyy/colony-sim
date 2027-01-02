// ============================================================
// 17) 单位面积容人限制 / 新增死因 / Beh::Mate 生育行为
//     由 tests/Tests.cpp 末尾 include，保持主回归文件的结构清晰。
// ============================================================
{
    // (a) 承载量按据点圆形面积 + 本据点房屋加成推导，局部密度可查询
    Sim cap; cap.newWorld(2026, 40, 200);
    cap.tick();
    constexpr float kPi = 3.14159265f;
    const int baseCap = std::max(MIN_COLONY_CAPACITY,
        static_cast<int>(kPi * COLONY_RADIUS * COLONY_RADIUS / COLONY_AREA_PER_PERSON));
    CHECK("承载量按单位面积容人上限推导", cap.colonyCapacity(0) == baseCap && baseCap == 126);
    CHECK("无效据点的承载与拥挤安全", cap.colonyCapacity(-1) == MIN_COLONY_CAPACITY
          && cap.crowdOf(-1) == 0.f && cap.cachedColonyPop(-1) == 0);
    const int cx = static_cast<int>(cap.world.camp.x), cy = static_cast<int>(cap.world.camp.y);
    CHECK("局部密度查询命中空间哈希", cap.localCrowd(cx, cy) >= 1
          && cap.localCrowd(cx, cy) <= 40);
    CHECK("稀疏据点未超载", cap.crowdOf(0) == 0.f
          && cap.cachedColonyPop(0) <= cap.colonyCapacity(0));

    // 房屋提供额外居住面积：让「建屋 — 承载量」形成正反馈
    // 在营地附近扫描可走空地，避免固定坐标恰好落在水域/山脊上
    int given = 0;
    for (int dy = -4; dy <= 4 && given < 5; ++dy) {
        for (int dx = -4; dx <= 4 && given < 5; ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (!cap.world.walkable(x, y) || cap.world.building[y * WORLD_W + x] != 0) continue;
            int owner = -1;
            for (int i = 0; i < cap.ag.cap; ++i)
                if (cap.ag.alive[i] && cap.ag.hut[i] < 0) { owner = i; break; }
            if (owner < 0) break;
            const int tile = y * WORLD_W + x;
            cap.world.setBuilding(tile, Building::Hut, owner);
            cap.ag.hut[owner] = tile; ++cap.hutCount; ++given;
        }
    }
    if (given > 0) {
        cap.tick();
        CHECK("房屋按间提升单位面积承载量",
              cap.colonyCapacity(0) >= baseCap + HUT_CAPACITY_BONUS * given);
    } else CHECK("房屋按间提升单位面积承载量", false);

    // (b) 大人口超载：拥挤度为正、疫病成为新死因、稳定性守卫零触发
    Sim big; big.newWorld(2026, 900, 900);
    for (int t = 0; t < 2600; ++t) big.tick();
    CHECK("超载据点拥挤度为正", big.crowdOf(0) > 0.f
          && big.cachedColonyPop(0) > big.colonyCapacity(0));
    CHECK("拥挤压力钳位在上限内", big.crowdOf(0) <= CROWD_MAX_PRESSURE + 1e-4f);
    // 实况改良后拥挤是慢性压力而非开局屠杀：2600 tick 内不应出现成片死亡
    CHECK("超载不再造成开局疫病屠杀", big.stats.deaths == 0 && big.stats.deathsDisease == 0);
    // 疫病归因仍可触发：把一名无房居民压到濒死、且避开需求/失温/过劳通道，
    // 此时主导健康衰减应来自拥挤疫病，死亡归入 deathsDisease。
    CHECK("拥挤疫病仍是有效死因通道", [&]{
        Sim d; d.newWorld(2026, 900, 900);
        for (int t = 0; t < 30; ++t) d.tick();
        int v = -1;
        for (int i = 0; i < d.ag.cap; ++i)
            if (d.ag.alive[i] && d.ag.hut[i] < 0) { v = i; break; }
        if (v < 0) return false;
        d.ag.health[v] = 0.01f; d.ag.hunger[v] = 70.f; d.ag.thirst[v] = 20.f;
        d.ag.fatigue[v] = 10.f;
        const int before = d.stats.deathsDisease;
        for (int t = 0; t < 60; ++t) d.tick();
        return d.stats.deathsDisease > before;
    }());
    CHECK("人口压力未触发数值修复", big.guardRepairs == 0);
    const int knownDeaths = big.stats.deathsHunger + big.stats.deathsThirst
        + big.stats.deathsAge + big.stats.deathsDisease + big.stats.deathsCold
        + big.stats.deathsExhaustion + big.stats.deathsBirth;
    CHECK("死因统计不超过累计死亡", knownDeaths <= big.stats.deaths);
    // 帧 meta 与全量 JSON 都带上承载量 / 拥挤度 / 死因诊断
    Viewport vp;
    vp.camX = big.world.camp.x; vp.camY = big.world.camp.y; clampViewport(vp);
    const Frame cfr = buildFrame(big, vp);
    CHECK("帧聚合承载量拥挤与死因", cfr.carrying == big.colonyCapacity(0)
          && cfr.crowd == big.crowdOf(0)
          && cfr.deathsDisease == big.stats.deathsDisease);
    const std::string cj = frameToJson(cfr);
    CHECK("全量帧 JSON 含新诊断字段",
          cj.find("\"carrying\":") != std::string::npos
          && cj.find("\"crowd\":") != std::string::npos
          && cj.find("\"fertile\":") != std::string::npos
          && cj.find("\"deathsDisease\":") != std::string::npos);
    DeltaPacket dpkt{}; dpkt.keyframe = true;
    const std::string cdj = frameToDeltaJson(cfr, DeltaFlags{}, &dpkt);
    CHECK("增量帧 JSON 同步新诊断字段",
          cdj.find("\"carrying\":") != std::string::npos
          && cdj.find("\"deathsBirth\":") != std::string::npos);

    // (c) 生育行为：成年 + 有房 + 粮足 + 不拥挤 + 局部密度达标才主动发起
    Sim fam; fam.newWorld(2026, 16, 200);
    fam.colonyStock(0).food = 600;
    // 在营地附近挑可走、无建筑且局部不超密的格点，给每位成年居民配一间屋；
    // 间隔 4 格保证 5x5 窗口内密度达标、且彼此在 9 格伴侣半径内。
    int placed = 0;
    for (int dy = -10; dy <= 10 && placed < 16; dy += 4) {
        for (int dx = -10; dx <= 10 && placed < 16; dx += 4) {
            const int x = cx + dx, y = cy + dy;
            if (!fam.world.walkable(x, y) || fam.world.building[y * WORLD_W + x] != 0) continue;
            if (fam.localCrowd(x, y) >= LOCAL_DENSITY_MAX) continue;
            int i = -1;
            for (int k = 0; k < fam.ag.cap; ++k)
                if (fam.ag.alive[k] && fam.ag.hut[k] < 0) { i = k; break; }
            if (i < 0) break;
            const int tile = y * WORLD_W + x;
            fam.world.setBuilding(tile, Building::Hut, i);
            fam.ag.hut[i] = tile; ++fam.hutCount;
            fam.ag.x[i] = x + 0.5f; fam.ag.y[i] = y + 0.5f;
            fam.ag.age[i] = 3.f * DAY_LEN;
            fam.ag.hunger[i] = 10; fam.ag.thirst[i] = 10; fam.ag.fatigue[i] = 5;
            fam.ag.health[i] = 95; fam.ag.happiness[i] = 85;
            fam.ag.birthCd[i] = 0.f; fam.ag.socialCd[i] = 0.f; fam.ag.evalT[i] = 0.f;
            ++placed;
            fam.hash.rebuild(fam.ag);
        }
    }
    fam.hash.rebuild(fam.ag);
    CHECK("生育测试场景构造完成", placed >= 8);
    bool sawMate = false, capBreached = false;
    for (int t = 0; t < 2400; ++t) {
        fam.tick();
        if (fam.stats.behCounts[static_cast<size_t>(Beh::Mate)] > 0) sawMate = true;
        if (fam.cachedColonyPop(0) > fam.colonyCapacity(0)) capBreached = true;
    }
    CHECK("效用 AI 出现生育行为", sawMate);
    CHECK("生育行为真正诞下婴儿", fam.stats.births > 0);
    bool baby = false;
    for (int i = 0; i < fam.ag.cap; ++i)
        if (fam.ag.alive[i] && fam.ag.age[i] < DAY_LEN * 0.5f) baby = true;
    CHECK("新生儿从 0 岁起算", baby);
    CHECK("生育不突破单位面积承载量", !capBreached);
    CHECK("生育冷却进入代理列", fam.ag.birthCd.size() == static_cast<size_t>(fam.ag.cap));
    CHECK("生育世界无数值修复", fam.guardRepairs == 0);

    // (d) 存档兼容：新增运行态列不进入 AGNT 记录，载入后仍可演化
    const std::string fp = testPath("colony_carrying.colony");
    CHECK("含承载量状态的存档保存成功", fam.save(fp.c_str()));
    Sim re;
    CHECK("含承载量状态的存档载入成功", re.load(fp.c_str()));
    for (int t = 0; t < 60; ++t) re.tick();
    CHECK("载入后承载量缓存重新推导", re.colonyCapacity(0) >= baseCap
          && re.ag.birthCd.size() == static_cast<size_t>(re.ag.cap)
          && re.guardRepairs == 0);

    // (e) 一屋多住护栏：入住人数可超过小屋座数、每屋不超上限、
    //     承载量仍按「小屋座数 × 每屋加成」推导，不被入住人数放大。
    int housed = 0;
    std::map<int, int> load;
    for (int i = 0; i < big.ag.cap; ++i)
        if (big.ag.alive[i] && big.ag.hut[i] >= 0) { ++housed; ++load[big.ag.hut[i]]; }
    CHECK("入住人数可超过小屋座数", housed > big.hutCount);
    bool loadOk = true;
    for (const auto& [site, n] : load) if (n > HUT_RESIDENTS) loadOk = false;
    CHECK("每间小屋住户数不超过上限", loadOk);
    CHECK("承载量按小屋座数而非入住人数推导",
          big.colonyCapacity(0) == baseCap + HUT_CAPACITY_BONUS * big.hutCount);
}

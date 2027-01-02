// ============================================================
// 18) 据点政体 / 首领 / 据点计划 / 个体名称
//     由 tests/Tests.cpp 末尾 include，保持主回归文件的结构清晰。
// ============================================================
{
    // (a) 个体名称生成器：两种风格、确定性、可存档长度、无控制字符
    const std::string cn = makeAgentName(2026, 12345, 7, NameStyle::Chinese);
    const std::string cn2 = makeAgentName(2026, 12345, 7, NameStyle::Chinese);
    const std::string en = makeAgentName(2026, 12345, 7, NameStyle::Western);
    CHECK("名称生成器确定性且双风格可区分",
          cn == cn2 && !cn.empty() && !en.empty() && cn != en
          && cn.size() < AGENT_NAME_LEN && en.size() < AGENT_NAME_LEN);
    CHECK("名称风格与制度名称可读",
          std::strcmp(nameStyleName(NameStyle::Chinese), "中文姓名") == 0
          && std::strcmp(regimeName(Regime::Hereditary), "世袭首领制") == 0
          && std::strcmp(planName(PlanType::Food), "屯粮增产") == 0);

    // (b) 默认小社群：32 人上限，每人有名有姓
    CHECK("默认人口改为几十人", AGENT_CAP_DEFAULT == 32);
    Sim s; s.newWorld(2026, 32);
    CHECK("默认世界按 32 人建立", s.stats.pop == 32 && s.ag.cap == 32);
    int named = 0, distinct = 0;
    std::set<std::string> seenNames;
    for (int i = 0; i < s.ag.cap; ++i) {
        if (!s.ag.alive[i]) continue;
        if (!s.agentName(i).empty()) ++named;
        seenNames.insert(s.agentName(i));
    }
    distinct = static_cast<int>(seenNames.size());
    CHECK("每位居民都有名称且名册有区分度", named == 32 && distinct >= 10);
    CHECK("名称与双亲不消费 rng 基线", s.parentOf(0, 0) == -1 && s.parentOf(0, 1) == -1);

    // (c) 世袭首领制：初代首领、朝代、由两种新行为完成的首期计划
    CHECK("默认制度为世袭首领制", s.gov(0).regime == Regime::Hereditary);
    CHECK("初代首领就任且朝代起算",
          s.gov(0).leader >= 0 && s.isLeader(s.gov(0).leader)
          && s.gov(0).dynasty == 1 && s.gov(0).elections == 0);
    CHECK("开局挂起就任仪式与立项待办",
          s.gov(0).ceremonyFor == s.gov(0).leader && s.gov(0).ceremonyKind == 0
          && s.gov(0).planPending && s.gov(0).plan.type == PlanType::None);
    int ceremonyTicks = 0, sawAppointed = 0, sawPlan = 0;
    while (s.gov(0).plan.type == PlanType::None && ceremonyTicks < 3000) {
        s.tick(); ++ceremonyTicks;
        sawAppointed += s.stats.behCounts[static_cast<size_t>(Beh::Appointed)];
        sawPlan += s.stats.behCounts[static_cast<size_t>(Beh::Plan)];
    }
    CHECK("「被任命」与「计划」行为真实进入行为分布",
          sawAppointed > 0 && sawPlan > 0 && behName(Beh::Appointed) == std::string("被任命")
          && behName(Beh::Plan) == std::string("计划"));
    CHECK("就任仪式与立项行为完成后才产生首期计划",
          s.gov(0).plan.type != PlanType::None && !s.gov(0).planPending
          && s.gov(0).ceremonyFor == -1);
    bool sawCeremonyRecord = false;
    for (const auto& r : s.gov(0).history)
        if (r.kind == 7 || r.kind == 4) sawCeremonyRecord = true;
    CHECK("就任仪式与立项写入政体纪要", sawCeremonyRecord);
    const auto& p0 = s.gov(0).plan;
    CHECK("据点计划目标明确且任期有效",
          p0.type != PlanType::None && p0.target > p0.baseline
          && p0.remain > 0.f && p0.duration > 0.f && p0.proposer == s.gov(0).leader);
    const std::string pj = s.planJson();
    CHECK("计划 JSON 可展示（制度/首领/目标/纪要齐备）",
          pj.find("\"regimeName\"") != std::string::npos
          && pj.find("\"leaderName\"") != std::string::npos
          && pj.find("\"target\"") != std::string::npos
          && pj.find("\"records\"") != std::string::npos
          && pj.find("\"ratio\"") != std::string::npos);
    CHECK("检视卡用姓名而非编号", [&]{
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        Frame f = buildFrame(s, vp, s.gov(0).leader);
        return f.selectedView.valid
            && f.selectedView.title.find(s.agentName(s.gov(0).leader)) != std::string::npos
            && f.selectedView.title.find("首领") != std::string::npos;
    }());
    CHECK("帧与增量帧携带政体通道", [&]{
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        Frame f = buildFrame(s, vp);
        DeltaPacket pkt{}; pkt.keyframe = true;
        const std::string full = frameToJson(f);
        const std::string delta = frameToDeltaJson(f, DeltaFlags{}, &pkt);
        return full.find("\"gov\":") != std::string::npos
            && full.find("\"leaderName\":") != std::string::npos
            && delta.find("\"gov\":") != std::string::npos
            && delta.find("\"planName\":") != std::string::npos;
    }());
    CHECK("首领精灵带王冠标记位", [&]{
        Viewport vp; vp.camX = s.world.camp.x; vp.camY = s.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        Frame f = buildFrame(s, vp);
        for (const auto& sp : f.sprites)
            if (sp.kind == SprKind::Agent && sp.id == s.gov(0).leader)
                return (sp.flip & SPR_FLIP_LEADER) != 0;
        return false;
    }());

    // (d) 计划推进：进度与任期变化，任期结束后有新计划与纪要
    const float remain0 = s.gov(0).plan.remain;
    for (int t = 0; t < 600; ++t) s.tick();
    CHECK("计划任期随模拟推进递减", s.gov(0).plan.remain < remain0);
    for (int t = 0; t < 12000; ++t) s.tick();
    CHECK("计划达成/到期会归档并重新立项",
          s.gov(0).plansDone + s.gov(0).plansFailed >= 1
          && s.gov(0).plan.type != PlanType::None
          && s.gov(0).history.size() > 1);
    CHECK("政体纪要环形容量受控", s.gov(0).history.size() <= GOV_HISTORY_CAPACITY);
    CHECK("数值守卫零触发", s.guardRepairs == 0);

    // (e) 世袭继位：首领寿终后朝廷延续、纪要可查
    Sim h; h.newWorld(2026, 32);
    const int oldLeader = h.gov(0).leader;
    const int oldDynasty = h.gov(0).dynasty;
    h.ag.age[oldLeader] = h.lifeSpanOf(oldLeader) - SIM_DT * 0.5f;
    h.tick();
    CHECK("首领寿终触发世袭继位",
          !h.ag.alive[oldLeader] && h.gov(0).dynasty == oldDynasty + 1
          && h.gov(0).successions >= 1
          && (h.gov(0).leader != oldLeader || h.gov(0).leader == -1));
    bool sawSuccession = false;
    for (const auto& r : h.gov(0).history) if (r.kind == 1 && r.detail == oldDynasty + 1) sawSuccession = true;
    CHECK("继位写入政体纪要", sawSuccession);

    // (f) 据点选举：制度可切换，选举有票型、有纪要、周期性改选
    CHECK("制度切换写入命令校验",
          validateCommand(Command{Cmd::SetRegime, 0.f, 0.f, 0, 1, 0}, true)
          && !validateCommand(Command{Cmd::SetRegime, 0.f, 0.f, 0, 9, 0}, true)
          && validateCommand(Command{Cmd::SetNameStyle, 0.f, 0.f, 1, 0, 0}, true));
    CHECK("切换到据点选举制成功", h.setRegime(0, Regime::Elective));
    CHECK("选举产生首领且票型合法",
          h.gov(0).regime == Regime::Elective && h.gov(0).elections >= 1
          && h.gov(0).leader >= 0);
    bool sawElection = false;
    for (const auto& r : h.gov(0).history)
        if (r.kind == 0 && r.votes > 0 && r.winnerVotes > 0 && r.winnerVotes <= r.votes) sawElection = true;
    CHECK("选举票型写入政体纪要", sawElection);
    const int e0 = h.gov(0).elections;
    for (int t = 0; t < static_cast<int>(ELECTION_INTERVAL / SIM_DT) + 300; ++t) h.tick();
    CHECK("选举制周期性改选", h.gov(0).elections > e0);
    CHECK("切换回世袭制成功", h.setRegime(0, Regime::Hereditary)
          && h.gov(0).regime == Regime::Hereditary);

    // (g) 名册风格切换 + 存档往返（AGID 段：名称与双亲连续）
    h.setNameStyle(NameStyle::Western);
    CHECK("名册风格可切换且立即生效",
          h.nameStyle() == NameStyle::Western
          && h.agentName(0).find('#') != std::string::npos);
    const std::string before = h.agentName(0);
    const std::string fp = testPath("colony_plan.colony");
    CHECK("含身份段的存档保存成功", h.save(fp.c_str()));
    Sim r;
    CHECK("含身份段的存档载入成功", r.load(fp.c_str()));
    CHECK("名称与名册风格随存档往返",
          r.agentName(0) == before && r.nameStyle() == NameStyle::Western);
    CHECK("载入后重建首领并挂起立项仪式",
          r.gov(0).leader >= 0 && r.gov(0).planPending
          && r.gov(0).ceremonyFor == r.gov(0).leader
          && r.gov(0).history.size() <= GOV_HISTORY_CAPACITY);
    for (int t = 0; t < 1200 && r.gov(0).plan.type == PlanType::None; ++t) r.tick();
    CHECK("载入后由行为重新完成立项", r.gov(0).plan.type != PlanType::None);
    for (int t = 0; t < 120; ++t) r.tick();
    CHECK("载入后政体演化稳定", r.guardRepairs == 0 && r.stats.pop > 0);
}

// ============================================================
// 19) 两种政体仪式行为：被任命（就任 / 执事）与首领立项
// ============================================================
{
    // (a) 行为枚举进入全部对外通道：名称、行为分布、纪要名、效用评分数组
    CHECK("行为枚举扩到 17 种且新增两项在末尾",
          static_cast<int>(Beh::COUNT) == 17
          && static_cast<int>(Beh::Appointed) == 15
          && static_cast<int>(Beh::Plan) == 16);
    CHECK("新行为中文名可展示",
          std::strcmp(behName(Beh::Appointed), "被任命") == 0
          && std::strcmp(behName(Beh::Plan), "计划") == 0);

    // (b) 精灵协议：overlay 4..7 与首领/执事标记位在关键帧与增量帧都无损往返
    {
        auto checkPack = [](uint8_t overlay, uint8_t flip, int expectOverlay, uint8_t expectFlip) {
            Sprite s;
            s.kind = SprKind::Agent; s.variant = 47; s.overlay = overlay;
            s.flip = flip; s.id = 7; s.x = 12.5f; s.y = 34.5f;
            Frame f; f.sprites = {s};
            f.viewport.x0 = 0; f.viewport.y0 = 0; f.viewport.x1 = 47; f.viewport.y1 = 47;
            // 关键帧 9B 打包（packSprites 走 frameToDeltaJson 的 kf 路径）
            DeltaPacket kf{}; kf.keyframe = true;
            const std::string kfj = frameToDeltaJson(f, DeltaFlags{}, &kf);
            // 增量帧 12B 完整属性记录：先空帧建立会话状态，再让这颗精灵作为新增项发出
            DeltaFrameState st;
            Frame init = f; init.sprites.clear();
            computeDelta(init, st);
            const DeltaPacket p = computeDelta(f, st);
            const auto v = decodeSpriteDelta(p.spriteDelta);
            return kfj.find("\"kf\":1") != std::string::npos
                && !p.keyframe && v.size() == 1 && v[0].sprite.overlay == expectOverlay
                && v[0].sprite.flip == expectFlip
                && (v[0].sprite.flip & SPR_FLIP_OVERLAY_HI) == 0;
        };
        CHECK("仪式徽记与首领位经增量帧无损往返",
              checkPack(5, SPR_FLIP_LEADER | SPR_FLIP_ELDER, 5, SPR_FLIP_LEADER | SPR_FLIP_ELDER)
              && checkPack(6, SPR_FLIP_STEWARD, 6, SPR_FLIP_STEWARD)
              && checkPack(4, SPR_FLIP_MASK, 4, SPR_FLIP_MASK));   // 顺带修好商队货包
        // 关键帧 9B 路径单独验：flip 字节必须含 overlay 高位且不带传输标志
        Sprite s; s.kind = SprKind::Agent; s.overlay = 5; s.flip = SPR_FLIP_LEADER; s.id = 3;
        const std::string packed = packSprites({s});
        (void)packed;
        CHECK("关键帧打包保留首领/执事位", packSpriteFlip(SPR_FLIP_LEADER | SPR_FLIP_STEWARD, 5)
              == (SPR_FLIP_LEADER | SPR_FLIP_STEWARD | SPR_FLIP_OVERLAY_HI));
        CHECK("传输标志不泄漏进帧 flip", unpackSpriteFlip(SPR_FLIP_LEADER | SPR_FLIP_OVERLAY_HI)
              == SPR_FLIP_LEADER);
        CHECK("overlay 高位可还原", unpackSpriteOverlay(0xC0, SPR_FLIP_OVERLAY_HI) == 7);
    }

    // (c) 首领任命执事：周期到点挂待办，由「被任命」行为完成后提交状态
    Sim a; a.newWorld(2026, 32);
    CHECK("任命周期常量与制度一致", APPOINT_INTERVAL > ELECTION_INTERVAL
          && CEREMONY_TICKS > 0 && STEWARD_PLAN_MUL > 1.f);
    int sawAppointed = 0, sawPlan = 0;
    bool sawAppointRec = false, sawCrownRec = false, sawPlanRec = false;
    auto scanRecords = [&]() {
        for (const auto& r : a.gov(0).history) {
            if (r.kind == 6) sawAppointRec = true;
            if (r.kind == 7) sawCrownRec = true;
            if (r.kind == 4) sawPlanRec = true;
        }
    };
    const int budget = static_cast<int>(APPOINT_INTERVAL / SIM_DT) + 1500;
    for (int t = 0; t < budget; ++t) {
        a.tick();
        sawAppointed += a.stats.behCounts[static_cast<size_t>(Beh::Appointed)];
        sawPlan += a.stats.behCounts[static_cast<size_t>(Beh::Plan)];
        scanRecords();   // 环形缓冲会被后续立项挤出，边跑边记
        if (a.gov(0).appointments > 0 && a.gov(0).steward >= 0) break;
    }
    CHECK("就任与立项两种行为都发生过", sawAppointed > 0 && sawPlan > 0);
    CHECK("周期到点由首领任命执事",
          a.gov(0).appointments >= 1 && a.gov(0).steward >= 0
          && a.gov(0).steward != a.gov(0).leader && a.isSteward(a.gov(0).steward)
          && a.gov(0).ceremonyFor == -1);
    CHECK("任命执事 / 就任仪式 / 立项三类纪要齐备",
          sawAppointRec && sawCrownRec && sawPlanRec);
    CHECK("任命与执事写进 /api/plan 数据", [&]{
        const std::string j = a.planJson();
        return j.find("\"appointments\"") != std::string::npos
            && j.find("\"stewardName\"") != std::string::npos
            && j.find("\"ceremonyFor\"") != std::string::npos
            && j.find("\"planPending\"") != std::string::npos;
    }());
    CHECK("执事精灵带专属标记位", [&]{
        Viewport vp; vp.camX = a.world.camp.x; vp.camY = a.world.camp.y;
        vp.zoom = 2; vp.hx = 24; vp.hy = 24; clampViewport(vp);
        Frame f = buildFrame(a, vp);
        for (const auto& sp : f.sprites)
            if (sp.kind == SprKind::Agent && sp.id == a.gov(0).steward)
                return (sp.flip & SPR_FLIP_STEWARD) != 0;
        return false;
    }());
    CHECK("政体仪式长程无数值修复", a.guardRepairs == 0 && a.stats.pop > 0);

    // (d) 仪式不越过需求门槛：濒死独居首领先吃饭，不会被高优先级来回抢
    Sim u; u.newWorld(9, 1);
    u.ag.hunger[0] = 85.f;
    float minHunger = 85.f;
    for (int t = 0; t < 600; ++t) { u.tick(); minHunger = std::min(minHunger, u.ag.hunger[0]); }
    CHECK("濒死者优先生存再办仪式", minHunger < 55.f);
    for (int t = 0; t < 1200; ++t) u.tick();
    CHECK("生存需求回落后仪式最终完成",
          u.gov(0).ceremonyFor == -1 && !u.gov(0).planPending
          && u.gov(0).plan.type != PlanType::None);
}

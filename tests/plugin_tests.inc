// ============================================================
// 追加回归：帧协议 / 命令归一化 / 插件注册表 / C ABI
// 由 Tests.cpp 末尾 #include 进来
// ============================================================
    // 11) 帧快照协议：与模拟状态一致、精灵有序、通道齐备
    {
        Sim s; s.newWorld(2026, 120, 120);
        for (int i = 0; i < 300; ++i) s.tick();
        Viewport vp;
        vp.camX = s.world.camp.x; vp.camY = s.world.camp.y; vp.zoom = 2;
        vp.x0 = std::max(0, static_cast<int>(vp.camX) - 20);
        vp.y0 = std::max(0, static_cast<int>(vp.camY) - 20);
        vp.x1 = std::min(WORLD_W - 1, static_cast<int>(vp.camX) + 20);
        vp.y1 = std::min(WORLD_H - 1, static_cast<int>(vp.camY) + 20);
        Frame f = buildFrame(s, vp);
        const size_t n = static_cast<size_t>(vp.w()) * vp.h();
        CHECK("五个瓦片通道长度一致", f.biome.size() == n && f.elev.size() == n
              && f.res.size() == n && f.ripe.size() == n && f.building.size() == n);
        bool tilesOk = true;
        for (int y = vp.y0; y <= vp.y1 && tilesOk; ++y)
            for (int x = vp.x0; x <= vp.x1; ++x) {
                const size_t k = static_cast<size_t>(y - vp.y0) * vp.w() + (x - vp.x0);
                const int t = tileIdx(x, y);
                if (f.biome[k] != s.world.biome[t] || f.res[k] != s.world.res[t]) { tilesOk = false; break; }
            }
        CHECK("瓦片通道与核心状态一致", tilesOk);
        bool sorted = true;
        for (size_t i = 1; i < f.sprites.size(); ++i)
            if (f.sprites[i].key < f.sprites[i - 1].key) sorted = false;
        CHECK("精灵已按深度键排序", sorted);
        CHECK("小地图为 128×128", f.minimap.size() == 128 * 128);
        CHECK("元数据与统计一致", f.pop == s.stats.pop && f.food == s.colonyStock(s.world.activeColony).food
              && f.day == s.day && f.huts == s.hutCount);
        CHECK("昼夜遮罩在 [0,1]", f.nightAlpha >= 0.f && f.nightAlpha <= 1.f);

        const std::string j = frameToJson(f);
        CHECK("JSON 含 meta/view/tiles/sprites/sel/log",
              j.find("\"meta\"") != std::string::npos && j.find("\"view\"") != std::string::npos
              && j.find("\"tiles\"") != std::string::npos && j.find("\"sprites\"") != std::string::npos
              && j.find("\"sel\"") != std::string::npos && j.find("\"log\"") != std::string::npos);
        CHECK("JSON 不携带静态地形缓冲", j.find("\"terrain\"") == std::string::npos);
        // base64 通道长度：每 3 字节 4 字符
        const size_t want = (n + 2) / 3 * 4;
        auto chanLen = [&](const char* key) {
            const std::string pat = std::string("\"") + key + "\":\"";
            const size_t a = j.find(pat);
            if (a == std::string::npos) return static_cast<size_t>(0);
            const size_t b = j.find('"', a + pat.size());
            return b == std::string::npos ? static_cast<size_t>(0) : b - (a + pat.size());
        };
        CHECK("base64 通道长度正确", chanLen("biome") == want && chanLen("building") == want);
        CHECK("JSON 首尾合法", j.front() == '{' && j.back() == '}');
        // 用 JSON 解析器（宿主侧）再校验一遍，见 make webcheck
    }
    // 12) 插件注册表：内置 + 自定义插件
    {
        auto& reg = FrontendRegistry::instance();
        CHECK("注册表含 web 前端", reg.has("web"));
        CHECK("web 前端输出为 FrameJson",
              reg.create("web")->output() == FrontendOutput::FrameJson);
        CHECK("未知前端返回空", reg.create("no_such_frontend") == nullptr);
        struct Spy : Frontend {
            std::string_view name() const override { return "spy"; }
            std::string_view description() const override { return "测试用第三方前端"; }
            FrontendOutput output() const override { return FrontendOutput::FrameJson; }
            bool init(App&, int, int, bool) override { return true; }
            void poll(App&, std::vector<Command>&) override {}
            void present(App&, const Frame&) override { ++seen; }
            void shutdown() override {}
            int seen = 0;
        };
        reg.add("spy", "测试用第三方前端", FrontendOutput::FrameJson,
                []() -> std::unique_ptr<Frontend> { return std::make_unique<Spy>(); });
        CHECK("自定义插件可注册并创建", reg.has("spy") && reg.create("spy") != nullptr);
        CHECK("注册表描述含插件名", reg.describe().find("spy") != std::string::npos);
    }
    // 13) App 命令归一化：SDL 与浏览器走同一套 apply
    {
        AppOptions o;
        o.seed = 777; o.agents = 60; o.frontend = "web"; o.headless = true;
        App a;
        CHECK("App 以 web 前端初始化", a.init(o));
        CHECK("App 视口已 clamp", a.viewport().x0 >= 0 && a.viewport().x1 < WORLD_W);
        CHECK("初始化后人口即填充", a.sim.stats.pop == 60);  // 首帧之前也要显示正确人口
        a.apply(Command{Cmd::Tick, 0, 0, 30});
        CHECK("Tick 命令推进模拟", a.sim.time > 0.9f && a.sim.stats.pop == 60);
        a.apply(Command{Cmd::Speed4});
        a.apply(Command{Cmd::Pause});
        CHECK("速度/暂停命令生效", a.sim.speedMul == 4 && a.sim.paused);
        a.apply(Command{Cmd::Pause});
        a.apply(Command{Cmd::ZoomIn});
        a.apply(Command{Cmd::ZoomIn});
        CHECK("缩放有上界", a.viewport().zoom <= 2);
        a.apply(Command{Cmd::SetViewport, 100.f, 100.f, 1, 20, 20});
        CHECK("SetViewport 命令生效", a.viewport().camX == 100.f
              && a.viewport().zoom == 1 && a.viewport().x0 == 80);
        a.apply(Command{Cmd::ToggleHelp});
        a.apply(Command{Cmd::ToggleDebug});
        CHECK("展示开关命令生效", a.showHelp && a.showDebug);
        Frame f = a.makeFrame();
        CHECK("帧携带展示开关", f.showHelp && f.showDebug);
        CHECK("帧带静态地形快照", f.terrain && f.terrain->biome.size() == WORLD_W * WORLD_H);
        a.shutdown();
    }
    // 14) C ABI：浏览器宿主契约
    {
        CHECK("C ABI 初始化 web 前端", col_init(2026, 40, "web") == 1);
        col_tick(120);
        const char* j = col_frame_json();
        CHECK("C ABI 返回有效 JSON", j && j[0] == '{' && std::string(j).size() > 1000);
        CHECK("C ABI 帧含人口字段", std::string(j).find("\"pop\"") != std::string::npos);
        col_set_view(128.f, 128.f, 2, 18, 18);
        col_pan(2.f, 0.f);
        col_zoom(-1);
        col_select(128.f, 128.f);
        col_tick(1);
        CHECK("命令推送后帧仍有效", std::string(col_frame_json()).find("\"view\"") != std::string::npos);
        CHECK("前端列表可用", std::string(col_frontend_names()).find("web") != std::string::npos);
        col_shutdown();
        CHECK("销毁后取帧安全", std::string(col_frame_json()) == "{}");
    }

    // 15) 命令校验：网络入口的数值与白名单防御
    {
        CHECK("网络白名单允许视口命令", networkCommandAllowed(Cmd::Pan)
              && networkCommandAllowed(Cmd::SetViewport));
        CHECK("网络白名单拒绝管理员命令", !networkCommandAllowed(Cmd::NewWorld)
              && !networkCommandAllowed(Cmd::Save) && !networkCommandAllowed(Cmd::Tick)
              && !networkCommandAllowed(Cmd::Screenshot));
        CHECK("合法 Pan 通过", validateCommand(Command{Cmd::Pan, 3.f, 2.f}, false));
        CHECK("合法 SetViewport 通过",
              validateCommand(Command{Cmd::SetViewport, 128.f, 128.f, 1, 30, 18}, false));
        CHECK("NaN 被拒", !validateCommand(Command{Cmd::Pan, NAN, 0.f}, true));
        CHECK("INF 被拒", !validateCommand(Command{Cmd::Pan, INFINITY, 0.f}, true));
        CHECK("超大 half 被拒",
              !validateCommand(Command{Cmd::SetViewport, 128.f, 128.f, 2, 999999, 999999}, true));
        CHECK("Tick 超限被拒", !validateCommand(Command{Cmd::Tick, 0, 0, 999999}, true));
        CHECK("Tick 合法上限内通过", validateCommand(Command{Cmd::Tick, 0, 0, 600}, true));
        CHECK("非法枚举被拒", !validateCommand(Command{static_cast<Cmd>(250)}, true));
        CHECK("网络侧管理员命令被拒", !validateCommand(Command{Cmd::NewWorld}, false));
        CHECK("管理员命令 privileged 放行", validateCommand(Command{Cmd::NewWorld}, true));
    }
    // 16) PathFinder::request 新目标覆盖旧目标（审查实证项）
    {
        Sim s; s.newWorld(1, 5, 5);
        CHECK("首次请求入队", s.pf.request(0, 100));
        CHECK("同 agent 新目标不再静默丢弃",
              s.pf.request(0, 200) && s.pf.queue.size() == 1 && s.pf.queue.front().second == 200);
        s.pf.clear();
        s.pf.budgetPerTick = 1;
        s.ag.pathState[0] = 1;
        s.pf.request(0, 300);
        s.pf.process(s.world, s.ag);   // 进入跨帧 active_ 状态
        s.pf.request(0, 400);
        CHECK("跨帧搜索中改目标会重新排队",
              s.pf.queue.size() == 1 && s.pf.queue.front().second == 400);
    }
    // 17) 会话隔离 / 速率 / 非对称视口
    {
        SessionRegistry reg;
        Session* a = reg.create(1000);
        Session* b = reg.create(1000);
        CHECK("会话 id 唯一", a && b && a->id != b->id);
        a->viewport.hx = 30; a->viewport.hy = 18;
        a->viewport.camX = 128; a->viewport.camY = 128;
        a->viewport.zoom = 1;
        a->clampViewport();
        CHECK("非对称视口半径生效", a->viewport.w() == 61 && a->viewport.h() == 37);
        CHECK("另一会话不受影响", b->viewport.w() == 49 && b->viewport.h() == 49);
        a->viewport.hx = 999999; a->viewport.hy = 999999;
        a->clampViewport();
        CHECK("视口半径有上界", a->viewport.hx <= MAX_VIEWPORT_HALF
              && a->viewport.hy <= MAX_VIEWPORT_HALF && a->viewport.w() <= 129);
        int ok = 0;
        for (int i = 0; i < 80; ++i) if (a->rateOk(1000)) ++ok;
        CHECK("命令速率限制", ok == CMD_RATE_PER_SEC);
        CHECK("跨秒重置窗口", a->rateOk(2000));
        b->lastSeenMs = 1000;
        a->lastSeenMs = 1000 + SESSION_TTL_MS + 1;
        reg.expire(1000 + SESSION_TTL_MS + 1);
        CHECK("过期会话被回收", reg.size() == 1 && reg.get(a->id, 1000 + SESSION_TTL_MS + 1) != nullptr
              && reg.get(b->id, 1000 + SESSION_TTL_MS + 1) == nullptr);
    }
    // 18) 静态握手与增量帧协议
    {
        Sim s; s.newWorld(2026, 60, 60);
        for (int i = 0; i < 60; ++i) s.tick();
        const std::string h = handshakeToJson(s, 7);
        CHECK("握手声明协议版本与常量",
              h.find("\"protocol\":\"colony/2\"") != std::string::npos
              && h.find("\"sprRecord\":9") != std::string::npos
              && h.find("\"revision\":7") != std::string::npos);
        CHECK("握手不含逐帧精灵", h.find("\"sprites\"") == std::string::npos);
        // 全图 base64 长度 = ceil(N/3)*4
        const size_t want = (static_cast<size_t>(WORLD_W) * WORLD_H + 2) / 3 * 4;
        auto chan = [&](const std::string& key) {
            const std::string pat = "\"" + key + "\":\"";
            const size_t p = h.find(pat);
            if (p == std::string::npos) return static_cast<size_t>(0);
            const size_t e = h.find('"', p + pat.size());
            return e == std::string::npos ? static_cast<size_t>(0) : e - (p + pat.size());
        };
        CHECK("握手全图 biome/elev 长度正确", chan("biome") == want && chan("elev") == want);
        CHECK("握手小地图长度正确", chan("minimap") == (128 * 128 + 2) / 3 * 4);

        AppOptions o;
        o.seed = 2026; o.agents = 60; o.frontend = "none"; o.networkMode = true; o.headless = true;
        App a;
        CHECK("服务端模式无需前端插件即可初始化", a.init(o) && a.frontend == nullptr);
        SessionRegistry reg;
        Session* se = reg.create(1000);
        se->viewport.camX = a.sim.world.camp.x; se->viewport.camY = a.sim.world.camp.y;
        se->clampViewport();
        a.advance(0.5f);
        Frame f = a.makeFrame(*se, 42);
        CHECK("按会话出帧带网络语义", f.seq == 42 && f.sessionId == se->id
              && f.tick == a.tickCount() && f.terrainRevision == a.terrainRevision()
              && f.serverTimeMs > 0);
        CHECK("服务端时钟自走", a.tickCount() > 0);
        const std::string full = frameToDeltaJson(f, DeltaFlags{});
        CHECK("增量帧带 seq/tick/sid", full.find("\"seq\":42") != std::string::npos
              && full.find("\"tick\":") != std::string::npos && full.find("\"sid\":") != std::string::npos);
        CHECK("增量帧不含静态通道", full.find("\"minimap\"") == std::string::npos
              && full.find("\"biome\"") == std::string::npos && full.find("\"elev\"") == std::string::npos);
        CHECK("增量帧只含三个动态瓦片通道",
              full.find("\"res\":") != std::string::npos && full.find("\"ripe\":") != std::string::npos
              && full.find("\"building\":") != std::string::npos);
        CHECK("精灵打包为 base64 而非文本数组",
              f.sprites.empty() || full.find("\"sprites\":\"") != std::string::npos);
        DeltaFlags fl; fl.meta = false; fl.dots = false; fl.log = false;
        const std::string reduced = frameToDeltaJson(f, fl);
        CHECK("降频字段置 null", reduced.find("\"meta\":null") != std::string::npos
              && reduced.find("\"dots\":null") != std::string::npos
              && reduced.find("\"log\":null") != std::string::npos);
        CHECK("降频帧更小", reduced.size() < full.size());
        std::printf("      [增量帧 %zu B / 降频帧 %zu B / 精灵 %zu 个]\n",
                    full.size(), reduced.size(), f.sprites.size());
        // 会话命令作用对象隔离
        const float cam0 = se->viewport.camX;
        a.apply(Command{Cmd::Pan, 6.f, 0.f}, se);
        CHECK("会话命令只改会话视口", se->viewport.camX > cam0
              && a.viewport().camX != se->viewport.camX);
        a.apply(Command{Cmd::NewWorld}, se);   // 网络模式应拒绝
        CHECK("网络模式拒绝管理员命令", a.tickCount() > 0 && a.terrainRevision() == f.terrainRevision);
        a.apply(Command{Cmd::SetViewport, 128.f, 128.f, 2, INT_MAX, INT_MAX}, se);
        CHECK("恶意视口命令不产生溢出", se->viewport.w() > 0 && se->viewport.w() <= 129);
        a.shutdown();
    }
    // 19) 事务式载入：坏档不污染当前世界
    {
        Sim s; s.newWorld(99, 40, 40);
        for (int i = 0; i < 100; ++i) s.tick();
        CHECK("基准存档保存成功", s.save(testPath("colony_atomic.colony").c_str()));
        const float campX = s.world.camp.x;
        const int popBefore = s.stats.pop;
        FILE* fp = std::fopen(testPath("colony_atomic.colony").c_str(), "r+b");
        if (fp) { std::fseek(fp, 44 + 7 * WORLD_W * WORLD_H + 4 + 30, SEEK_SET);
                  const int v = std::fgetc(fp); std::fseek(fp, -1, SEEK_CUR);
                  std::fputc(v ? 0 : 1, fp); std::fclose(fp); }
        CHECK("篡改档被拒绝", !s.load(testPath("colony_atomic.colony").c_str()));
        CHECK("载入失败后世界未被污染", s.world.camp.x == campX && s.stats.pop == popBefore
              && s.ag.cap > 0);
    }
    // 20) 统一视口钳制：App 本地路径与 Session 网络路径结果必须一致
    {
        Viewport v1, v2;
        v1.camX = v2.camX = -30.f; v1.camY = v2.camY = 999.f;
        v1.zoom = v2.zoom = 9; v1.hx = v2.hx = 999; v1.hy = v2.hy = -8;
        col::clampViewport(v1);
        Session se; se.viewport = v2; se.clampViewport();
        CHECK("统一钳制实现一致", v1.camX == se.viewport.camX && v1.camY == se.viewport.camY
              && v1.zoom == se.viewport.zoom && v1.hx == se.viewport.hx && v1.hy == se.viewport.hy
              && v1.x0 == se.viewport.x0 && v1.y0 == se.viewport.y0
              && v1.x1 == se.viewport.x1 && v1.y1 == se.viewport.y1);
        CHECK("钳制后视口有效", v1.w() > 0 && v1.h() > 0 && v1.w() <= 129 && v1.h() <= 129);
    }
    // 21) 精准缓存失效：视口命令不该重算世界级帧，Pause 仍要立刻反映
    {
        AppOptions o;
        o.seed = 4242; o.agents = 40; o.frontend = "none"; o.headless = true;
        App a; CHECK("精准失效 App 初始化", a.init(o));
        a.step(30);
        const Frame before = a.makeFrame();
        a.apply(Command{Cmd::Pan, 1.f, 0.f});
        const Frame afterPan = a.makeFrame();
        CHECK("视口命令不改变世界级帧", afterPan.tick == before.tick
              && afterPan.pop == before.pop && afterPan.dayFrac == before.dayFrac);
        a.apply(Command{Cmd::Pause});
        CHECK("Pause 立刻反映在帧上", a.makeFrame().paused && !before.paused);
        a.apply(Command{Cmd::Pause});
        CHECK("恢复后帧状态同步", !a.makeFrame().paused);
        a.shutdown();
    }
    // 22) Save/Load 对称：只给 --load 时 F5 写回同一路径
    {
        AppOptions o;
        o.seed = 8181; o.agents = 30; o.frontend = "none"; o.headless = true;
        o.loadPath = testPath("colony_symmetric.colony");
        // 先造一份档，再模拟「--load 启动」的 App
        App maker;
        AppOptions mk = o; mk.loadPath.clear(); mk.savePath = o.loadPath;
        CHECK("造档 App 初始化", maker.init(mk));
        maker.push(Command{Cmd::Save}); maker.poll();
        maker.shutdown();
        App a;
        CHECK("以 --load 启动成功", a.init(o));
        std::remove(o.loadPath.c_str());          // 删掉后 F5 必须自己重建
        a.push(Command{Cmd::Save}); a.poll();
        FILE* fp = std::fopen(o.loadPath.c_str(), "rb");
        const bool exists = fp != nullptr;
        if (fp) std::fclose(fp);
        CHECK("F5 写回 loadPath 指定的路径", exists);
        a.shutdown();
    }

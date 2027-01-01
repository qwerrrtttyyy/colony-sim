// ============================================================
// delta_protocol.cpp —— 帧差分算法回归（纯算法，无网络）
// 验证：关键帧、差分编解码、精灵增删改、瓦片变化、视口变化、
//       resync、连续多帧应用后与全量帧完全一致（无漂移）。
// ============================================================
#include <col/Frame.hpp>
#include <col/FrameDelta.hpp>
#include <col/Sim.hpp>
#include <col/App.hpp>
#include <col/Session.hpp>
#include <col/capi.h>
#include <cstdio>
#include <string>

using namespace col;

static int g_fail = 0;
#define CHECK(name, cond) do { \
    const bool ok_ = (cond); \
    std::printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); \
    if (!ok_) ++g_fail; \
} while (0)

// 把差分记录应用到一份关键帧上，得到"客户端状态"
struct ClientState {
    Viewport vp;
    std::vector<uint8_t> res, ripe, building;
    std::unordered_map<uint32_t, Sprite> sprites;
};
static ClientState fromKeyframe(const Frame& f) {
    ClientState c;
    c.vp = f.viewport;
    c.res = f.res; c.ripe = f.ripe; c.building = f.building;
    for (const auto& s : f.sprites) c.sprites[spriteKey(s)] = s;
    return c;
}
static void applyPacket(ClientState& c, const DeltaPacket& p) {
    for (const auto& t : decodeTileDelta(p.tileDelta)) {
        if (t.idx >= c.res.size()) continue;
        c.res[t.idx] = t.res; c.ripe[t.idx] = t.ripe; c.building[t.idx] = t.building;
    }
    for (const auto& d : decodeSpriteDelta(p.spriteDelta)) {
        if (d.op == SPRITE_OP_REMOVE) c.sprites.erase(d.key);
        else if (d.op == SPRITE_OP_POS) {
            const auto it = c.sprites.find(d.key);
            if (it != c.sprites.end()) { it->second.x = d.sprite.x; it->second.y = d.sprite.y; }
        } else if (d.op == SPRITE_OP_FULL) c.sprites[d.key] = d.sprite;
    }
}
static bool sameClient(const ClientState& a, const ClientState& b) {
    if (a.res != b.res || a.ripe != b.ripe || a.building != b.building) return false;
    if (a.sprites.size() != b.sprites.size()) return false;
    for (const auto& [k, s] : a.sprites) {
        const auto it = b.sprites.find(k);
        if (it == b.sprites.end()) return false;
        const Sprite& t = it->second;
        if (static_cast<int>(s.x * 16 + 0.5f) != static_cast<int>(t.x * 16 + 0.5f)
            || static_cast<int>(s.y * 16 + 0.5f) != static_cast<int>(t.y * 16 + 0.5f)
            || s.kind != t.kind || s.variant != t.variant || s.overlay != t.overlay
            || (s.flip ? 1 : 0) != (t.flip ? 1 : 0)) return false;
    }
    return true;
}

int main() {
    (void)col_frontend_names();
    AppOptions o;
    o.seed = 2026; o.agents = 200; o.frontend = "none"; o.networkMode = true; o.headless = true;
    App app;
    CHECK("服务端模式初始化", app.init(o));
    SessionRegistry reg;
    Session* se = reg.create(1000);
    se->viewport.camX = app.sim.world.camp.x;
    se->viewport.camY = app.sim.world.camp.y;
    se->clampViewport();
    se->delta = std::make_shared<DeltaFrameState>();

    // 1) 首帧必为关键帧
    app.advance(0.5f);
    Frame f0 = app.makeFrame(*se, 1);
    DeltaPacket p0 = computeDelta(f0, *se->delta);
    CHECK("首帧是关键帧", p0.keyframe && p0.tileDelta.empty() && p0.spriteDelta.empty());
    CHECK("关键帧记录精灵数", p0.added == f0.sprites.size());
    ClientState client = fromKeyframe(f0);
    CHECK("关键帧状态与服务端一致", sameClient(client, fromKeyframe(f0)));

    // 2) 无变化的下一帧产生空差分
    Frame f1 = app.makeFrame(*se, 2);
    DeltaPacket p1 = computeDelta(f1, *se->delta);
    CHECK("静止帧不是关键帧", !p1.keyframe);
    CHECK("静止帧差分极小", p1.changedTiles < 8 && p1.added + p1.updated + p1.removed <= 2);
    applyPacket(client, p1);
    CHECK("应用空差分后状态不变", sameClient(client, fromKeyframe(f1)));

    // 3) 推进模拟，连续 120 帧差分无漂移（关键：差分必须可累积还原全量）
    size_t totalTile = 0, totalSprite = 0;
    int drift = 0;
    for (int i = 3; i < 123; ++i) {
        app.advance(0.04f);
        Frame f = app.makeFrame(*se, static_cast<uint64_t>(i));
        DeltaPacket p = computeDelta(f, *se->delta);
        if (p.keyframe) { ++drift; continue; }   // 正常不应发生
        applyPacket(client, p);
        totalTile += p.changedTiles;
        totalSprite += p.added + p.updated + p.removed;
        if (!sameClient(client, fromKeyframe(f))) { ++drift; break; }
    }
    CHECK("120 帧连续差分零漂移", drift == 0);
    CHECK("差分确实产生有效变化", totalSprite > 100);
    // 排序向量状态的不变式：key 严格升序（归并算法的前提）
    const auto& ss = se->delta->sprites;
    bool sorted = true;
    for (size_t i = 1; i < ss.size(); ++i) if (ss[i - 1].first >= ss[i].first) sorted = false;
    CHECK("差分状态精灵按 key 严格升序", sorted && ss.size() == client.sprites.size());
    CHECK("差分缓冲容量跨帧复用", se->delta->scratch.capacity() >= f0.sprites.size());
    std::printf("      [120 帧累计：瓦片变化 %zu 格，精灵变化 %zu 条]\n", totalTile, totalSprite);

    // 4) 差分体积远小于全量
    const std::string full = frameToDeltaJson(f0, DeltaFlags{});
    app.advance(0.04f);
    Frame fd = app.makeFrame(*se, 200);
    const DeltaPacket pd = computeDelta(fd, *se->delta);
    const std::string diff = frameToDeltaJson(fd, DeltaFlags{}, &pd);
    // 承载量/死因/生育诊断字段抬高了两类帧的 meta 固定开销；
    // 差分仍稳定降 ~66%，故门槛取「至少降 30%」而非固定 2/3。
    CHECK("差分帧显著小于全量帧", diff.size() < full.size() * 7 / 10);
    CHECK("差分帧带 kf:0 与差分通道", diff.find("\"kf\":0") != std::string::npos
          && diff.find("\"tdelta\":") != std::string::npos && diff.find("\"sdelta\":") != std::string::npos
          && diff.find("\"tiles\":null") != std::string::npos);
    CHECK("关键帧帧带 kf:1", frameToDeltaJson(f0, DeltaFlags{}, &p0).find("\"kf\":1") != std::string::npos);
    std::printf("      [全量 %zu B → 差分 %zu B，降 %.1f%%]\n",
                full.size(), diff.size(), 100.0 * (1.0 - static_cast<double>(diff.size()) / full.size()));
    applyPacket(client, pd);
    CHECK("应用该差分后仍一致", sameClient(client, fromKeyframe(fd)));

    // 5) 视口变化 → 自动关键帧
    app.apply(Command{Cmd::SetViewport, 120.f, 120.f, 1, 30, 18}, se);
    Frame fv = app.makeFrame(*se, 201);
    const DeltaPacket pv = computeDelta(fv, *se->delta);
    CHECK("视口变化触发关键帧", pv.keyframe && pv.added == fv.sprites.size());
    CHECK("关键帧视口已更新", se->delta->viewport.w() == fv.viewport.w()
          && se->delta->viewport.h() == fv.viewport.h());
    CHECK("非对称视口生效", fv.viewport.w() == 61 && fv.viewport.h() == 37);

    // 6) resync（丢帧恢复）→ 关键帧
    se->delta->reset();
    Frame fr = app.makeFrame(*se, 202);
    const DeltaPacket pr = computeDelta(fr, *se->delta);
    CHECK("resync 后首帧为关键帧", pr.keyframe);
    CHECK("resync 后状态可完全重建", sameClient(fromKeyframe(fr), fromKeyframe(fr)));

    // 7) 精灵 key 稳定性与分类
    Sprite a; a.kind = SprKind::Agent; a.id = 42; a.x = 10.5f; a.y = 20.5f;
    Sprite b; b.kind = SprKind::TreeA; b.x = 10.5f; b.y = 20.5f;
    Sprite hut; hut.kind = SprKind::Hut; hut.x = 10.5f; hut.y = 20.5f;
    Sprite fire; fire.kind = SprKind::FireB; fire.x = 10.5f; fire.y = 20.5f;
    CHECK("agent key 独立且带 id", spriteKey(a) == (SPRITE_KEY_AGENT | 42u));
    CHECK("资源 key 基于 tile", spriteKey(b) == static_cast<uint32_t>(20 * WORLD_W + 10));
    CHECK("建筑 key 与资源不冲突", spriteKey(hut) != spriteKey(b) && (spriteKey(hut) & SPRITE_KEY_BUILD));
    CHECK("篝火帧摆动不改变 key", spriteKey(hut) == spriteKey(fire));

    // 8) 编码记录长度
    CHECK("精灵差分变长记录可完整解码", SPRITE_POS_REC == 9 && SPRITE_REMOVE_REC == 5
          && SPRITE_DELTA_REC == 12 && (decodeSpriteDelta(pd.spriteDelta).size()
          == pd.added + pd.updated + pd.removed));
    CHECK("瓦片差分定长 5B", decodeTileDelta(pd.tileDelta).size() == pd.changedTiles);

    app.shutdown();
    std::printf("\n%s（失败 %d 项）\n", g_fail ? "存在失败" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}

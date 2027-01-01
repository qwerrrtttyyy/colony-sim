// ============================================================
// bench.cpp —— 核心模拟 / 出帧 / 差分 的微基准与确定性指纹
//   make bench                     默认 1200 人 × 4000 tick
//   make bench BENCH_ARGS="--agents 2400 --ticks 3000 --mode delta"
// 输出：每 tick 模拟耗时、每帧出帧耗时、最终世界指纹（用于优化前后等价校验）
// ============================================================
#include <col/Sim.hpp>
#include <col/Frame.hpp>
#include <col/FrameDelta.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

int main(int argc, char** argv) {
    int agents = 1200, ticks = 4000, seed = 2026;
    std::string mode = "sim";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--agents") agents = std::atoi(next().c_str());
        else if (a == "--ticks") ticks = std::atoi(next().c_str());
        else if (a == "--seed") seed = std::atoi(next().c_str());
        else if (a == "--mode") mode = next();
    }
    if (agents < 1 || agents > col::MAX_AGENTS || ticks < 1) { std::fprintf(stderr, "bad args\n"); return 2; }

    col::Sim sim;
    sim.newWorld(static_cast<uint64_t>(seed), agents, agents);
    col::Viewport vp;
    vp.camX = sim.world.camp.x; vp.camY = sim.world.camp.y;
    vp.zoom = 2; vp.hx = 24; vp.hy = 24;
    col::clampViewport(vp);
    col::DeltaFrameState st;
    col::DeltaFlags fl;
    double frameMs = 0, deltaMs = 0, jsonMs = 0, simMs = 0;
    size_t bytes = 0, sprites = 0;
    uint64_t seq = 0;

    const auto t0 = Clock::now();
    for (int i = 0; i < ticks; ++i) {
        const auto s0 = Clock::now();
        sim.tick();
        const auto s1 = Clock::now();
        simMs += ms(s0, s1);
        if (mode == "sim") continue;

        // 与服务端每会话出帧等价：世界级帧 + 视口投影
        const auto f0 = Clock::now();
        col::Frame f = col::buildFrame(sim, vp, std::nullopt);
        f.seq = ++seq; f.tick = static_cast<uint64_t>(i + 1);
        f.serverTimeMs = 0; f.terrainRevision = 1;
        const auto f1 = Clock::now();
        frameMs += ms(f0, f1);

        if (mode == "delta") {
            fl.meta = (i % 4 == 0); fl.dots = (i % 6 == 0); fl.log = (i % 15 == 0);
            const auto d0 = Clock::now();
            const col::DeltaPacket pkt = col::computeDelta(f, st);
            const auto d1 = Clock::now();
            const std::string js = col::frameToDeltaJson(f, fl, &pkt);
            const auto d2 = Clock::now();
            deltaMs += ms(d0, d1); jsonMs += ms(d1, d2);
            bytes += js.size();
        } else {
            const std::string js = col::frameToJson(f);
            bytes += js.size();
        }
        sprites += f.sprites.size();
    }
    const auto t1 = Clock::now();

    // 确定性指纹：优化前后必须逐位一致
    double coordSum = 0;
    uint64_t aliveBits = 0;
    for (int i = 0; i < sim.ag.cap; ++i) {
        if (!sim.ag.alive[i]) continue;
        coordSum += static_cast<double>(sim.ag.x[i]) + sim.ag.y[i];
        aliveBits += static_cast<uint64_t>(sim.ag.beh[i]) * (i + 1);
    }
    std::printf("mode=%s agents=%d ticks=%d seed=%d\n", mode.c_str(), agents, ticks, seed);
    std::printf("wall=%.1fms sim=%.4fms/tick frame=%.4fms/frame delta=%.4fms/frame json=%.4fms/frame\n",
                ms(t0, t1), simMs / ticks, frameMs / ticks, deltaMs / ticks, jsonMs / ticks);
    std::printf("bytes/frame=%.0f sprites/frame=%.0f pop=%d food=%d wood=%d stone=%d huts=%d\n",
                ticks ? static_cast<double>(bytes) / ticks : 0.0,
                ticks ? static_cast<double>(sprites) / ticks : 0.0,
                sim.stats.pop, sim.world.stock.food, sim.world.stock.wood,
                sim.world.stock.stone, sim.hutCount);
    std::printf("expansions=%lld shortcuts=%lld astarRuns=%lld births=%d deaths=%d\n",
                sim.pf.expansions, sim.pf.shortcuts, sim.pf.astarRuns,
                sim.stats.births, sim.stats.deaths);
    std::printf("fingerprint rng=%llu coordSum=%.6f aliveBits=%llu tickMs=%.4f\n",
                static_cast<unsigned long long>(sim.rng.state()), coordSum,
                static_cast<unsigned long long>(aliveBits), sim.stats.tickMs);
    return 0;
}

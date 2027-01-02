#include <col/Sim.hpp>
#include <cstdio>
#include <cstring>
using namespace col;

// 模拟实况探针：只读核心公开状态，输出可复现的演化指标。
// 用法: colony_balance_probe [seed] [pop] [ticks] [sampleEvery]
// 注意：Colony::stock 才是库存唯一真相，world.stock 只是旧版存档兼容镜像。
int main(int argc, char** argv) {
    const uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2026;
    const int pop0     = argc > 2 ? std::atoi(argv[2]) : AGENT_CAP_DEFAULT;
    const int ticks    = argc > 3 ? std::atoi(argv[3]) : 9000;
    const int every    = argc > 4 ? std::atoi(argv[4]) : 1500;
    Sim s; s.newWorld(seed, pop0, pop0);
    std::printf("# seed=%llu pop0=%d ticks=%d every=%d\n",
                (unsigned long long)seed, pop0, ticks, every);
    std::printf("t,day,pop,births,deaths,dHunger,dThirst,dAge,dDisease,dCold,dExhaust,dBirth,"
                "happy,food,wood,stone,huts,cap,crowd,decree,adher,meetings,"
                "idle,wander,forage,eat,drink,sleep,social,chop,gather,build,fish,rest,discuss,mate\n");
    for (int t = 0; t < ticks; ++t) {
        s.tick();
        if ((t + 1) % every != 0 && t + 1 != ticks) continue;
        const auto& st = s.stats;
        const auto& c0 = s.world.colonies.empty() ? Stockpile{} : s.world.colonies[0].stock;
        const int cid = s.world.activeColony;
        const auto& b = st.behCounts;
        std::printf("%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.1f,%d,%d,%d,%d,%d,%.3f,%d,%.1f,%d,",
            t + 1, s.day, st.pop, st.births, st.deaths,
            st.deathsHunger, st.deathsThirst, st.deathsAge, st.deathsDisease,
            st.deathsCold, st.deathsExhaustion, st.deathsBirth,
            st.avgHappy, c0.food, c0.wood, c0.stone, s.hutCount,
            s.colonyCapacity(cid), s.crowdOf(cid), (int)s.decree.type,
            s.decree.adherence, s.decree.meetings);
        for (size_t k = 0; k < b.size(); ++k)
            std::printf("%d%c", b[k], k + 1 == b.size() ? '\n' : ',');
    }
    return 0;
}

#include <col/Sim.hpp>
#include <cstdio>
using namespace col;

// 代际 / 住房诊断探针：量化「建屋—有房率—可育人数—出生」链条的每一环。
// 用法: colony_lineage_probe [seed] [pop] [ticks] [every]
int main(int argc, char** argv) {
    const uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2026;
    const int pop0  = argc > 2 ? std::atoi(argv[2]) : AGENT_CAP_DEFAULT;
    const int ticks = argc > 3 ? std::atoi(argv[3]) : 60000;
    const int every = argc > 4 ? std::atoi(argv[4]) : 5000;
    Sim s; s.newWorld(seed, pop0, pop0);
    std::printf("# seed=%llu pop0=%d ticks=%d every=%d\n",
                (unsigned long long)seed, pop0, ticks, every);
    std::printf("t,day,pop,births,deaths,dAge,huts,housed,fertile,capAdults,"
                "avgAge,elder,baby,food,wood,stone,chop,build,fish,mate\n");
    long long cumChop = 0, cumBuild = 0, cumFish = 0, cumMate = 0;
    for (int t = 0; t < ticks; ++t) {
        s.tick();
        const auto& b = s.stats.behCounts;
        cumChop += b[static_cast<size_t>(Beh::ChopWood)];
        cumBuild += b[static_cast<size_t>(Beh::BuildHut)];
        cumFish += b[static_cast<size_t>(Beh::Fish)];
        cumMate += b[static_cast<size_t>(Beh::Mate)];
        if ((t + 1) % every != 0 && t + 1 != ticks) continue;
        int pop = 0, housed = 0, fertile = 0, capAdults = 0, elder = 0, baby = 0;
        float ageSum = 0;
        for (int i = 0; i < s.ag.cap; ++i) {
            if (!s.ag.alive[i]) continue;
            ++pop;
            ageSum += s.ag.age[i];
            if (s.ag.age[i] >= ELDER_AGE) ++elder;
            if (s.ag.age[i] < DAY_LEN * 0.5f) ++baby;
            if (s.ag.hut[i] >= 0) ++housed;
            const bool adult = s.ag.age[i] >= FERTILE_AGE_MIN && s.ag.age[i] < FERTILE_AGE_MAX;
            if (adult) ++capAdults;
            if (adult && s.ag.hut[i] >= 0 && s.ag.birthCd[i] <= 0.f) ++fertile;
        }
        const auto& st = s.colonyStock(0);
        std::printf("%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.1f,%d,%d,%d,%d,%d,%lld,%lld,%lld,%lld\n",
            t + 1, s.day, pop, s.stats.births, s.stats.deaths, s.stats.deathsAge,
            s.hutCount, housed, fertile, capAdults, pop ? ageSum / pop : 0.f,
            elder, baby, st.food, st.wood, st.stone,
            cumChop, cumBuild, cumFish, cumMate);
    }
    return 0;
}

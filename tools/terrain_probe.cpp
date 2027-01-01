#include <col/World.hpp>
#include <col/Sim.hpp>
#include <cstdio>
using namespace col;
int main(int argc, char** argv) {
    uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2026;
    World w; w.generate(seed);
    const auto& t = w.terrain;
    std::printf("seed=%llu camp=(%.0f,%.0f) land=%.3f meanElev=%.3f rivers=%u sources=%u coast=%u\n",
        (unsigned long long)seed, w.camp.x, w.camp.y, t.landFraction, t.meanElevation,
        t.riverTiles, t.riverSources, t.coastTiles);
    std::printf("biome: ");
    for (int i = 0; i < 8; ++i) std::printf("%s=%u ", biomeName(static_cast<Biome>(i)), t.biomeCounts[i]);
    std::printf("\nres: tree=%u berry=%u stone=%u\n", t.trees, t.berries, t.stones);

    { // 3) 行为多样性
        Sim s; s.newWorld(2026, 1200);
        std::array<bool, (size_t)Beh::COUNT> seen{};
        for (int k=0;k<1800;++k){ s.tick(); for(int i=0;i<s.ag.cap;++i) if(s.ag.alive[i]) seen[s.ag.beh[i]]=true; }
        int d=0; for(bool b:seen) d+=b;
        std::printf("diversity=%d pop=%d food=%d beh:", d, s.stats.pop, s.world.stock.food);
        for(size_t k=0;k<seen.size();++k) std::printf(" %s=%d", behName((Beh)k), s.stats.behCounts[k]);
        std::printf("\n");
    }
    { // 6) 进食
        Sim s; s.newWorld(9,1); s.ag.hunger[0]=85; float mh=85;
        for(int k=0;k<900;++k){ s.tick(); mh=std::min(mh,s.ag.hunger[0]); }
        std::printf("hungerMin=%.1f beh=%s food=%d pos=(%.1f,%.1f) camp=(%.0f,%.0f)\n",
            mh, behName((Beh)s.ag.beh[0]), s.world.stock.food, s.ag.x[0], s.ag.y[0], s.world.camp.x, s.world.camp.y);
    }
    { // 11b 剪枝
        Sim s; s.newWorld(2026,300,300);
        for(int k=0;k<600;++k) s.tick();
        s.hash.rebuild(s.ag);
        int bad=0, tested=0;
        for(int id=0;id<s.ag.cap;id+=7){
            if(!s.ag.alive[id]) continue;
            int best=-1; float bd=81.f;
            for(int o=0;o<s.ag.cap;++o){ if(o==id||!s.ag.alive[o]) continue;
                float d=dist2({s.ag.x[o],s.ag.y[o]},{s.ag.x[id],s.ag.y[id]}); if(d<bd){bd=d;best=o;} }
            if(s.hash.nearestOther(s.ag,id,9.f)!=best) ++bad;
            ++tested;
        }
        std::printf("nnPrune bad=%d tested=%d\n", bad, tested);
    }
    { // 议事
        Sim c; c.newWorld(2026,400,400);
        bool sd=false,sc=false;
        for(int k=0;k<6000;++k){ c.tick(); if(c.decree.type!=Decree::None) sd=true;
            if(c.stats.behCounts[(size_t)Beh::Discuss]>0) sc=true; }
        std::printf("council meetings=%d discuss=%d decree=%d pop=%d\n", c.decree.meetings, sc, sd, c.stats.pop);
    }
    return 0;
}

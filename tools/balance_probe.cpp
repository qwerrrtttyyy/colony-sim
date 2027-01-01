#include <col/Sim.hpp>
#include <cstdio>
using namespace col;
int main(){
  Sim s; s.newWorld(2026,800,800);
  for(int t=0;t<9000;++t){ s.tick();
    if(t%1500==1499) std::printf("t=%d pop=%d happy=%.1f food=%d wood=%d stone=%d huts=%d deaths=%d\n",
      t+1,s.stats.pop,s.stats.avgHappy,s.world.stock.food,s.world.stock.wood,s.world.stock.stone,s.hutCount,s.stats.deaths); }
  return 0;
}

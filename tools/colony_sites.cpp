#include <col/Sim.hpp>
#include <cstdio>
#include <vector>
using namespace col;
int main(){
  Sim s; s.newWorld(2026,800,800);
  s.world.stock = Stockpile{5000,5000,5000};
  const int cx=(int)s.world.camp.x, cy=(int)s.world.camp.y;
  std::vector<std::pair<int,int>> ok;
  for(int r=(int)COLONY_MIN_GAP+6; r<130 && ok.size()<4; r+=3)
    for(int a=0;a<64 && ok.size()<4;++a){
      const int x=cx+(int)(std::cos(a*0.09817477f)*r), y=cy+(int)(std::sin(a*0.09817477f)*r);
      if(!inWorld(x,y)||!s.world.walkable(x,y)) continue;
      const int id=s.foundColony(x,y);
      if(id>0){ ok.push_back({x,y}); std::printf("id=%d site=%d,%d name=%s pop=%d\n",id,x,y,s.world.colonyName(id).c_str(),s.colonyPop(id)); s.focusColony(0); }
    }
  std::printf("colonies=%d\n",s.world.colonyCount());
  return 0;
}

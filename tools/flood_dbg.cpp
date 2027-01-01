#include <col/World.hpp>
#include <cstdio>
using namespace col;
int main(){
  World w; w.generate(2026);
  int cx=(int)w.camp.x, cy=(int)w.camp.y;
  std::printf("camp %d,%d biome=%d elev=%d bld=%d orphan=%u\n",cx,cy,
    (int)w.biomeAt(cx,cy),w.elevAt(cx,cy),w.building[tileIdx(cx,cy)],w.terrain.orphanTiles);
  for(int dy=-3;dy<=3;++dy){ for(int dx=-3;dx<=3;++dx){
    std::printf("%d/%d ",(int)w.biomeAt(cx+dx,cy+dy),w.elevAt(cx+dx,cy+dy)); }
    std::printf("\n"); }
  std::printf("stepOk right=%d down=%d left=%d up=%d\n",
    w.stepOk(cx,cy,cx+1,cy), w.stepOk(cx,cy,cx,cy+1), w.stepOk(cx,cy,cx-1,cy), w.stepOk(cx,cy,cx,cy-1));
  return 0;
}

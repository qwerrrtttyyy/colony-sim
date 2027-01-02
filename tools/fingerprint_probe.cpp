#include <col/Sim.hpp>
#include <cstdio>
using namespace col;
int main(){
  int A[3]={1200,800,2400}, T[3]={4000,2000,3000};
  for(int k=0;k<3;++k){
    Sim s; s.newWorld(2026,A[k],A[k]);
    for(int t=0;t<T[k];++t) s.tick();
    double cs=0; uint64_t bits=0;
    for(int i=0;i<s.ag.cap;++i){ if(!s.ag.alive[i]) continue;
      cs += (double)s.ag.x[i]+s.ag.y[i]; bits += (uint64_t)s.ag.beh[i]*(i+1); }
    std::printf("%d×%d: %lluull, %.6f, %lluull, %d, %d, %d\n",
      A[k],T[k],(unsigned long long)s.rng.state(),cs,(unsigned long long)bits,
      s.stats.pop,s.colonyStock(0).food,s.hutCount);
  }
  return 0;
}

// Read-only routing/projection microbenchmark. Not Android/GPS or a journey replay.
// Build with -I native/include and the Release libatlas_core.a; pass the actual graph.
#include "atlas/core.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
using Clock=std::chrono::steady_clock;
int main(int argc,char**argv) {
  if(argc!=2)return 2;
  try {
    atlas::Graph graph(argv[1]);
    struct Case {const char*name;atlas::Point from,to;};
    for(auto c:std::vector<Case>{
        {"lisbon",{38.7215,-9.147},{38.728,-9.152}},
        {"a1-grijo-torres-novas",{41.01713562011719,-8.582208633422852},{39.47965621948242,-8.624774932861328}}}) {
      auto begin=Clock::now();atlas::RouteOptions op;
      auto route=atlas::routeFromPosition(graph,c.from,c.to,op,{});
      if(!route)return 3;
      const auto ms=[](auto start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();};
      const double primary=ms(begin);
      std::vector<double> candidates;
      for(double weight:{110.,300.,550.}) {
        auto alt=op;alt.discouragedEdges.insert(route->edges.begin(),route->edges.end());
        alt.sharedEdgePenaltySecondsPerKm=weight;begin=Clock::now();
        auto ignored=atlas::routeFromPosition(graph,c.from,c.to,alt,{});
        candidates.push_back(ms(begin));
      }
      auto avoid=op;avoid.avoidTolls=true;begin=Clock::now();
      auto ignored=atlas::routeFromPosition(graph,c.from,c.to,avoid,{});
      const double avoidance=ms(begin);
      std::vector<double> projections;double checksum=0;
      for(int i=0;i<200;++i) {
        const auto point=route->points[std::size_t(i)*route->points.size()/200];
        begin=Clock::now();auto p=atlas::progress(point,*route);
        projections.push_back(ms(begin));checksum+=p.along;
      }
      std::sort(projections.begin(),projections.end());
      std::cout<<"{\"case\":\""<<c.name<<"\",\"meters\":"<<route->meters
        <<",\"points\":"<<route->points.size()<<",\"primaryMs\":"<<primary
        <<",\"candidateMs\":["<<candidates[0]<<','<<candidates[1]<<','<<candidates[2]
        <<"],\"legacyFlagAvoidanceMs\":"<<avoidance<<",\"projectionP50Ms\":"<<projections[100]
        <<",\"projectionP95Ms\":"<<projections[190]<<",\"checksum\":"<<checksum<<"}\n";
    }
  }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}

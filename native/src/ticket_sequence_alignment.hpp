#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace atlas::ticket_sequence {
struct Match {size_t official,physical;};
struct Alignment {
  double cost=std::numeric_limits<double>::infinity();
  std::vector<Match> matches;
};
inline Alignment align(const std::vector<std::vector<double>>& costs,
    size_t physicalCount,double skip=2.,std::pair<size_t,size_t> forbidden={size_t(-1),size_t(-1)}){
  const size_t n=costs.size(),m=physicalCount,w=m+1;
  for(const auto& row:costs)if(row.size()!=m)throw std::invalid_argument("Nonrectangular alignment");
  if(n>200||m>300||!std::isfinite(skip)||skip<=0)throw std::invalid_argument("Invalid alignment dimensions");
  std::vector<double> dp((n+1)*w,std::numeric_limits<double>::infinity());
  std::vector<unsigned char> back(dp.size(),0);
  dp[0]=0;
  auto update=[&](size_t i,size_t j,double value,unsigned char dir){
    auto k=i*w+j;if(value<dp[k]){dp[k]=value;back[k]=dir;}
  };
  for(size_t i=0;i<=n;++i)for(size_t j=0;j<=m;++j){
    auto d=dp[i*w+j];if(!std::isfinite(d))continue;
    if(i<n)update(i+1,j,d+skip,1);
    if(j<m)update(i,j+1,d+skip,2);
    if(i<n&&j<m&&std::pair<size_t,size_t>{i,j}!=forbidden&&std::isfinite(costs[i][j]))
      update(i+1,j+1,d+costs[i][j],3);
  }
  Alignment a;a.cost=dp.back();size_t i=n,j=m;
  while(i||j){
    switch(back[i*w+j]){
      case 1:--i;break;
      case 2:--j;break;
      case 3:--i;--j;a.matches.push_back({i,j});break;
      default:throw std::runtime_error("Invalid alignment backtrace");
    }
  }
  std::reverse(a.matches.begin(),a.matches.end());return a;
}
inline double margin(const std::vector<std::vector<double>>& costs,size_t physicalCount,const Alignment& best,Match match,double skip=2.){
  return align(costs,physicalCount,skip,{match.official,match.physical}).cost-best.cost;
}
}

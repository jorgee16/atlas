#pragma once
// Host proof helpers. No new routing mode or toll inference in Android.
#include "atlas/core.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace atlas::ticket_corridor {
using E=uint32_t;
struct Lane{E edge,from,to;};
struct Step{E edge,from,to;};
struct Path{std::vector<Step> steps;double meters=0;size_t expanded=0;};
struct SearchResult{std::optional<Path> path;std::string reason;};

// State is the incoming directed edge, not just its target vertex.
// This preserves turn restrictions even at the last requested toll lane.
template<class G,class Allow>
SearchResult exactLanePath(const G& g,Lane first,Lane last,double limit,size_t budget,Allow allow){
  auto validLane=[&](Lane l){
    return l.from<g.nodeCount()&&l.to<g.nodeCount()&&l.edge>=g.offset(l.from)&&
      l.edge<g.offset(l.from+1)&&g.edge(l.edge).target==l.to&&g.edge(l.edge).allows(Profile::drive);
  };
  if(!validLane(first)||!validLane(last)||first.edge==last.edge)
    return {{},"invalid_directed_lane"};
  if(!std::isfinite(limit)||limit<=0||budget==0)return {{},"invalid_search_limit"};
  if(!allow(first.edge,first.from,first.to)||!allow(last.edge,last.from,last.to))return {{},"endpoint_boundary_not_allowed"};
  struct State{double cost;E from,previous;};
  constexpr E none=std::numeric_limits<E>::max();
  using Item=std::tuple<double,double,E>;
  std::priority_queue<Item,std::vector<Item>,std::greater<Item>> queue;
  std::unordered_map<E,State> states;
  auto h=[&](E node){return atlas::distance(g.point(node),g.point(last.to));};
  const double startCost=g.edge(first.edge).distanceDm/10.;
  if(startCost>limit)return {{},"distance_limit"};
  states.emplace(first.edge,State{startCost,first.from,none});
  queue.emplace(startCost+h(first.to),startCost,first.edge);
  size_t expanded=0;
  while(!queue.empty()){
    auto [priority,cost,edge]=queue.top();queue.pop();(void)priority;
    const auto current=states.at(edge);
    if(cost!=current.cost)continue;
    auto incoming=g.edge(edge);
    if(edge==last.edge){
      Path path;path.meters=cost;path.expanded=expanded;
      for(E e=edge;e!=none;){
        const auto st=states.at(e);
        path.steps.push_back({e,st.from,g.edge(e).target});e=st.previous;
      }
      std::reverse(path.steps.begin(),path.steps.end());
      return {std::move(path),""};
    }
    if(++expanded>budget)return {{},"search_budget"};
    const E a=incoming.target;
    for(E e=g.offset(a),end=g.offset(a+1);e<end;++e){
      auto next=g.edge(e);
      if(e==first.edge||!next.allows(Profile::drive)||next.target==a||
          next.target==current.from||!allow(e,a,next.target))continue;
      if(!g.turnAllowed(a,incoming.road,next.road,current.from,next.target))continue;
      const double length=next.distanceDm/10.;
      // Positive weights prevent cyclic predecessor chains.
      if(length<=0||cost+length>limit)continue;
      const double total=cost+length;
      auto it=states.find(e);
      if(it!=states.end()&&it->second.cost<=total)continue;
      states[e]={total,a,edge};
      queue.emplace(total+h(next.target),total,e);
    }
  }
  return {{},"no_legal_lane_path"};
}
inline Route materialize(const Graph& g,const Path& path,const TollTariffs& roadTariffs){
  if(path.steps.empty())throw std::invalid_argument("Empty directed route proof");
  Route r;
  r.tollCountry="Portugal";r.tollCurrency=roadTariffs.currency;
  r.tollYear=roadTariffs.year;r.tollSource=roadTariffs.source;r.tollVersion=roadTariffs.version;
  r.tollVehicleClass=1;r.tollVehicleClasses=roadTariffs.classes;
  r.expanded=uint32_t(path.expanded);
  r.nodes.push_back(path.steps.front().from);r.points.push_back(g.point(r.nodes.front()));
  for(const auto& step:path.steps){
    if(r.nodes.back()!=step.from||step.edge<g.offset(step.from)||step.edge>=g.offset(step.from+1))
      throw std::runtime_error("Disconnected directed route proof");
    auto e=g.edge(step.edge);
    if(e.target!=step.to||!e.allows(Profile::drive))throw std::runtime_error("Invalid route edge");
    if(!r.edges.empty()){
      auto prev=g.edge(r.edges.back());
      if(!g.turnAllowed(step.from,prev.road,e.road,r.legs.back().from,step.to))
        throw std::runtime_error("Route proof violates turn restriction");
    }
    auto road=g.road(e.road,e.geometry&0x80000000u);
    const auto first=r.points.size()-1;
    g.appendGeometry(e,r.points);
    const double m=e.distanceDm/10.,seconds=e.durationCs/100.;
    r.legs.push_back({step.edge,step.from,step.to,first,r.points.size()-1,m,seconds,r.meters,road});
    r.edges.push_back(step.edge);r.nodes.push_back(step.to);r.meters+=m;r.seconds+=seconds;
    if(road.flags&4u)r.tolledMeters+=m;
  }
  if(std::abs(r.meters-path.meters)>1e-5)throw std::runtime_error("Route proof length mismatch");
  makeManeuvers(r,g);calibrateDriveEta(r,g);return r;
}

// A terminal service spur is a local dead end, not part of a paid
// carriageway. Explore every incident drive edge in both directions.
// Only the original attachment may lead outside the service subgraph.
template<class Neighbors,class IsService,class Within>
bool terminalServiceSpur(E attachment,E other,Neighbors neighbors,IsService isService,Within within,
                         size_t maxNodes=128){
  if(other==attachment||!within(other))return false;
  std::set<E> seen{other};std::queue<E> q;q.push(other);bool valid=true;
  while(!q.empty()&&valid){
    if(seen.size()>maxNodes)return false;
    E n=q.front();q.pop();
    neighbors(n,[&](E edge,E from,E to){
      if(!valid)return;
      if(!isService(edge)){valid=false;return;}
      E next=from==n?to:from;
      if(next==attachment)return;
      if(!within(next)){valid=false;return;}
      if(seen.insert(next).second)q.push(next);
    });
  }
  return valid;
}
// Prove that a service pocket has no drive connection to anywhere
// other than the already discovered ramp nodes. Multiple attachments
// and a loop at an attachment are permitted; its edges are never paid.
template<class Neighbors,class IsService,class Within>
bool closedServicePocket(E attachment,E other,const std::set<E>& approach,
                         Neighbors neighbors,IsService isService,Within within,
                         size_t maxNodes=128){
  if(!approach.count(attachment))return false;
  if(approach.count(other))return true;
  if(!within(other))return false;
  std::set<E> seen{other};std::queue<E> q;q.push(other);bool valid=true;
  while(!q.empty()&&valid){
    if(seen.size()>maxNodes)return false;
    E n=q.front();q.pop();
    neighbors(n,[&](E edge,E from,E to){
      if(!valid)return;
      if(!isService(edge)){valid=false;return;}
      E next=from==n?to:from;
      if(approach.count(next))return;
      if(!within(next)){valid=false;return;}
      if(seen.insert(next).second)q.push(next);
    });
  }
  return valid;
}
inline constexpr double maxOfficialChainageMeters=200000.;
inline bool chainageAgrees(double expected,double actual){
  return std::isfinite(expected)&&std::isfinite(actual)&&expected>=1000.&&expected<=maxOfficialChainageMeters&&
    actual>0.&&std::abs(expected-actual)<=std::max(1500.,expected*.03);
}
enum class Boundary{link,mainline,gate,terminal,reject};
struct Access{
  bool closed=false;
  std::set<E> links,mainlines,gates,terminalSpurs,nodes;
  std::vector<std::pair<E,std::string>> blockers;
};
// A directed exit proof may have an unresolved *incoming* boundary.
// It cannot be used to exit the component. Keep the unresolved edge
// excluded from all bindings and never use this proof for an entry.
// Other blockers (including truncated searches) must fail closed.
inline bool directedExitClosure(const Access& a,E gate,
    const std::map<E,std::pair<E,E>>& unresolvedIncoming){
  if(a.closed||a.blockers.empty()||a.mainlines.empty()||!a.gates.count(gate))return false;
  for(const auto& [edge,reason]:a.blockers){
    const auto it=unresolvedIncoming.find(edge);
    if(reason!="unknown_collection_boundary"||it==unresolvedIncoming.end()||
       a.nodes.count(it->second.first)||!a.nodes.count(it->second.second)||
       a.links.count(edge)||a.gates.count(edge)||a.mainlines.count(edge))return false;
  }
  return true;
}
// Weak closure is deliberately LOCAL to the ramp system: stop at a
// mainline edge or a correctly oriented station boundary. Inspect both
// incoming and outgoing roads, even those not chosen by the test route.
// Unknown collections, open local connections and foreign stations fail
// closed. The separate directed path test supplies legal reachability.
template<class Neighbors,class Classify,class Within>
Access closeApproach(E seed,Neighbors neighbors,Classify classify,Within within,
                    size_t maxNodes=5000){
  Access result;std::set<E> visited{seed};
  std::queue<E> q;q.push(seed);
  bool rejected=false;
  auto block=[&](E edge,const std::string& reason){
    rejected=true;if(result.blockers.size()<40)result.blockers.emplace_back(edge,reason);
  };
  while(!q.empty()){
    if(visited.size()>maxNodes){block(std::numeric_limits<E>::max(),"access_node_budget");break;}
    E node=q.front();q.pop();
    neighbors(node,[&](E edge,E from,E to){
      auto [type,reason]=classify(edge,from,to,node);
      switch(type){
      case Boundary::gate:result.gates.insert(edge);return;
      case Boundary::terminal:result.terminalSpurs.insert(edge);return;
      case Boundary::mainline:result.mainlines.insert(edge);return;
      case Boundary::reject:block(edge,reason);return;
      case Boundary::link:
        E other=from==node?to:from;
        if(!within(other)){block(edge,"access_extent_limit");return;}
        result.links.insert(edge);
        if(visited.insert(other).second)q.push(other);
        return;
      }
    });
  }
  result.nodes=std::move(visited);
  result.closed=!rejected&&!result.mainlines.empty()&&!result.gates.empty();
  return result;
}
}

#pragma once
#include "portugal_local_toll_policy.hpp"
#include "portugal_device_exclusions.hpp"
#include <algorithm>
#include <string_view>

namespace atlas::portugal_local_policy {
// A reference is only one part of a surface-road proof. Parse every token:
// a local reference alongside an expressway, foreign or unknown code cannot
// silently discard the more restrictive identity.
inline bool publicReferences(std::string_view text,bool trunk=false) {
  if(text.empty()||text.size()>64)return false;
  while(true) {
    auto sep=text.find(';');
    auto ref=text.substr(0,sep);
    const auto prefix=ref.substr(0,2);
    const bool itinerary=trunk&&(prefix=="IC"||prefix=="IP");
    if(!itinerary&&prefix!="EN"&&prefix!="ER"&&prefix!="CM"&&prefix!="EM")return false;
    ref.remove_prefix(2);
    if(!ref.empty()&&ref.front()==' ')ref.remove_prefix(1);
    if(ref.empty()||ref.front()=='0')return false;
    bool suffix=false;
    unsigned digits=0;
    for(char c:ref) {
      if(c=='-'&&digits&&!suffix) {suffix=true;digits=0;}
      else if(c>='0'&&c<='9'&&digits<4)++digits;
      else return false;
    }
    if(!digits||(itinerary&&(suffix||digits>2)))return false;
    if(sep==text.npos)return true;
    text.remove_prefix(sep+1);
  }
}

template<std::size_t N>
inline bool outsideDisk(const std::array<Point,N> &points,Point centre,double radius) {
  if(!valid(centre)||!std::isfinite(radius)||radius<0.)return false;
  // Conservatively bound the full disk on the pinned mainland graph.
  for(const auto &p:points) {
    if(std::abs(p.lat-centre.lat)*110000.>radius||
       std::abs(p.lon-centre.lon)*80000.>radius)continue;
    if(distance(centre,p)<=radius)return false;
  }
  return true;
}

inline bool outsideDevices(Point centre,double radius) {
  return outsideDisk(collectionCandidates,centre,radius)&&
         outsideDisk(deviceExclusions,centre,radius);
}

// Only the observed station can explain a nearby cluster of lanes.
// Require the reviewed coordinate to lie on that lane's actual polyline.
inline std::optional<Point> gateWitness(const Graph &graph,const TollChargeBinding &gate) {
  const auto edge=graph.edge(gate.edge);
  if(edge.target!=gate.to||!edge.allows(Profile::drive))return {};
  auto a=graph.point(gate.from);
  std::vector<Point> line;
  graph.appendGeometry(edge,line);
  double remaining=gate.offsetMeters;
  for(const auto &b:line) {
    const auto length=distance(a,b);
    if(!std::isfinite(length))return {};
    if(length>0&&remaining<=length+.1) {
      const auto t=std::min(1.,remaining/length);
      const Point p{a.lat+t*(b.lat-a.lat),a.lon+t*(b.lon-a.lon)};
      if(valid(p)&&!outsideDisk(collectionCandidates,p,10.))return p;
      return {};
    }
    remaining-=length;
    a=b;
  }
  return {};
}

inline bool clearApproach(Point centre,double half,double margin,Point gate) {
  // Retain a hard exclusion even for the station itself. Coordinates from
  // IMT can be offset from the lane, and cannot grant passage.
  if(!outsideDisk(deviceExclusions,centre,150.+half+10.))return false;
  for(const auto &p:collectionCandidates) {
    const double radius=clearanceMeters+half+10.;
    if(std::abs(p.lat-centre.lat)*110000.>radius||
       std::abs(p.lon-centre.lon)*80000.>radius)continue;
    const auto d=distance(centre,p);
    if(d<=margin+half+10.||(d<=radius&&distance(gate,p)>60.))return false;
  }
  return true;
}

// Cover every segment, including the interior of a long curved way.
// No price or exemption is attached to a device coordinate.
inline bool separated(const Graph &graph,uint32_t from,const Edge &edge,
                      double margin,
                      Graph::TollRisk scope=Graph::TollRisk::motorwayOrToll,
                      std::optional<Point> gate=std::nullopt) {
  const auto origin=graph.point(from);
  std::vector<Point> line;
  graph.appendGeometry(edge,line);
  auto a=origin;
  double total=0;
  for(const auto &b:line) {
    const auto length=distance(a,b);
    if(!std::isfinite(length)||length>4000.)return false;
    total+=length;
    // A disk centred at the segment midpoint covers both endpoints and
    // the whole segment. Refine near risks to avoid bounding-box overlap.
    const auto clear=[&](Point mid,double half) {
      if(gate)return clearApproach(mid,half,margin,*gate);
      return outsideDevices(mid,margin+half+10.)&&
             !graph.nearPotentialTollInfrastructure(mid,252.+half,scope);
    };
    if(!clear({(a.lat+b.lat)/2,(a.lon+b.lon)/2},length*.51)) {
      const auto steps=1+int(length/30.);
      for(int j=0;j<steps;++j) {
        const double t=(j+.5)/steps;
        if(!clear({a.lat+t*(b.lat-a.lat),a.lon+t*(b.lon-a.lon)},length*.51/steps))return false;
      }
    }
    a=b;
  }
  return total>0&&std::abs(total-edge.distanceDm/10.)<=std::max(3.,total*.02);
}

inline bool surfaceCandidate(const Edge &edge,const Road &road) {
  const auto cls=(edge.attributes>>24)&127u;
  return edge.allows(Profile::drive)&&edge.allows(Profile::walk)&&
      ((cls>=3&&cls<=6)||cls==9)&&road.flags<=1&&road.destination.empty()&&
      edge.distanceDm>0&&edge.distanceDm<=40000&&
      (road.ref.empty()||publicReferences(road.ref));
}

// Positive evidence for a one-way segment. Require continuation on the same
// named road or a connection to another positively identified public street.
inline bool streetAnchor(const Graph &graph,uint32_t node,const Edge &current) {
  for(auto j=graph.offset(node);j<graph.offset(node+1);++j) {
    const auto other=graph.edge(j);
    if((other.geometry&0x1fffffff)==(current.geometry&0x1fffffff))continue;
    const auto r=graph.road(other.road);
    if(surfaceCandidate(other,r)&&
       (eligibleRoad(other,r,false)||eligiblePublicRoad(other,r,false)||
        (current.road==other.road&&!r.name.empty())))return true;
  }
  return false;
}

// Allow only a closed ring of pedestrian-accessible surface segments.
// In particular an EN/EM reference on the next arc is not a broken ring.
inline bool publicRing(const Graph &graph,uint32_t source,const Edge &edge) {
  uint32_t node=edge.target, length=edge.distanceDm;
  for(unsigned steps=1;steps<=48&&length<=5000;++steps) {
    if(node==source)return steps>=3;
    std::optional<Edge> next;
    for(auto j=graph.offset(node);j<graph.offset(node+1);++j) {
      const auto e=graph.edge(j);
      if(!e.allows(Profile::drive)||!(graph.roadFlags(e.road)&1))continue;
      if(next||!surfaceCandidate(e,graph.road(e.road)))return false;
      next=e;
    }
    if(!next)return false;
    length+=next->distanceDm;
    node=next->target;
  }
  return false;
}

inline bool trunkCandidate(const Edge &edge,const Road &road) {
  return edge.allows(Profile::drive)&&((edge.attributes>>24)&127u)==2&&
      edge.distanceDm&&edge.distanceDm<=40000&&road.flags==0&&road.destination.empty()&&
      publicReferences(road.ref,true)&&road.name.find("Ponte")==std::string::npos&&
      road.name.find("Autoestrada")==std::string::npos;
}

// Require physical two-way geometry or a continuation on the very same
// referenced way. Do not treat arbitrary IC/IP aliases as free motorways.
inline bool verifiedTrunk(const Graph &graph,uint32_t from,const Edge &edge,const Road &road) {
  if(!trunkCandidate(edge,road))return false;
  const auto continues=[&](uint32_t node){
    for(auto j=graph.offset(node);j<graph.offset(node+1);++j) {
      const auto next=graph.edge(j);
      const auto other=graph.road(next.road);
      if(other.ref==road.ref&&trunkCandidate(next,other)&&
         ((next.geometry&0x1fffffff)!=(edge.geometry&0x1fffffff)||
          reverseOf(edge,next,from)))return true;
    }
    return false;
  };
  return (continues(edge.target)||continues(from))&&separated(graph,from,edge,clearanceMeters);
}

inline bool verifiedStreet(const Graph &graph,uint32_t from,const Edge &edge,const Road &road) {
  if(!surfaceCandidate(edge,road))return false;
  const auto cls=(edge.attributes>>24)&127u;
  const bool numbered=!road.ref.empty();
  const bool identified=numbered||eligibleRoad(edge,road,false)||eligiblePublicRoad(edge,road,false);
  const bool topology=road.flags?publicRing(graph,from,edge):localTopology(graph,from,edge,road);
  if(!topology) {
    if(road.flags||cls==9||edge.distanceDm>5000)return false;
    if(!identified&&(road.name.empty()?edge.distanceDm>1500:cls<4))return false;
    if(!streetAnchor(graph,edge.target,edge)&&!streetAnchor(graph,from,edge))return false;
  }
  if(cls==9&&!numbered&&road.name.empty()&&!streetAnchor(graph,edge.target,edge)&&
      !streetAnchor(graph,from,edge))return false;
  // A separately mapped two-way street can run beside a motorway.
  // Require distinct endpoints from all motorway/ramp geometry (incoming
  // and outgoing), plus the full clearance to flagged roads and devices.
  const bool isolated=topology&&!road.flags&&identified&&cls<=6&&
                      !graph.touchesMotorway(from,edge.target);
  return separated(graph,from,edge,identified?clearanceMeters:1000.,
      isolated?Graph::TollRisk::flagged:Graph::TollRisk::motorwayOrToll);
}

// Connect two surface roads or a surface road and the exterior of an
// observed ticket. Never chain proofs. Anchors are per traversal, not ID.
enum class Evidence : uint8_t { reviewed, unknown, candidate, surface, entry, exit, connector };

inline bool accessPattern(Evidence left,Evidence right,bool ticketsComplete) {
  return (left==Evidence::surface&&right==Evidence::surface)||
         (ticketsComplete&&((left==Evidence::exit&&right==Evidence::surface)||
                           (left==Evidence::surface&&right==Evidence::entry)));
}

inline bool connectorPiece(const Edge &edge,const Road &road,bool atStation) {
  const auto cls=(edge.attributes>>24)&127u;
  if(!edge.allows(Profile::drive)||!edge.distanceDm||road.flags>3)return false;
  if(road.flags==2) {
    // At a plaza the immediately adjoining approach can be a motorway
    // ramp. Never extend this to the mainline or a signed through road.
    if(cls<1||cls>5||(!atStation&&cls==1))return false;
    if(!road.ref.empty()&&!publicReferences(road.ref))return false;
    if(atStation)return !road.destination.empty();
    for(std::size_t i=0;i<road.destination.size();++i) {
      if(road.destination[i]!='A')continue;
      auto j=road.destination.find_first_not_of(' ',i+1);
      if(j!=std::string::npos&&road.destination[j]>='0'&&road.destination[j]<='9')return false;
    }
    return true;
  }
  if(trunkCandidate(edge,road))return true;
  return surfaceCandidate(edge,road)&&!road.flags;
}

using Crossings = std::unordered_map<uint32_t,std::vector<TollChargeBinding>>;

inline bool connector(const Graph &graph,const Crossings &crossings,
                      const std::vector<TollEdgeTraversal> &legs,
                      std::size_t begin,std::size_t end,Evidence left,Evidence right) {
  const bool entering=right==Evidence::entry,leaving=left==Evidence::exit;
  const bool station=entering||leaving;
  if(!begin||end<=begin||end>=legs.size()||end-begin>32)return false;
  std::optional<Point> witness;
  if(station) {
    const auto &gates=crossings.at(legs[entering?end:begin-1].edge);
    if(gates.size()!=1)return false;
    witness=gateWitness(graph,gates.front());
    if(!witness)return false;
  }
  std::unordered_set<uint32_t> seen;
  uint32_t length=0;
  bool link=false;
  for(std::size_t i=begin-1;i<=end;++i) {
    const auto &leg=legs[i];
    if(!seen.insert(leg.from).second||leg.from>=graph.nodeCount()||
       leg.edge<graph.offset(leg.from)||leg.edge>=graph.offset(leg.from+1))return false;
    const auto e=graph.edge(leg.edge);
    if(!e.allows(Profile::drive)||e.target!=leg.to||leg.beginMeters!=0||
       std::abs(leg.endMeters-e.distanceDm/10.)>.000001)return false;
    if(i>=begin) {
      const auto &prev=legs[i-1];
      if(prev.to!=leg.from||!graph.turnAllowed(leg.from,graph.edge(prev.edge).road,
                                             e.road,prev.from,leg.to))return false;
    }
    const auto r=graph.road(e.road);
    if(i<begin||i==end) {
      if((i<begin?left:right)==Evidence::surface&&
         !surfaceCandidate(e,r)&&!trunkCandidate(e,r))return false;
      continue;
    }
    if(leg.tolled||!connectorPiece(e,r,station))return false;
    if(e.distanceDm>(station?12000u:7500u)-length)return false;
    length+=e.distanceDm;
    const bool ramp=r.flags==2;
    if(station) {
      // Only a contiguous block of signed links touching the actual
      // entrance/exit, bounded on its other side by a public road.
      if((entering&&link&&!ramp)||(leaving&&i>begin&&ramp&&!link))return false;
      if((entering&&i+1==end)||(leaving&&i==begin)) {
        if(!ramp)return false;
      }
      if(!ramp&&r.ref.empty())return false;
      if(!separated(graph,leg.from,e,ramp?45.:150.,Graph::TollRisk::all,witness))return false;
    } else if(!separated(graph,leg.from,e,clearanceMeters))return false;
    link=ramp;
  }
  return !seen.count(legs[end].to);
}

inline void closeExteriorGaps(const Graph &graph,const Crossings &crossings,
                              const std::vector<TollEdgeTraversal> &legs,
                              std::vector<Evidence> &proof,bool ticketsComplete) {
  for(std::size_t i=0;i<legs.size();) {
    if(proof[i]!=Evidence::candidate){++i;continue;}
    const auto start=i;
    while(i<legs.size()&&proof[i]==Evidence::candidate)++i;
    if(start==0||i==legs.size()||!accessPattern(proof[start-1],proof[i],ticketsComplete))continue;
    try {
      if(connector(graph,crossings,legs,start,i,proof[start-1],proof[i]))
        std::fill(proof.begin()+start,proof.begin()+i,Evidence::connector);
    } catch(const std::exception&) {
      // Missing shape or invalid topology: the whole interval stays unknown.
    }
  }
}
} // namespace atlas::portugal_local_policy

// Offline, host-only national ticket association. No change to Android runtime.
#include "atlas/core.hpp"
#ifdef ATLAS_TICKET_BATCH
#include "ticket_association_batch.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <queue>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using atlas::Point;
using Id=uint64_t;
using EdgeId=uint32_t;
using Cell=uint64_t;
constexpr double pi=3.14159265358979323846, cell=.002;
struct XY { double x,y; };
struct Projection { double dist,along; size_t segment; double t; };
struct Witness { double begin,end,tolerance,deviation; };
using Line=std::vector<XY>;
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static XY project(Point p,Point origin){
  return {(p.lon-origin.lon)*111320*std::cos(origin.lat*pi/180),(p.lat-origin.lat)*111320};
}
static Line project(const std::vector<Point>& points,Point origin){
  Line v;v.reserve(points.size());for(auto p:points)v.push_back(project(p,origin));return v;
}
static double norm(XY a,XY b){return std::hypot(a.x-b.x,a.y-b.y);}
static bool eq(Point a,Point b){return a.lat==b.lat&&a.lon==b.lon;}
static bool quantizedEq(Point a,Point b){return float(a.lat)==float(b.lat)&&float(a.lon)==float(b.lon);}
static double segmentDistance(XY p,XY a,XY b){
  const double dx=b.x-a.x,dy=b.y-a.y,d=dx*dx+dy*dy;
  const double t=d?std::clamp(((p.x-a.x)*dx+(p.y-a.y)*dy)/d,0.,1.):0.;
  return norm(p,{a.x+t*dx,a.y+t*dy});
}
static double lineDistance(XY p,const Line& line){
  double d=std::numeric_limits<double>::infinity();
  for(size_t i=1;i<line.size();++i)d=std::min(d,segmentDistance(p,line[i-1],line[i]));
  if(line.size()==1)d=norm(p,line.front());
  return d;
}
static std::pair<std::vector<Projection>,double> projections(XY p,const Line& l){
  std::vector<Projection> out;double along=0;
  for(size_t i=1;i<l.size();++i){
    const auto a=l[i-1],b=l[i];double dx=b.x-a.x,dy=b.y-a.y,s=dx*dx+dy*dy;
    if(!s)continue;
    double len=std::sqrt(s),t=std::clamp(((p.x-a.x)*dx+(p.y-a.y)*dy)/s,0.,1.);
    out.push_back({norm(p,{a.x+t*dx,a.y+t*dy}),along+t*len,i-1,t});along+=len;
  }
  std::sort(out.begin(),out.end(),[](auto a,auto b){return a.dist<b.dist||(a.dist==b.dist&&a.along<b.along);});
  return {out,along};
}
static bool covered(XY a,XY b,const Line& l,double tol,int& budget,unsigned depth=0){
  if(--budget<0)return false;
  for(size_t i=1;i<l.size();++i)
    if(segmentDistance(a,l[i-1],l[i])<=tol&&segmentDistance(b,l[i-1],l[i])<=tol)return true;
  if(depth>=24)return false;
  XY mid{(a.x+b.x)/2,(a.y+b.y)/2};
  return lineDistance(mid,l)<=tol&&covered(a,mid,l,tol,budget,depth+1)&&covered(mid,b,l,tol,budget,depth+1);
}
static std::vector<double> cumulative(const Line& line){
  std::vector<double> v{0};for(size_t i=1;i<line.size();++i)v.push_back(v.back()+norm(line[i-1],line[i]));return v;
}
static std::optional<Witness> clipped(std::vector<Point> g,std::vector<Point> s,double tol){
  if(tol<0||tol>4||!std::isfinite(tol))return {};
  g.erase(std::unique(g.begin(),g.end(),eq),g.end());s.erase(std::unique(s.begin(),s.end(),eq),s.end());
  if(g.size()<2||s.size()<2)return {};
  const auto gg=project(g,g.front()),ss=project(s,g.front());const bool loop=eq(s.front(),s.back());
  std::vector<double> progress;double total=0,extra=0;
  for(auto p:gg){
    auto [c,len]=projections(p,ss);total=len;
    if(c.empty()||c.front().dist>tol)return {};
    const auto best=c.front();
    for(size_t j=1;j<c.size();++j){
      const double delta=std::abs(c[j].along-best.along);
      if(std::abs(c[j].dist-best.dist)<.005&&(loop?std::min(delta,std::abs(delta-total)):delta)>.1)return {};
    }
    double v=best.along;
    if(loop&&!progress.empty()&&v+extra<progress.back()-total/2)extra+=total;
    v+=extra;
    if(!progress.empty()&&v<progress.back()-.10)return {};
    progress.push_back(v);
  }
  double begin=progress.front(),end=progress.back();
  if(end-begin<.01||end-begin>total+.1)return {};
  auto cs=cumulative(ss);
  const auto at=[&](double v){
    if(v>total)v-=total;
    auto i=std::upper_bound(cs.begin(),cs.end(),v)-cs.begin();
    size_t j=std::min(ss.size()-2,size_t(i?i-1:0));
    double len=cs[j+1]-cs[j],t=len?(v-cs[j])/len:0;
    return XY{ss[j].x+t*(ss[j+1].x-ss[j].x),ss[j].y+t*(ss[j+1].y-ss[j].y)};
  };
  Line path{at(begin)};
  for(unsigned lap=0;lap<=(loop?1u:0u);++lap)
    for(size_t j=0;j<ss.size();++j)if(begin<cs[j]+lap*total&&cs[j]+lap*total<end)path.push_back(ss[j]);
  path.push_back(at(end));
  int budget=20000;double deviation=0;
  for(auto pair:{std::make_pair(&gg,static_cast<const Line*>(&path)),std::make_pair(static_cast<const Line*>(&path),&gg)})
    for(size_t i=1;i<pair.first->size();++i){
      auto a=(*pair.first)[i-1],b=(*pair.first)[i];
      if(!covered(a,b,*pair.second,tol,budget))return {};
      deviation=std::max({deviation,lineDistance(a,*pair.second),lineDistance(b,*pair.second)});
    }
  return Witness{begin,end,tol,deviation};
}
static double quantization(Point p){
  auto ulp=[](double v){float f=float(std::abs(v));return double(std::nextafter(f,std::numeric_limits<float>::infinity()))-std::abs(v);};
  return std::hypot(ulp(p.lat)*111320,ulp(p.lon)*111320*std::cos(p.lat*pi/180))/2;
}
struct Way { Id id;unsigned version;std::vector<Point> points;std::vector<Id> gates; };
static std::optional<double> gateOffset(const std::vector<Point>& g,const Way& w,size_t j,const Witness& witness,double length){
  auto raw=w.points[j];
  if(quantizedEq(raw,g.back()))return {};
  if(quantizedEq(raw,g.front()))return 0.;
  const auto source=project(w.points,g.front()),rendered=project(g,g.front());
  auto cs=cumulative(source);double along=cs[j];
  if(!(witness.begin<=along&&along<witness.end))return {};
  auto [pos,total]=projections(source[j],rendered);
  if(pos.empty()||total<=0||pos.front().dist>witness.tolerance)return {};
  for(size_t i=1;i<pos.size();++i)
    if(std::abs(pos[i].dist-pos.front().dist)<.005&&std::abs(pos[i].along-pos.front().along)>.1)return {};
  return pos.front().along/total*length;
}
static Cell key(int a,int b){return (uint64_t(uint32_t(a))<<32)|uint32_t(b);}
static Cell tile(Point p){return key(int(std::floor(p.lat/cell)),int(std::floor(p.lon/cell)));}
template<class F>static void tiles(Point lo,Point hi,F f){
  int x0=int(std::floor(lo.lat/cell)),x1=int(std::floor(hi.lat/cell)),y0=int(std::floor(lo.lon/cell)),y1=int(std::floor(hi.lon/cell));
  require(int64_t(x1-x0+1)*(y1-y0+1)<=1000000,"Oversized spatial query");
  for(int x=x0;x<=x1;++x)for(int y=y0;y<=y1;++y)f(key(x,y));
}
static std::string quoted(const std::string& s){return atlas::jsonString(s);}
static void geometry(const atlas::Graph& graph,std::istream& in,std::ostream& out){
  std::map<Id,Point> gates;std::vector<Way> ways;
  std::unordered_map<Cell,std::vector<Id>> gateGrid;
  std::unordered_map<Cell,std::vector<size_t>> wayGrid;
  char kind;
  while(in>>kind){
    if(kind=='G'){Id id;Point p;require(bool(in>>id>>p.lat>>p.lon)&&atlas::valid(p)&&id,"Invalid gate");require(gates.emplace(id,p).second,"Duplicate gate");gateGrid[tile(p)].push_back(id);}
    else if(kind=='W'){
      Way w;size_t n;require(bool(in>>w.id>>w.version>>n)&&n>=2&&n<=100000,"Invalid way");
      Point lo{90,180},hi{-90,-180};
      for(size_t i=0;i<n;++i){Point p;Id gate;require(bool(in>>p.lat>>p.lon>>gate)&&atlas::valid(p),"Invalid source point");
        require(!gate||gates.count(gate),"Unknown source gate");w.points.push_back(p);w.gates.push_back(gate);
        lo.lat=std::min(lo.lat,p.lat);lo.lon=std::min(lo.lon,p.lon);hi.lat=std::max(hi.lat,p.lat);hi.lon=std::max(hi.lon,p.lon);}
      lo.lat-=.00006;lo.lon-=.00008;hi.lat+=.00006;hi.lon+=.00008;
      tiles(lo,hi,[&](Cell t){wayGrid[t].push_back(ways.size());});ways.push_back(std::move(w));
    }else throw std::runtime_error("Invalid geometry input");
  }
  require(in.eof()&&!gates.empty()&&!ways.empty(),"Incomplete geometry input");
  out<<std::setprecision(17);
  std::vector<Point> shape;std::vector<Id> nearby;size_t examined=0;
  for(uint32_t a=0;a<graph.nodeCount();++a){
    const auto p=graph.point(a);const auto startWays=wayGrid.find(tile(p));
    for(auto i=graph.offset(a),end=graph.offset(a+1);i<end;++i){
      const auto e=graph.edge(i);if(!e.allows(atlas::Profile::drive))continue;
      double length=e.distanceDm/10.,radius=length+50,dy=radius/110000,dx=radius/(110000*std::max(.1,std::cos((std::abs(p.lat)+dy)*pi/180)));
      nearby.clear();
      tiles({p.lat-dy,p.lon-dx},{p.lat+dy,p.lon+dx},[&](Cell t){auto it=gateGrid.find(t);if(it!=gateGrid.end())nearby.insert(nearby.end(),it->second.begin(),it->second.end());});
      const auto endWays=wayGrid.find(tile(graph.point(e.target)));
      bool possible=startWays!=wayGrid.end()&&endWays!=wayGrid.end();
      if(nearby.empty()&&!possible)continue;
      shape.clear();shape.push_back(p);graph.appendGeometry(e,shape);++examined;
      const auto line=project(shape,p);
      for(auto n:nearby)if(lineDistance(project(gates.at(n),p),line)<=35)
        out<<"{\"kind\":\"near\",\"node\":"<<n<<",\"edge\":"<<i<<"}\n";
      if(!possible)continue;
      double tol=2;for(auto q:shape)tol=std::max(tol,2+2*quantization(q));
      for(auto widx:startWays->second){
        if(!std::binary_search(endWays->second.begin(),endWays->second.end(),widx))continue;
        const auto& w=ways[widx];auto proof=clipped(shape,w.points,tol);if(!proof)continue;
        for(size_t j=0;j<w.gates.size();++j){
          if(!w.gates[j])continue;
          auto offset=gateOffset(shape,w,j,*proof,length);if(!offset)continue;
          out<<"{\"kind\":\"match\",\"node\":"<<w.gates[j]<<",\"edge\":"<<i
             <<",\"fromNode\":"<<a<<",\"toNode\":"<<e.target<<",\"lengthMeters\":"<<length
             <<",\"offsetMeters\":"<<*offset<<",\"sourceWay\":"<<w.id<<",\"sourceVersion\":"<<w.version
             <<",\"ref\":"<<quoted(graph.road(e.road).ref)<<",\"witness\":{\"beginMeters\":"<<proof->begin
             <<",\"endMeters\":"<<proof->end<<",\"continuousBoundMeters\":"<<proof->tolerance
             <<",\"maxVertexDeviationMeters\":"<<proof->deviation<<",\"reversed\":false}}\n";
        }
      }
    }
  }
  std::cerr<<"C++ geometry examined "<<examined<<" candidate edges\n";
}
class Components {
  std::vector<int32_t> parent;
public:
  explicit Components(size_t n):parent(n,-1){require(n<=size_t(INT32_MAX),"Too many graph nodes");}
  uint32_t root(uint32_t a){while(parent.at(a)>=0){auto b=uint32_t(parent[a]);if(parent[b]>=0)parent[a]=parent[b];a=b;}return a;}
  void unite(uint32_t a,uint32_t b){a=root(a);b=root(b);if(a==b)return;if(parent[a]>parent[b])std::swap(a,b);parent[a]+=parent[b];parent[b]=int32_t(a);}
};
struct State{std::set<std::string> labels;std::set<EdgeId> unknown;bool entry=false,exit=false;
  bool closed() const{return labels.size()==1&&!labels.count("outside")&&entry&&exit&&unknown.empty();}};
// Iterative Tarjan: no recursive stack on the national graph. The
// caller supplies the edge cuts and active weak components. The result
// is diagnostic only; node reachability does not model turn restrictions.
static constexpr uint32_t noScc=UINT32_MAX;
template<class Active,class Begin,class End,class Target>
static std::vector<uint32_t> directedScc(uint32_t n,Active active,Begin begin,End end,Target target){
  std::vector<uint32_t> index(n,noScc),low(n,0),component(n,noScc),stack;
  struct Frame{uint32_t node,next,end;};
  std::vector<Frame> dfs;
  uint32_t sequence=0;
  auto discover=[&](uint32_t a){
    index[a]=low[a]=sequence++;stack.push_back(a);
    dfs.push_back({a,begin(a),end(a)});
  };
  for(uint32_t a=0;a<n;++a){
    if(!active(a)||index[a]!=noScc)continue;
    discover(a);
    while(!dfs.empty()){
      auto& f=dfs.back();auto v=f.node;
      if(f.next<f.end){
        auto e=f.next++;auto w=target(e);
        if(w==noScc||!active(w))continue;
        if(index[w]==noScc){discover(w);continue;}
        if(component[w]==noScc)low[v]=std::min(low[v],index[w]);
        continue;
      }
      if(low[v]==index[v]){
        for(;;){auto w=stack.back();stack.pop_back();component[w]=v;if(w==v)break;}
      }
      dfs.pop_back();
      if(!dfs.empty()){auto p=dfs.back().node;low[p]=std::min(low[p],low[v]);}
    }
  }
  return component;
}
struct Anchor{EdgeId edge;uint32_t a,b;double start,end;std::string network;};
static std::pair<std::string,std::string> ticket(const std::string& s){
  auto a=s.find(':'),b=s.find(':',a==std::string::npos?0:a+1);
  if(a==std::string::npos||b==std::string::npos||s.find(':',b+1)!=std::string::npos)return {};
  auto role=s.substr(0,a);if(role!="entry"&&role!="exit")return {};
  return {role,s.substr(a+1,b-a-1)};
}
static void topology(const atlas::Graph& graph,std::istream& in,std::ostream& out){
  std::map<EdgeId,std::vector<std::string>> events;
  std::unordered_set<EdgeId> unknown,coveredEdges;std::vector<Anchor> anchors;std::set<uint32_t> queries;
  char kind;
  while(in>>kind){
    EdgeId e;require(bool(in>>e),"Invalid topology input");
    if(kind=='Q'){require(e<graph.nodeCount(),"Invalid query node");queries.insert(e);continue;}
    require(e<graph.edgeCount(),"Invalid edge");
    if(kind=='B'){size_t n;require(bool(in>>n)&&n>0&&n<=100,"Invalid event count");auto& v=events[e];require(v.empty(),"Duplicate event edge");while(n--){std::string s;require(bool(in>>s),"Missing event");v.push_back(s);}}
    else if(kind=='U')unknown.insert(e);
    else if(kind=='C')coveredEdges.insert(e);
    else if(kind=='A'){
      Anchor a{e,0,0,0,0,{}};require(bool(in>>a.a>>a.b>>a.start>>a.end>>a.network),"Invalid anchor");
      require(a.a<graph.nodeCount()&&a.b<graph.nodeCount()&&a.start>=0&&a.end>a.start&&std::isfinite(a.end),"Invalid anchor interval");anchors.push_back(a);
    }else throw std::runtime_error("Invalid topology kind");
  }
  require(in.eof(),"Incomplete topology input");
  for(auto& a:anchors){
    auto e=graph.edge(a.edge);double length=e.distanceDm/10.;
    require(a.edge>=graph.offset(a.a)&&a.edge<graph.offset(a.a+1)&&e.target==a.b&&a.end<=length+1e-6,"Anchor does not match graph");
    if(!events.count(a.edge)&&(a.start>1e-6||a.end<length-1e-6))unknown.insert(a.edge);
  }
  Components d(graph.nodeCount());
  std::map<EdgeId,std::pair<uint32_t,uint32_t>> cuts;
  for(uint32_t a=0;a<graph.nodeCount();++a)for(auto i=graph.offset(a),end=graph.offset(a+1);i<end;++i){
    auto e=graph.edge(i);if(!e.allows(atlas::Profile::drive))continue;
    if(unknown.count(i)||events.count(i))cuts.emplace(i,std::make_pair(a,e.target));else d.unite(a,e.target);
  }
  std::map<uint32_t,State> states;
  std::map<uint32_t,std::set<std::string>> labelSeeds;
  auto mark=[&](uint32_t n,const std::string& label){states[d.root(n)].labels.insert(label);labelSeeds[n].insert(label);};
  for(auto a:anchors){
    double length=graph.edge(a.edge).distanceDm/10.;
    bool exteriorAtStart=false,exteriorAtEnd=false;
    // An interval beginning at a zero-offset entry does not make the
    // upstream vertex paid: the half-open crossing owns that boundary.
    // The corresponding exit-side rule applies at the other endpoint.
    // Only the same unambiguous ticket network can suppress this label.
    auto ev=events.find(a.edge);
    if(ev!=events.end()&&ev->second.size()==1&&!unknown.count(a.edge)){
      auto [role,network]=ticket(ev->second.front());
      if(network==a.network){exteriorAtStart=role=="entry";exteriorAtEnd=role=="exit";}
    }
    if(a.start<=1e-6&&!exteriorAtStart)mark(a.a,a.network);
    if(a.end>=length-1e-6&&!exteriorAtEnd)mark(a.b,a.network);
  }
  for(const auto& [e,v]:events){
    require(cuts.count(e),"Reviewed event absent from drive graph");auto [a,b]=cuts.at(e);
    auto [role,network]=ticket(v.front());
    if(v.size()!=1||role.empty()||network.empty()){
      states[d.root(a)].unknown.insert(e);states[d.root(b)].unknown.insert(e);continue;
    }
    if(role=="entry"){mark(a,"outside");mark(b,network);states[d.root(b)].entry=true;}
    else{mark(a,network);mark(b,"outside");states[d.root(a)].exit=true;}
  }
  for(auto e:unknown){auto it=cuts.find(e);if(it!=cuts.end()){states[d.root(it->second.first)].unknown.insert(e);states[d.root(it->second.second)].unknown.insert(e);}}
  // Decompose conflicting weak components after cutting collection
  // boundaries. Report the label-bearing SCCs and actual connecting
  // edges, without changing the existing conservative closure criterion.
  std::set<uint32_t> conflictedRoots;
  for(const auto& [r,s]:states)if(s.labels.size()>1)conflictedRoots.insert(r);
  if(!conflictedRoots.empty()){
    const auto n=graph.nodeCount();
    std::vector<uint32_t> weak(n,noScc);
    for(uint32_t a=0;a<n;++a){auto r=d.root(a);if(conflictedRoots.count(r))weak[a]=r;}
    auto scc=directedScc(n,[&](uint32_t a){return weak[a]!=noScc;},
      [&](uint32_t a){return graph.offset(a);},[&](uint32_t a){return graph.offset(a+1);},
      [&](uint32_t i)->uint32_t{auto e=graph.edge(i);return e.allows(atlas::Profile::drive)&&!cuts.count(i)?e.target:noScc;});
    struct Diagnostic{size_t count=0,nodes=0,bridges=0;std::vector<EdgeId> samples;};
    std::map<uint32_t,Diagnostic> diagnostics;
    std::map<uint32_t,std::map<uint32_t,std::set<std::string>>> seedLabels;
    for(const auto& [a,labels]:labelSeeds)if(weak[a]!=noScc){
      auto& dest=seedLabels[weak[a]][scc[a]];dest.insert(labels.begin(),labels.end());
    }
    for(uint32_t a=0;a<n;++a)if(weak[a]!=noScc){
      auto& info=diagnostics[weak[a]];++info.nodes;
      if(scc[a]==a)++info.count;
      for(auto i=graph.offset(a);i<graph.offset(a+1);++i){
        auto e=graph.edge(i);
        if(!e.allows(atlas::Profile::drive)||cuts.count(i)||weak[e.target]!=weak[a]||scc[a]==scc[e.target])continue;
        ++info.bridges;if(info.samples.size()<40)info.samples.push_back(i);
      }
    }
    for(const auto& [r,info]:diagnostics){
      out<<"{\"kind\":\"conflictScc\",\"component\":"<<r<<",\"nodes\":"<<info.nodes
         <<",\"sccCount\":"<<info.count<<",\"crossSccEdges\":"<<info.bridges<<",\"sampleCrossSccEdges\":[";
      bool comma=false;for(auto e:info.samples){if(comma)out<<',';comma=true;out<<e;}
      out<<"],\"labelledSccs\":[";comma=false;
      for(const auto& [id,labels]:seedLabels[r]){
        if(comma)out<<',';comma=true;
        out<<"{\"id\":"<<id<<",\"states\":[";bool sep=false;
        for(const auto& label:labels){if(sep)out<<',';sep=true;out<<quoted(label);}
        out<<"]}";
      }
      out<<"],\"diagnosticOnly\":true,\"turnRestrictionsEvaluated\":false}\n";
    }
  }
  // Multi-source directed BFS: every certified interior must be reachable
  // from a reviewed entry and able to reach a reviewed exit. Weak closure
  // alone cannot establish this property. Reverse traversal uses a compact
  // adjacency index restricted to provisionally closed components.
  std::vector<uint8_t> reach(graph.nodeCount(),0);
  std::vector<uint32_t> reverseOffsets(size_t(graph.nodeCount())+1,0);
  auto interior=[&](uint32_t a,EdgeId i){
    auto e=graph.edge(i);auto r=d.root(a);auto it=states.find(r);
    return e.allows(atlas::Profile::drive)&&!cuts.count(i)&&
      it!=states.end()&&it->second.closed()&&d.root(e.target)==r;
  };
  for(uint32_t a=0;a<graph.nodeCount();++a)
    for(auto i=graph.offset(a);i<graph.offset(a+1);++i)
      if(interior(a,i))++reverseOffsets[size_t(graph.edge(i).target)+1];
  for(size_t i=1;i<reverseOffsets.size();++i)reverseOffsets[i]+=reverseOffsets[i-1];
  std::vector<uint32_t> reverseNodes(reverseOffsets.back());
  auto cursor=reverseOffsets;
  for(uint32_t a=0;a<graph.nodeCount();++a)
    for(auto i=graph.offset(a);i<graph.offset(a+1);++i)
      if(interior(a,i))reverseNodes[cursor[graph.edge(i).target]++]=a;
  std::queue<uint32_t> forward;
  std::vector<uint32_t> backward;
  for(const auto& [e,v]:events){
    if(v.size()!=1||unknown.count(e))continue;
    auto [role,network]=ticket(v.front());auto [a,b]=cuts.at(e);
    auto n=role=="entry"?b:a;auto it=states.find(d.root(n));
    if(it==states.end()||!it->second.closed()||!it->second.labels.count(network))continue;
    if(role=="entry"&&!(reach[n]&1)){reach[n]|=1;forward.push(n);}
    if(role=="exit"&&!(reach[n]&2)){reach[n]|=2;backward.push_back(n);}
  }
  while(!forward.empty()){
    auto a=forward.front();forward.pop();
    for(auto i=graph.offset(a);i<graph.offset(a+1);++i){
      if(!interior(a,i))continue;auto b=graph.edge(i).target;
      if(!(reach[b]&1)){reach[b]|=1;forward.push(b);}
    }
  }
  // Iterative reverse DFS avoids recursion on the national graph.
  while(!backward.empty()){
    auto b=backward.back();backward.pop_back();
    for(auto i=reverseOffsets[b];i<reverseOffsets[size_t(b)+1];++i){
      auto a=reverseNodes[i];if(!(reach[a]&2)){reach[a]|=2;backward.push_back(a);}
    }
  }
  size_t directedRejected=0;
  for(uint32_t a=0;a<graph.nodeCount();++a){
    for(auto i=graph.offset(a);i<graph.offset(a+1);++i){
      if(interior(a,i)&&(!(reach[a]&1)||!(reach[graph.edge(i).target]&2)))++directedRejected;
    }
  }
  std::cerr<<"Directed reachability rejected "<<directedRejected<<" interior edges\n";
  for(const auto& [r,s]:states){
    if(s.labels.empty())continue;
    out<<"{\"kind\":\"component\",\"id\":"<<r<<",\"states\":[";bool comma=false;
    for(const auto& label:s.labels){if(comma)out<<',';comma=true;out<<quoted(label);}
    out<<"],\"closed\":"<<(s.closed()?"true":"false")<<",\"unknownBoundaries\":[";comma=false;
    for(auto e:s.unknown){if(comma)out<<',';comma=true;out<<e;}out<<"]}\n";
  }
  for(auto n:queries)out<<"{\"kind\":\"root\",\"node\":"<<n<<",\"root\":"<<d.root(n)<<"}\n";
  out<<std::setprecision(17);
  for(uint32_t a=0;a<graph.nodeCount();++a){
    auto r=d.root(a);auto it=states.find(r);if(it==states.end()||!it->second.closed())continue;
    for(auto i=graph.offset(a),end=graph.offset(a+1);i<end;++i){
      auto e=graph.edge(i);
      if(!e.allows(atlas::Profile::drive)||coveredEdges.count(i)||events.count(i)||unknown.count(i)||d.root(e.target)!=r||!(reach[a]&1)||!(reach[e.target]&2))continue;
      out<<"{\"kind\":\"interior\",\"edge\":"<<i<<",\"fromNode\":"<<a<<",\"toNode\":"<<e.target
         <<",\"lengthMeters\":"<<e.distanceDm/10.<<",\"network\":"<<quoted(*it->second.labels.begin())<<",\"component\":"<<r<<"}\n";
    }
  }
  out<<"{\"kind\":\"summary\",\"unknownBoundaryEdges\":"<<unknown.size()<<"}\n";
}
// Local directed searches are independent of global network closure.
// Reverse adjacency is built once, then reused for every physical collection.
struct Incoming{uint32_t edge,source;};
struct LocalSide{
  std::set<std::string> mainlines;
  bool outside=false,blocked=false,truncated=false;
  bool paidOnly=true;
  std::set<uint32_t> mainlineNodes;
  std::set<std::string> outsideRefs;
};
static std::set<std::string> motorwayRefs(const std::string& ref){
  std::set<std::string> out;
  static const std::regex pattern(R"((?:^|[;,/ ])A\s*([0-9]+)(?:$|[;,/ ]))");
  for(auto i=std::sregex_iterator(ref.begin(),ref.end(),pattern);i!=std::sregex_iterator();++i)
    out.insert("A"+(*i)[1].str());
  return out;
}
static std::string localRole(const LocalSide& before,const LocalSide& after){
  const auto main=[](const LocalSide& s){return s.mainlines.size()==1&&!s.outside&&!s.truncated&&s.paidOnly;};
  const auto local=[](const LocalSide& s){return s.outside&&s.mainlines.empty()&&!s.truncated;};
  if(local(before)&&main(after))return "entry";
  if(main(before)&&local(after))return "exit";
  return "";
}
static void localStations(const atlas::Graph& graph,std::istream& in,std::ostream& out){
  std::set<EdgeId> cuts;struct Query{Id node;EdgeId edge;uint32_t from,to;bool extended=false;};std::vector<Query> queries;
  char kind;
  while(in>>kind){
    if(kind=='B'){EdgeId e;require(bool(in>>e)&&e<graph.edgeCount(),"Invalid collection cut");cuts.insert(e);}
    else if(kind=='S'||kind=='R'){
      Query q;q.extended=kind=='R';require(bool(in>>q.node>>q.edge>>q.from>>q.to)&&q.edge<graph.edgeCount()&&
         q.from<graph.nodeCount()&&q.to<graph.nodeCount(),"Invalid station query");
      require(q.edge>=graph.offset(q.from)&&q.edge<graph.offset(q.from+1)&&
         graph.edge(q.edge).target==q.to,"Station query does not match graph");queries.push_back(q);cuts.insert(q.edge);
    }else throw std::runtime_error("Invalid station input");
  }
  require(in.eof(),"Incomplete station input");
  const auto n=graph.nodeCount();
  std::vector<uint32_t> offsets(size_t(n)+1,0);
  for(uint32_t a=0;a<n;++a)for(auto i=graph.offset(a),end=graph.offset(a+1);i<end;++i){
    auto e=graph.edge(i);if(e.allows(atlas::Profile::drive))++offsets.at(size_t(e.target)+1);
  }
  for(size_t i=1;i<offsets.size();++i)offsets[i]+=offsets[i-1];
  std::vector<Incoming> incoming(offsets.back());auto cursor=offsets;
  for(uint32_t a=0;a<n;++a)for(auto i=graph.offset(a),end=graph.offset(a+1);i<end;++i){
    auto e=graph.edge(i);if(e.allows(atlas::Profile::drive))incoming.at(cursor[e.target]++)={i,a};
  }
  auto trace=[&](uint32_t start,bool reverse,bool extended){
    LocalSide result;
    using Item=std::pair<double,uint32_t>;
    std::priority_queue<Item,std::vector<Item>,std::greater<Item>> queue;
    std::unordered_map<uint32_t,double> best{{start,0.}};queue.push({0,start});
    // R is an isolated bounded retry, not a change to the original S
    // classifier or its regression controls.
    const double limit=extended?6000.:3000.;const size_t budget=extended?24000:12000;
    while(!queue.empty()){
      auto [dist,node]=queue.top();queue.pop();
      if(best.at(node)!=dist)continue;
      if(best.size()>budget){result.truncated=true;break;}
      auto visit=[&](EdgeId i,uint32_t next){
        auto e=graph.edge(i);
        if(!e.allows(atlas::Profile::drive))return;
        if(cuts.count(i)){result.blocked=true;return;}
        const auto cls=(e.attributes>>24)&0x7fU;
        const auto flags=graph.roadFlags(e.road);
        // Stop at the first public carriageway. Never follow it onwards to
        // a different interchange and call that the station's direction.
        if(cls==1&&!(flags&2u)){
          auto refs=motorwayRefs(graph.road(e.road).ref);
          if(refs.empty()){result.truncated=true;return;}
          result.mainlines.insert(refs.begin(),refs.end());result.mainlineNodes.insert(node);
          result.paidOnly=result.paidOnly&&bool(flags&4u);return;
        }
        if(cls>=3&&cls<=6&&!(flags&2u)&&!(flags&4u)){
          result.outside=true;auto ref=graph.road(e.road).ref;if(!ref.empty())result.outsideRefs.insert(ref);return;
        }
        const double value=dist+e.distanceDm/10.;
        if(value>limit){result.truncated=true;return;}
        auto it=best.find(next);
        if(it==best.end()||value<it->second){best[next]=value;queue.push({value,next});}
      };
      if(reverse){
        for(auto i=offsets[node];i<offsets[size_t(node)+1];++i)visit(incoming[i].edge,incoming[i].source);
      }else{
        for(auto i=graph.offset(node),end=graph.offset(node+1);i<end;++i)visit(i,graph.edge(i).target);
      }
    }
    return result;
  };
  auto printSide=[&](const LocalSide& s){
    out<<"{\"mainlines\":[";bool comma=false;
    for(const auto& r:s.mainlines){if(comma)out<<',';comma=true;out<<quoted(r);}
    out<<"],\"outside\":"<<(s.outside?"true":"false")<<",\"blocked\":"<<(s.blocked?"true":"false")
       <<",\"truncated\":"<<(s.truncated?"true":"false")<<",\"paidOnly\":"<<(s.paidOnly?"true":"false")
       <<",\"mainlineNodes\":[";
    comma=false;for(auto n:s.mainlineNodes){if(comma)out<<',';comma=true;out<<n;}
    out<<"],\"outsideRefs\":[";comma=false;for(const auto& r:s.outsideRefs){if(comma)out<<',';comma=true;out<<quoted(r);}out<<"]}";
  };
  for(auto q:queries){
    const auto e=graph.edge(q.edge);
    auto before=trace(q.from,true,q.extended),after=trace(q.to,false,q.extended);
    // A gate sitting on a main carriageway can be a terminal plaza, fixed
    // charge, or ticket boundary. Do not assign it a ramp role.
    const auto flags=graph.roadFlags(e.road);
    auto role=((e.attributes>>24)&0x7fU)==1&&!(flags&2u)?std::string{}:localRole(before,after);
    out<<"{\"node\":"<<q.node<<",\"edge\":"<<q.edge<<",\"role\":"<<quoted(role)<<",\"before\":";
    printSide(before);out<<",\"after\":";printSide(after);out<<"}\n";
  }
  std::cerr<<"C++ classified "<<queries.size()<<" physical station passages independently\n";
}

static void selfTest(){
  LocalSide external,main;external.outside=true;main.mainlines.insert("A1");
  require(localRole(external,main)=="entry"&&localRole(main,external)=="exit","Independent directed ramp roles");
  require(localRole(main,main).empty(),"Mainline plaza is ambiguous");
  auto ambiguous=main;ambiguous.outside=true;require(localRole(external,ambiguous).empty(),"Mixed local paths must not assign role");
  ambiguous=main;ambiguous.truncated=true;require(localRole(external,ambiguous).empty(),"Truncated trace must not assign role");
  ambiguous=main;ambiguous.paidOnly=false;require(localRole(external,ambiguous).empty(),"Free motorway must not identify ticket entry");
  require(motorwayRefs("A 1;IP 1")==std::set<std::string>{"A1"},"Motorway reference parser");
  const std::vector<Point> line{{40,-8},{40.001,-8},{40.002,-8}};
  auto w=clipped(line,line,2.);require(w.has_value(),"Identical geometry must match");
  auto reverse=line;std::reverse(reverse.begin(),reverse.end());
  require(!clipped(reverse,line,2.),"Reverse direction must not match");
  auto displaced=line;displaced[1].lon+=.001;
  require(!clipped(displaced,line,2.),"Shortcut or displaced shape must fail");
  Way way{1,1,line,{0,10,20}};
  auto offset=gateOffset(line,way,1,*w,222.);
  require(offset&&std::abs(*offset-111.)<.1,"Interior crossing offset");
  require(!gateOffset(line,way,2,*w,222.),"End boundary belongs to outgoing edge");
  Components c(5);c.unite(1,2);c.unite(2,3);
  require(c.root(1)==c.root(3)&&c.root(0)!=c.root(1),"Component split");
  // 0<->1 -> 2<->3, with an isolated inactive node 4.
  const std::vector<uint32_t> offsets{0,1,3,4,5,5},targets{1,0,2,3,2};
  auto sc=directedScc(5,[](uint32_t a){return a!=4;},[&](uint32_t a){return offsets[a];},
    [&](uint32_t a){return offsets[a+1];},[&](uint32_t e){return targets[e];});
  require(sc[0]==sc[1]&&sc[2]==sc[3]&&sc[0]!=sc[2]&&sc[4]==noScc,"Directed SCC diagnostic");
  auto cut=directedScc(5,[](uint32_t){return true;},[&](uint32_t a){return offsets[a];},
    [&](uint32_t a){return offsets[a+1];},[&](uint32_t e){return e==1?noScc:targets[e];});
  require(cut[0]!=cut[1]&&cut[2]==cut[3]&&cut[4]==4,"Directed SCC boundary cut");
  State s;s.labels.insert("brisa");s.entry=s.exit=true;require(s.closed(),"Closed ticket network");
  s.unknown.insert(1);require(!s.closed(),"Unknown crossing must block closure");s.unknown.clear();
  s.labels.insert("outside");require(!s.closed(),"Bypass must block closure");
}
int main(int argc,char** argv){
  try{
    if(argc==2&&std::string(argv[1])=="--self-test"){
      selfTest();
#ifdef ATLAS_TICKET_BATCH
      atlas::ticket_batch::selfTest();
#endif
      std::cout<<"Native ticket topology self-test passed\n";return 0;
    }
#ifdef ATLAS_TICKET_BATCH
    if(argc==6&&std::string(argv[1])=="--batch"){
      atlas::Graph graph(argv[2]);atlas::ticket_batch::compile(graph,argv[2],argv[3],argv[4],argv[5],geometry,localStations,topology);return 0;
    }
#endif
    require(argc==5,"Usage: atlas_ticket_topology GRAPH geometry|topology INPUT OUTPUT");
    auto start=std::chrono::steady_clock::now();atlas::Graph graph(argv[1]);
    std::ifstream in(argv[3]);std::ofstream out(argv[4]);require(bool(in)&&bool(out),"Missing input or output");
    std::string mode=argv[2];if(mode=="geometry")geometry(graph,in,out);else if(mode=="topology")topology(graph,in,out);else if(mode=="stations")localStations(graph,in,out);else throw std::runtime_error("Unknown mode");
    out.flush();require(bool(out),"Output failure");
    std::cerr<<"C++ "<<mode<<" completed in "<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<" seconds\n";return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

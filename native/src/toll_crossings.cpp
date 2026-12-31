#include "atlas/toll_crossings.hpp"
#include "atlas/core.hpp"
#include "portugal_surface_roads.hpp"
#include <sstream>
#include <limits>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <cctype>

namespace atlas {
namespace {
bool validDigests(const TollGraphDigests &digests) {
  static const std::vector<std::string> files={"nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin"};
  if(digests.size()!=files.size())return false;
  for(const auto &file:files) {
    const auto it=digests.find(file);
    if(it==digests.end()||it->second.size()!=64||!std::all_of(it->second.begin(),it->second.end(),[](unsigned char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}))return false;
  }
  return true;
}
}
TollCrossingMatcher::TollCrossingMatcher(TollGraphDigests graph,std::string country,
    std::unordered_set<uint32_t> edges,std::vector<TollChargeBinding> bindings,bool reviewed,std::vector<TollNetworkBinding> networks,
    std::unordered_map<std::string,std::string> accessRequirements)
    :graph_(std::move(graph)),country_(std::move(country)),coveredEdges_(std::move(edges)),
     accessRequirements_(std::move(accessRequirements)),reviewed_(reviewed) {
  if(!validDigests(graph_)||country_.empty()||coveredEdges_.empty()||bindings.empty())throw std::invalid_argument("Missing graph/country/coverage evidence");
  for(auto &binding:bindings) {
    if(binding.from==binding.to||!std::isfinite(binding.offsetMeters)||binding.offsetMeters<0||binding.chargeId.empty()||!std::isfinite(binding.edgeLengthMeters)||binding.edgeLengthMeters<=0||binding.offsetMeters>=binding.edgeLengthMeters||!coveredEdges_.count(binding.edge))throw std::invalid_argument("Invalid directed crossing binding");
    auto &same=bindings_[binding.edge];
    for(const auto &other:same) {
      if(other.from!=binding.from||other.to!=binding.to||other.edgeLengthMeters!=binding.edgeLengthMeters||other.chargeId==binding.chargeId||std::abs(other.offsetMeters-binding.offsetMeters)<0.01)
        throw std::invalid_argument("Ambiguous/duplicate crossing binding");
    }
    same.push_back(std::move(binding));
  }
  for(auto &edge:bindings_)std::sort(edge.second.begin(),edge.second.end(),[](const auto&a,const auto&b){return a.offsetMeters<b.offsetMeters;});
  for(auto &v:networks){
    if(!coveredEdges_.count(v.edge)||v.from==v.to||!std::isfinite(v.beginMeters)||!std::isfinite(v.endMeters)||
        v.beginMeters<0||v.endMeters<=v.beginMeters||v.network.empty()||v.network.size()>128||
        !std::all_of(v.network.begin(),v.network.end(),[](unsigned char c){return std::isalnum(c)||c=='-'||c=='_';}))throw std::invalid_argument("Invalid ticket-network coverage");
    auto &same=networks_[v.edge];for(const auto &old:same)if(std::max(old.beginMeters,v.beginMeters)<std::min(old.endMeters,v.endMeters))throw std::invalid_argument("Overlapping ticket-network evidence");
    same.push_back(std::move(v));
  }
  std::unordered_set<std::string> observed;
  for(const auto &[edge,values]:bindings_)for(const auto &v:values)observed.insert(v.chargeId);
  for(const auto &[event,charge]:accessRequirements_) {
    const auto a=event.find(':'),b=event.find(':',a==std::string::npos?0:a+1);
    if(a==std::string::npos||b==std::string::npos||event.find(':',b+1)!=std::string::npos||
       (event.substr(0,a)!="entry"&&event.substr(0,a)!="exit")||
       !observed.count(event)||!observed.count(charge)||charge.rfind("entry:",0)==0||charge.rfind("exit:",0)==0)
      throw std::invalid_argument("Invalid graph-bound access requirement");
  }
}
std::vector<std::string> TollCrossingSequence::billableEvents() const {
  std::vector<std::string> events;
  for(std::size_t i=0;i<chargeIds.size();++i)
    if(!includedAccess.count(i))events.push_back(chargeIds[i]);
  return events;
}
std::optional<TollCrossingSequence> TollCrossingMatcher::match(const TollGraphDigests &loaded,
    const std::string &country,const std::vector<TollEdgeTraversal> &traversals,std::string *reason,const Graph *localGraph) const {
  const auto reject=[&](const char *why)->std::optional<TollCrossingSequence>{if(reason)*reason=why;return std::nullopt;};
  if(reason)reason->clear();
  if(!reviewed_)return reject("unreviewed_mapping");
  if(loaded!=graph_)return reject("graph_hash");
  if(country!=country_)return reject("country");
  TollCrossingSequence result;result.complete=true;
  using portugal_local_policy::Evidence;
  const bool mainland=localGraph&&country=="Portugal"&&loaded==portugal_local_policy::graphIdentity;
  std::vector<Evidence> evidence(mainland?traversals.size():0,Evidence::reviewed);
  std::optional<uint32_t> previous;
  std::optional<std::string> openNetwork;
  std::string firstSpan, lastSpan;
  uint32_t entryEdge=0;
  std::vector<uint32_t> eventEdges;
  std::optional<std::size_t> accessIndex;
  auto publishedStation=[&](uint32_t edge,const std::string &station)->std::string {
    const auto lane=throughLanes_.find(edge);
    if(lane!=throughLanes_.end())return lane->second;
    const auto alias=throughStations_.find(station);
    return alias==throughStations_.end()?std::string():alias->second;
  };
  bool interrupted=false, returned=false;
  std::vector<uint32_t> foreignEdges;
  std::size_t entryPosition=0, position=0;
  // A through ticket has exactly two consecutive, fully covered networks.
  // Only an explicit, continuous return domain can translate both endpoints.
  auto closeTicket=[&](const std::string &name,std::string &id,uint32_t exitEdge) {
    if(!openNetwork)return false;
    if(returned&&(interrupted||name!=*openNetwork||lastSpan!=name))return false;
    if(name==*openNetwork) {
      // Two physical labels can share a published return domain. Require
      // both lane identities and a reviewed sequence of directed ramps.
      if(!interrupted&&firstSpan==name&&lastSpan==name) {
        auto &entry=result.fareTicketIds.back();
        const auto start=entry.substr(6),finish=id.substr(5);
        for(const auto &domain:returnDomains_) {
          if(!domain.stations.count(start)||!domain.stations.count(finish))continue;
          const auto end=traversals.begin()+position;
          if(std::search(traversals.begin()+entryPosition,end,
               domain.turnaround.begin(),domain.turnaround.end(),
               [](const auto &leg,uint32_t edge){return leg.edge==edge;})==end)return false;
          const auto a=publishedStation(entryEdge,start),b=publishedStation(exitEdge,finish);
          if(a.empty()||b.empty()||a.substr(0,a.find(':'))!=b.substr(0,b.find(':')))return false;
          entry="entry:"+a;
          id="exit:"+b;
          break;
        }
      }
      // Legacy event-only bindings can prove a fully reviewed route. Once
      // intervals are supplied, every metre of an open ticket must match.
      return networks_.empty()||(!interrupted&&firstSpan==name&&lastSpan==name);
    }
    if(interrupted||firstSpan!=*openNetwork||lastSpan!=name)return false;
    auto &entry=result.fareTicketIds.back();
    // A composite entry is valid only on its reviewed lane and only when
    // the immediately preceding physical event is the required fixed gate.
    // Local trips returned above keep their normal separate access charge.
    const auto composite=inclusiveEntries_.find(entryEdge);
    if(composite!=inclusiveEntries_.end()) {
      if(!accessIndex || eventEdges.at(*accessIndex)!=composite->second.fixedEdge ||
         composite->second.published.rfind(name+":",0)!=0)return false;
      entry="entry:"+composite->second.published;
      result.includedAccess.insert(*accessIndex);
      return true;
    }
    const auto a=publishedStation(entryEdge,entry.substr(6));
    const auto b=publishedStation(exitEdge,id.substr(5));
    const bool mapEntry=a.rfind(name+":",0)==0;
    const bool mapExit=b.rfind(*openNetwork+":",0)==0;
    if(mapEntry==mapExit)return false;
    if(mapEntry)entry="entry:"+a;
    else id="exit:"+b;
    return true;
  };
  for(;position<traversals.size();++position) {
    const auto &leg=traversals[position];
    if(previous && *previous!=leg.from)return reject("direction");
    previous=leg.to;
    if(!std::isfinite(leg.beginMeters)||!std::isfinite(leg.endMeters)||leg.beginMeters<0||leg.endMeters<leg.beginMeters||leg.from==leg.to)return reject("interval");
    if(!coveredEdges_.count(leg.edge)) {
      bool local=false;
      // Do not infer free roads from a missing toll flag alone. The local
      // policy is scoped to the seven exact mainland hashes and independent
      // collection census. Explicit bindings always take precedence.
      if(mainland)evidence[position]=Evidence::unknown;
      if(mainland&&
          !leg.tolled&&!openNetwork&&leg.from<localGraph->nodeCount()&&
          leg.edge>=localGraph->offset(leg.from)&&leg.edge<localGraph->offset(leg.from+1)) {
        const auto edge=localGraph->edge(leg.edge);
        const auto road=localGraph->road(edge.road);
        if(edge.target==leg.to&&leg.endMeters<=edge.distanceDm/10.+.000001) {
          using namespace portugal_local_policy;
          const auto from=localGraph->point(leg.from);
          const auto length=edge.distanceDm/10.;
          try {
            if(eligibleRoad(edge,road,false)||eligiblePublicRoad(edge,road,false)) {
              local=clearOfCollections(from,length)&&clearOfRisk(*localGraph,from,edge);
            } else if(localStreetCandidate(edge,road,false)&&clearOfCollections(from,length,1000.)) {
              local=(shortStreet(edge,road,false)&&
                     !localGraph->nearPotentialTollInfrastructure(from,length+1000.)&&
                     (namedNeighbor(*localGraph,leg.from)||namedNeighbor(*localGraph,leg.to)))||
                    (localTopology(*localGraph,leg.from,edge,road)&&clearOfRisk(*localGraph,from,edge));
            }
            if(local&&!outsideDisk(deviceExclusions,from,length+clearanceMeters+10.))local=false;
            if(!local)local=verifiedStreet(*localGraph,leg.from,edge,road)||
                            verifiedTrunk(*localGraph,leg.from,edge,road);
            evidence[position]=local?Evidence::surface:Evidence::candidate;
          } catch(const std::exception&) {
            // An unavailable risk index or invalid topology cannot certify a street.
            evidence[position]=Evidence::unknown;
          }
        }
      }
      if(!mainland) {result.complete=false;result.unreviewedEdges.push_back(leg.edge);}
    }
    const auto network=networks_.find(leg.edge);
    if(network!=networks_.end())for(const auto &v:network->second){
      if(v.from!=leg.from||v.to!=leg.to)return reject("direction");
      if(std::max(v.beginMeters,leg.beginMeters)<std::min(v.endMeters,leg.endMeters))result.networks.insert(v.network);
    }
    const auto it=bindings_.find(leg.edge);
    std::vector<std::pair<double,std::string>> ticketEvents;
    if(it!=bindings_.end())for(const auto &binding:it->second) {
      if(binding.from!=leg.from||binding.to!=leg.to)return reject("direction");
      if(leg.endMeters>binding.edgeLengthMeters)return reject("interval");
      // Traversal intervals are [begin,end). A fix after the gate cannot charge
      // it again; a real later repeat of this directed edge remains chargeable.
      if(binding.offsetMeters>=leg.beginMeters&&binding.offsetMeters<leg.endMeters)
        {result.chargeIds.push_back(binding.chargeId);eventEdges.push_back(leg.edge);
         if(binding.chargeId.rfind("entry:",0)==0||binding.chargeId.rfind("exit:",0)==0)
           ticketEvents.emplace_back(binding.offsetMeters,binding.chargeId);}

    }
    if(mainland&&ticketEvents.size()==1&&it->second.size()==1)
      evidence[position]=ticketEvents.front().second.rfind("entry:",0)==0?Evidence::entry:Evidence::exit;
    // Sweep the actual clipped path. A previous valid journey on this same
    // network must not certify a later unobserved entry or post-exit segment.
    std::vector<double> boundaries={leg.beginMeters,leg.endMeters};
    for(const auto &v:ticketEvents)boundaries.push_back(v.first);
    if(network!=networks_.end())for(const auto &v:network->second){
      boundaries.push_back(std::clamp(v.beginMeters,leg.beginMeters,leg.endMeters));
      boundaries.push_back(std::clamp(v.endMeters,leg.beginMeters,leg.endMeters));}
    std::sort(boundaries.begin(),boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(),boundaries.end()),boundaries.end());
    for(size_t i=0;i<boundaries.size();++i){
      const double at=boundaries[i];
      for(const auto &event:ticketEvents)if(event.first==at){
        const auto &id=event.second;auto a=id.find(':'),b=id.find(':',a+1);
        if(b==std::string::npos){result.ticketCoverageComplete=false;continue;}
        const auto name=id.substr(a+1,b-a-1);
        if(id.rfind("entry:",0)==0) {
          if(openNetwork)result.ticketCoverageComplete=false;
          openNetwork=name;entryEdge=leg.edge;entryPosition=position;
          accessIndex.reset();
          if(inclusiveEntries_.count(entryEdge)&&eventEdges.size()>=2)
            accessIndex=eventEdges.size()-2;
          result.fareTicketIds.push_back(id);
          firstSpan.clear();lastSpan.clear();foreignEdges.clear();
          interrupted=false;returned=false;
        } else {
          auto exit=id;
          if(!closeTicket(name,exit,leg.edge))result.ticketCoverageComplete=false;
          result.fareTicketIds.push_back(std::move(exit));
          openNetwork.reset();
        }
      }
      if(i+1==boundaries.size())continue;
      const double middle=at+(boundaries[i+1]-at)/2;
      const std::string *span=nullptr;
      if(network!=networks_.end())for(const auto &v:network->second)
        if(v.beginMeters<=middle&&middle<v.endMeters)span=&v.network;
      if(!span) {
        if(openNetwork)interrupted=true;
      } else if(!openNetwork)result.ticketCoverageComplete=false;
      else {
        if(firstSpan.empty())firstSpan=*span;
        if(firstSpan!=*openNetwork)result.ticketCoverageComplete=false;
        if(*span!=*openNetwork) {
          if(returned||(lastSpan!=firstSpan&&lastSpan!=*span))result.ticketCoverageComplete=false;
          foreignEdges.push_back(leg.edge);
        } else if(!foreignEdges.empty()&&!returned) {
          // A ticket issued and settled on the same network may traverse a
          // connector only if its entire directed edge sequence was reviewed.
          const bool allowed=std::any_of(throughCorridors_.begin(),throughCorridors_.end(),
              [&](const auto &c){return c.outer==*openNetwork&&c.inner==lastSpan&&c.edges==foreignEdges;});
          if(!allowed||interrupted)result.ticketCoverageComplete=false;
          else result.transitNetworks.insert(lastSpan);
          returned=true;
        }
        lastSpan=*span;
      }
    }
  }
  if(openNetwork)result.ticketCoverageComplete=false;
  for(size_t i=0;i<result.chargeIds.size();++i) {
    const auto &event=result.chargeIds[i];const auto rule=accessRequirements_.find(event);
    if(rule==accessRequirements_.end())continue;
    if(event.rfind("entry:",0)==0) {
      if(i==0||result.chargeIds[i-1]!=rule->second)result.accessCrossingsComplete=false;
    } else if(i+1==result.chargeIds.size()||result.chargeIds[i+1]!=rule->second)result.accessCrossingsComplete=false;
  }
  if(mainland) {
    portugal_local_policy::closeExteriorGaps(*localGraph,bindings_,traversals,evidence,
        result.ticketCoverageComplete&&result.accessCrossingsComplete);
    for(std::size_t i=0;i<evidence.size();++i) {
      if(evidence[i]==Evidence::candidate||evidence[i]==Evidence::unknown)
        result.unreviewedEdges.push_back(traversals[i].edge);
      else if(evidence[i]==Evidence::surface||evidence[i]==Evidence::connector)
        result.automaticLocalEdges.push_back(traversals[i].edge);
    }
    result.complete=result.unreviewedEdges.empty();
  }
  if(reason&&!result.complete)*reason="unreviewed_edge";
  else if(reason&&!result.accessCrossingsComplete)*reason="missing_access_crossing";
  return result;
}

namespace {
std::string trimmed(std::string s) {
  auto a=s.find_first_not_of(" \t\r");return a==std::string::npos?std::string():s.substr(a,s.find_last_not_of(" \t\r")-a+1);
}
std::vector<std::string> cells(const std::string &s) {
  std::vector<std::string> out;std::size_t a=0;
  for(std::size_t i=0;i<=s.size();++i)if(i==s.size()||s[i]==';'){out.push_back(trimmed(s.substr(a,i-a)));a=i+1;}
  return out;
}
uint32_t indexNumber(const std::string &s) {
  if(s.empty()||!std::all_of(s.begin(),s.end(),[](unsigned char c){return c>='0'&&c<='9';}))throw std::invalid_argument("Invalid graph index");
  const auto n=std::stoull(s);if(n>std::numeric_limits<uint32_t>::max())throw std::invalid_argument("Graph index overflow");return uint32_t(n);
}
double metersNumber(const std::string &s) {
  std::size_t used=0;const auto n=std::stod(s,&used);
  if(used!=s.size()||!std::isfinite(n)||n<0||n>1e9)throw std::invalid_argument("Invalid crossing distance");
  return n;
}
}
bool TollCrossingMatcher::allowsAvoidance(uint32_t edge,uint32_t from,double begin,double end,
    bool graphToll,const TollTariffs *fixed,int vehicleClass) const {
  if(!std::isfinite(begin)||!std::isfinite(end)||begin<0||end<begin)return false;
  if(begin==end)return true;
  if(!coveredEdges_.count(edge))return !graphToll;
  const auto net=networks_.find(edge);
  if(net!=networks_.end())for(const auto &v:net->second)
    if(v.from!=from||std::max(v.beginMeters,begin)<std::min(v.endMeters,end))return false;
  const auto group=bindings_.find(edge);
  if(group==bindings_.end())return true;
  for(const auto &b:group->second){
    if(b.from!=from||begin<0||end> b.edgeLengthMeters||end<begin)return false;
    if(b.offsetMeters<begin||b.offsetMeters>=end)continue;
    if(b.chargeId.rfind("entry:",0)==0||b.chargeId.rfind("exit:",0)==0)return false;
    const auto value=fixed?fixed->fixedCharge(b.chargeId,vehicleClass):std::nullopt;
    if(!value||*value>0)return false;
  }
  return true;
}
TollCrossingMatcher TollCrossingMatcher::parse(std::string_view csv) {
  if(csv.empty()||csv.size()>2*1024*1024)throw std::invalid_argument("Invalid crossing index size");
  std::istringstream input{std::string(csv)};std::string line;std::map<std::string,std::string> metadata;
  std::unordered_set<uint32_t> coverage;std::vector<TollChargeBinding> bindings;bool header=false;
  std::vector<TollNetworkBinding> networks;
  while(std::getline(input,line)) {
    line=trimmed(line);if(line.empty())continue;
    if(line[0]=='#') {
      const auto at=line.find('=');if(at==std::string::npos)continue;
      if(!metadata.emplace(trimmed(line.substr(1,at-1)),trimmed(line.substr(at+1))).second)throw std::invalid_argument("Duplicate crossing metadata");
      continue;
    }
    if(!header) {
      if(line!="kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId")throw std::invalid_argument("Invalid crossing index columns");
      header=true;continue;
    }
    auto c=cells(line);if(c.size()!=7)throw std::invalid_argument("Invalid crossing index row");
    if(c[0]=="coverage") {
      if(!coverage.insert(indexNumber(c[1])).second||std::any_of(c.begin()+2,c.end(),[](const auto &x){return !x.empty();}))throw std::invalid_argument("Invalid/duplicate certified edge");
    } else if(c[0]=="crossing") {
      bindings.push_back({indexNumber(c[1]),indexNumber(c[2]),indexNumber(c[3]),metersNumber(c[4]),c[6],metersNumber(c[5])});
    } else if(c[0]=="network") {
      networks.push_back({indexNumber(c[1]),indexNumber(c[2]),indexNumber(c[3]),metersNumber(c[4]),metersNumber(c[5]),c[6]});
    } else throw std::invalid_argument("Unknown crossing evidence row");
    if(coverage.size()+bindings.size()>100000)throw std::invalid_argument("Crossing index too large");
  }
  TollGraphDigests graph;
  for(const auto &m:metadata)if(m.first.rfind("graph.",0)==0)graph[m.first.substr(6)]=m.second;
  std::unordered_map<std::string,std::string> requirements;
  for(const auto &[name,value]:metadata) {
    const bool before=name.rfind("entryFixedCharge.",0)==0,after=name.rfind("exitFixedCharge.",0)==0;
    if(!before&&!after)continue;
    const auto suffix=name.substr(before?17:16);const auto dot=suffix.find('.');
    if(dot==std::string::npos||dot==0||dot+1==suffix.size()||suffix.find('.',dot+1)!=std::string::npos)
      throw std::invalid_argument("Invalid graph-bound access metadata");
    requirements[(before?"entry:":"exit:")+suffix.substr(0,dot)+":"+suffix.substr(dot+1)]=value;
  }
  if(!header||(metadata["reviewed"]!="true"&&metadata["reviewed"]!="false"))throw std::invalid_argument("Missing crossing review declaration");
  TollCrossingMatcher matcher(std::move(graph),metadata["country"],std::move(coverage),std::move(bindings),metadata["reviewed"]=="true",std::move(networks),std::move(requirements));
  const auto validStation=[](const std::string &id){
    const auto split=id.find(':');
    return split!=std::string::npos&&split>0&&split+1<id.size()&&
      id.find(':',split+1)==std::string::npos&&id.size()<=128&&
      std::all_of(id.begin(),id.end(),[](unsigned char c){
        return std::isalnum(c)||c=='-'||c=='_'||c==':';
      });
  };
  std::unordered_set<std::string> targets;
  for(const auto &[key,value]:metadata)if(key.rfind("throughStation.",0)==0) {
    const auto station=key.substr(15);
    if(!validStation(station)||!validStation(value)||!targets.insert(value).second||
       station.substr(0,station.find(':'))==value.substr(0,value.find(':')))
      throw std::invalid_argument("Invalid through-ticket station");
    matcher.throughStations_.emplace(station,value);
  }
  // A single local fare label can represent separate mainline and ramp
  // plazas. Bind the published identity to the observed physical lane.
  for(const auto &[key,value]:metadata)if(key.rfind("throughLane.",0)==0) {
    const auto edge=indexNumber(key.substr(12));
    const auto ids=cells(value);
    const auto gate=matcher.bindings_.find(edge);
    if(ids.size()!=2||!validStation(ids[0])||!validStation(ids[1])||
       ids[0].substr(0,ids[0].find(':'))==ids[1].substr(0,ids[1].find(':'))||
       matcher.throughStations_.count(ids[0])||targets.count(ids[1])||
       gate==matcher.bindings_.end()||gate->second.size()!=1||
       (gate->second.front().chargeId!="entry:"+ids[0]&&gate->second.front().chargeId!="exit:"+ids[0])||
       !matcher.throughLanes_.emplace(edge,ids[1]).second)
      throw std::invalid_argument("Invalid through-ticket lane");
  }
  for(const auto &[key,value]:metadata)if(key.rfind("inclusiveEntry.",0)==0) {
    const auto edge=indexNumber(key.substr(15));
    const auto ids=cells(value);
    if(ids.size()!=3||!validStation(ids[0])||!validStation(ids[1])||
       ids[0].substr(0,ids[0].find(':'))==ids[1].substr(0,ids[1].find(':'))||
       matcher.throughStations_.count(ids[0])||matcher.throughLanes_.count(edge)||
       !targets.insert(ids[1]).second)
      throw std::invalid_argument("Ambiguous inclusive entry");
    const auto fixedEdge=indexNumber(ids[2]);
    const auto gate=matcher.bindings_.find(edge),access=matcher.bindings_.find(fixedEdge);
    const auto rule=matcher.accessRequirements_.find("entry:"+ids[0]);
    if(gate==matcher.bindings_.end()||gate->second.size()!=1||
       gate->second.front().chargeId!="entry:"+ids[0]||
       access==matcher.bindings_.end()||access->second.size()!=1||
       rule==matcher.accessRequirements_.end()||rule->second!=access->second.front().chargeId||
       !matcher.inclusiveEntries_.emplace(edge,InclusiveEntry{fixedEdge,ids[1]}).second)
      throw std::invalid_argument("Missing required fixed access");
  }
  for(const auto &[key,value]:metadata)if(key.rfind("throughCorridor.",0)==0) {
    auto fields=cells(value);
    if(fields.size()!=3||fields[0].empty()||fields[1].empty()||fields[0]==fields[1]||
       fields[2].empty()||fields[2].back()==',')throw std::invalid_argument("Invalid through corridor");
    ThroughCorridor corridor{fields[0],fields[1],{}};
    std::istringstream input(fields[2]);
    std::string token;
    std::optional<uint32_t> previous;
    while(std::getline(input,token,',')) {
      const auto edge=indexNumber(token);
      auto spans=matcher.networks_.find(edge);
      if(spans==matcher.networks_.end()||spans->second.size()!=1||matcher.bindings_.count(edge))
        throw std::invalid_argument("Ambiguous through corridor");
      const auto &span=spans->second.front();
      if(span.network!=corridor.inner||span.beginMeters!=0||(previous&&*previous!=span.from))
        throw std::invalid_argument("Disconnected through corridor");
      previous=span.to;
      corridor.edges.push_back(edge);
    }
    matcher.throughCorridors_.push_back(std::move(corridor));
  }
  std::unordered_set<std::string> returnStations;
  for(const auto &[key,value]:metadata)if(key.rfind("returnDomain.",0)==0) {
    auto fields=cells(value);
    if(fields.size()!=3||fields[1].empty()||fields[2].empty()||
       fields[1].back()==','||fields[2].back()==',')
      throw std::invalid_argument("Invalid return domain");
    ReturnDomain domain;
    std::istringstream labels(fields[1]),ramp(fields[2]);
    std::string token;
    while(std::getline(labels,token,',')) {
      const auto station=fields[0]+":"+token;
      if(!validStation(station)||!returnStations.insert(station).second)
        throw std::invalid_argument("Invalid or ambiguous return station");
      domain.stations.insert(station);
    }
    std::optional<uint32_t> previous;
    while(std::getline(ramp,token,',')) {
      const auto edge=indexNumber(token);
      const auto spans=matcher.networks_.find(edge);
      if(spans==matcher.networks_.end()||spans->second.size()!=1||matcher.bindings_.count(edge))
        throw std::invalid_argument("Unreviewed turnaround");
      const auto &span=spans->second.front();
      if(span.beginMeters!=0||(previous&&span.from!=*previous))
        throw std::invalid_argument("Disconnected turnaround");
      previous=span.to;
      domain.turnaround.push_back(edge);
    }
    if(domain.turnaround.size()<2)throw std::invalid_argument("Incomplete turnaround");
    matcher.returnDomains_.push_back(std::move(domain));
  }
  return matcher;
}
void TollCrossingMatcher::validateGraph(const Graph &graph) const {
  for(const auto edge:coveredEdges_)if(edge>=graph.edgeCount())throw std::invalid_argument("Certified edge is absent from loaded graph");
  for(const auto &group:bindings_)for(const auto &binding:group.second) {
    if(binding.from>=graph.nodeCount()||binding.to>=graph.nodeCount()||binding.edge<graph.offset(binding.from)||binding.edge>=graph.offset(binding.from+1))throw std::invalid_argument("Crossing from-node does not match loaded graph");
    const auto edge=graph.edge(binding.edge);
    if(edge.target!=binding.to||!edge.allows(Profile::drive)||std::abs(edge.distanceDm/10.-binding.edgeLengthMeters)>0.0001)throw std::invalid_argument("Crossing direction/length does not match loaded graph");
  }
  for(const auto &group:networks_)for(const auto &v:group.second){
    if(v.from>=graph.nodeCount()||v.to>=graph.nodeCount()||v.edge<graph.offset(v.from)||v.edge>=graph.offset(v.from+1))throw std::invalid_argument("Invalid network source node");
    const auto edge=graph.edge(v.edge);
    if(edge.target!=v.to||!edge.allows(Profile::drive)||v.endMeters>edge.distanceDm/10.+.000001)throw std::invalid_argument("Network direction/interval differs from loaded graph");
  }
}
bool applyFixedTollCharges(const Graph &graph,Route &route,const TollTariffs &prices,
    const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph) {
  return applyTollCharges(graph,route,&prices,nullptr,matcher,actualGraph);
}
std::optional<std::vector<TollJourney>> entryExitJourneys(const std::vector<std::string> &events) {
  if(events.empty())return std::nullopt;
  std::vector<TollJourney> result;
  std::optional<TollJourney> open;
  for(const auto &event:events) {
    const auto a=event.find(':'),b=event.find(':',a==std::string::npos?0:a+1);
    if(a==std::string::npos||b==std::string::npos||event.find(':',b+1)!=std::string::npos)return std::nullopt;
    const auto kind=event.substr(0,a),network=event.substr(a+1,b-a-1),station=event.substr(b+1);
    const auto valid=[](const std::string &s){return !s.empty()&&s.size()<=128&&std::all_of(s.begin(),s.end(),[](unsigned char c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_';});};
    if(!valid(network)||!valid(station))return std::nullopt;
    if(kind=="entry") {
      if(open)return std::nullopt;
      open=TollJourney{network,station,{}};
    } else if(kind=="exit") {
      if(!open||open->network!=network)return std::nullopt;
      open->exit=station;result.push_back(*open);open.reset();
    } else return std::nullopt;
  }
  return open?std::nullopt:std::optional<std::vector<TollJourney>>(std::move(result));
}
bool applyEntryExitTollCharges(const Graph &graph,Route &route,const TollTariffs &prices,
    const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph) {
  return applyTollCharges(graph,route,nullptr,&prices,matcher,actualGraph);
}
static void clearPartialCharges(Route &route) {
  route.confirmedFixedTollCharges.clear();
  route.confirmedFixedTollCurrency.clear();route.confirmedFixedTollSource.clear();
  route.confirmedFixedTollVersion.clear();route.confirmedFixedTollFractionDigits=2;
  route.confirmedTicketCharges.clear();
  route.confirmedTicketCurrency.clear();route.confirmedTicketSource.clear();
  route.confirmedTicketVersion.clear();route.confirmedTicketFractionDigits=2;
}
static TollRoadCharge ticketCharge(const TollTariffs &fares,const TollJourney &journey,double value) {
  TollRoadCharge charge;
  charge.road=fares.journeyName(journey);
  charge.entryName=fares.stationName(journey.network,journey.entry);
  charge.exitName=fares.stationName(journey.network,journey.exit);
  charge.name=charge.entryName+" → "+charge.exitName;
  charge.chargeId=journey.network+":"+journey.entry+":"+journey.exit;
  charge.amount=value;charge.exact=true;
  return charge;
}
void invalidateTollQuote(Route &route,const std::string &reason,bool dropGraphEvidence) {
  clearPartialCharges(route);
  route.tollPricingReason=reason;route.tollPriceComplete=false;route.tollPriceExact=false;
  route.tollRoads.clear();route.pricedTollMeters=0;route.referenceTollMeters=0;
  if(dropGraphEvidence){
    route.tollCoverageVerified=false;route.tollCrossingsVerified=false;
    route.tollNetworkTraversal=false;route.tollFlagsDisproved=false;
    route.tollUnreviewedEdges=0;route.tollAutomaticLocalEdges=0;route.firstUnreviewedTollEdge=-1;
  }
}
bool applyTollCharges(const Graph &graph,Route &route,const TollTariffs *fixed,
    const TollTariffs *fares,const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph,bool classifyLocal) {
  clearPartialCharges(route);
  if(!fixed&&!fares)return false;
  const auto *identity=fixed?fixed:fares;
  const bool wasExact=route.tollPriceExact;
  route.tollCoverageVerified=false;route.tollCrossingsVerified=false;
  route.tollNetworkTraversal=false;route.tollFlagsDisproved=false;route.tollUnreviewedEdges=0;route.tollAutomaticLocalEdges=0;route.firstUnreviewedTollEdge=-1;
  const auto fail=[&](std::string reason){
    invalidateTollQuote(route,reason);
    return false;
  };
  if(identity->country!=route.tollCountry)return fail("country");
  if((fixed&&fixed->scheme!="fixed-crossing")||(fares&&fares->scheme!="entry-exit"))return fail("scheme");
  if(fixed&&fares&&(fixed->country!=fares->country||fixed->currency!=fares->currency||
      fixed->fractionDigits!=fares->fractionDigits||fixed->year!=fares->year))return fail("catalog_identity");
  std::vector<TollEdgeTraversal> traversal;
  for(const auto &leg:route.legs){const auto full=graph.edge(leg.edge).distanceDm/10.;
    traversal.push_back({leg.edge,leg.from,leg.to,std::clamp(full-leg.distance,0.,full),full,leg.road.ref,(leg.road.flags&4)!=0});}
  const auto proof=matcher.match(actualGraph,route.tollCountry,traversal,&route.tollPricingReason,classifyLocal?&graph:nullptr);
  if(!proof)return fail(route.tollPricingReason.c_str());
  route.tollCoverageVerified=proof->complete;
  route.tollCrossingsVerified=!proof->chargeIds.empty();route.tollNetworkTraversal=!proof->networks.empty();
  route.tollUnreviewedEdges=uint32_t(proof->unreviewedEdges.size());
  route.tollAutomaticLocalEdges=uint32_t(proof->automaticLocalEdges.size());
  route.firstUnreviewedTollEdge=proof->unreviewedEdges.empty()?-1:int64_t(proof->unreviewedEdges.front());
  // Only collect standalone evidence after graph and catalogue validation.
  const auto retainFixed=[&](bool excludeIncluded=false) {
    // A verified directed fixed crossing remains useful evidence even if
    // another edge is uncovered. Keep the two tariff sources separate.
    if(fixed) {
      for(std::size_t i=0;i<proof->chargeIds.size();++i) {
        if(excludeIncluded&&proof->includedAccess.count(i))continue;
        const auto &id=proof->chargeIds[i];
        if(id.rfind("entry:",0)==0||id.rfind("exit:",0)==0)continue;
        const auto value=fixed->fixedCharge(id,route.tollVehicleClass);
        const auto info=fixed->fixedChargeInfo(id);
        if(!value||!info)continue;
        TollRoadCharge charge;
        charge.road=info->road;charge.name=info->name;charge.chargeId=id;
        charge.amount=*value;charge.exact=true;
        route.confirmedFixedTollCharges.push_back(std::move(charge));
      }
      if(!route.confirmedFixedTollCharges.empty()) {
        route.confirmedFixedTollCurrency=fixed->currency;
        route.confirmedFixedTollFractionDigits=fixed->fractionDigits;
        route.confirmedFixedTollSource=fixed->source;
        route.confirmedFixedTollVersion=fixed->version;
      }
    }
  };
  if(!proof->complete){
    bool flagged=false,allFlaggedFree=true;
    for(const auto &leg:traversal)if(leg.tolled){
      flagged=true;auto local=matcher.match(actualGraph,route.tollCountry,{leg});
      allFlaggedFree=allFlaggedFree&&local&&local->complete&&local->chargeIds.empty()&&local->networks.empty();
    }
    // A reviewed free interval can disprove a stale paid flag without
    // certifying the unreviewed rest of the trip as free or zero-priced.
    route.tollFlagsDisproved=flagged&&allFlaggedFree;
    if(route.tollFlagsDisproved&&!route.tollCrossingsVerified&&!route.tollNetworkTraversal){
      route.tollPriceComplete=false;route.tollPriceExact=false;return false;
    }
    if(wasExact)fail("unreviewed_edge");
    if(route.tolledMeters<=0&&(route.tollCrossingsVerified||route.tollNetworkTraversal)){
      route.tollPriceComplete=false;route.tollPriceExact=false;
    }
    retainFixed();
    // Only the trip exterior may be uncovered. A missing interval, unmatched
    // gate or absent mandatory access charge invalidates the ticket subset.
    if(fares&&proof->ticketCoverageComplete&&proof->accessCrossingsComplete&&
       !proof->networks.empty()&&!proof->fareTicketIds.empty()) {
      const auto journeys=entryExitJourneys(proof->fareTicketIds);
      if(!journeys)return false;
      std::vector<TollRoadCharge> charges;
      std::string sources;
      for(const auto &j:*journeys) {
        const auto value=fares->entryExitFare(j,route.tollVehicleClass);
        if(!value)return false;
        charges.push_back(ticketCharge(*fares,j,*value));
        const auto source=fares->journeySource(j);
        if(sources.find(source)==std::string::npos) {
          if(!sources.empty())sources+='\n';
          sources+=source;
        }
      }
      if(!proof->includedAccess.empty()) {
        clearPartialCharges(route);
        retainFixed(true);
      }
      route.confirmedTicketCharges=std::move(charges);
      route.confirmedTicketCurrency=fares->currency;
      route.confirmedTicketFractionDigits=fares->fractionDigits;
      route.confirmedTicketVersion=fares->version;
      route.confirmedTicketSource=std::move(sources);
    }
    return false;
  }
  const auto incompleteQuote=[&](const char *reason) {
    fail(reason);
    retainFixed();
    return false;
  };
  std::vector<std::string> tickets,fixedIds;
  const auto billable=proof->billableEvents();
  for(const auto &id:billable)
    (id.rfind("entry:",0)==0||id.rfind("exit:",0)==0?tickets:fixedIds).push_back(id);
  const bool needsTickets=!tickets.empty()||route.tollNetworkTraversal;
  if(needsTickets&&!fares)return incompleteQuote("missing_fare_provider");
  if(!fixedIds.empty()&&!fixed)return incompleteQuote("missing_fare_provider");
  const auto hasClass=[&](const TollTariffs *p){return p&&std::find(p->classes.begin(),p->classes.end(),route.tollVehicleClass)!=p->classes.end();};
  if((!fixedIds.empty()&&!hasClass(fixed))||(needsTickets&&!hasClass(fares)))return incompleteQuote("class");
  std::vector<TollJourney> journeys;
  if(needsTickets){if(!proof->ticketCoverageComplete)return incompleteQuote("missing_mapping");auto parsed=entryExitJourneys(proof->fareTicketIds);if(!parsed)return incompleteQuote("missing_mapping");journeys=*parsed;
    if(!proof->accessCrossingsComplete)return incompleteQuote("missing_access_crossing");
    auto observed=proof->transitNetworks;
    for(const auto &id:tickets) {
      const auto start=id.find(':')+1;
      observed.insert(id.substr(start,id.find(':',start)-start));
    }
    for(const auto &n:proof->networks)if(!observed.count(n))return incompleteQuote("missing_mapping");
  }
  const auto scale=std::pow(10.,identity->fractionDigits);int64_t units=0;
  std::vector<TollRoadCharge> breakdown;
  for(const auto &id:fixedIds){
    auto value=fixed->fixedCharge(id,route.tollVehicleClass);auto info=fixed->fixedChargeInfo(id);
    if(!value||!info)return incompleteQuote("missing_fare");
    units+=std::llround(*value*scale);
    TollRoadCharge charge;charge.road=info->road;charge.name=info->name;charge.chargeId=id;charge.amount=*value;charge.exact=true;
    breakdown.push_back(std::move(charge));
  }
  for(const auto &j:journeys){auto value=fares->entryExitFare(j,route.tollVehicleClass);if(!value)return incompleteQuote("missing_fare");
    units+=std::llround(*value*scale);
    breakdown.push_back(ticketCharge(*fares,j,*value));
  }
  // Preserve the legacy none state for a fully reviewed genuinely free path.
  if(proof->chargeIds.empty()&&!needsTickets&&route.tolledMeters<=0){route.tollPricingReason.clear();return false;}
  route.tollEuros=double(units)/scale;route.tollPriceExact=true;route.tollPriceComplete=true;
  route.tollPricingReason.clear();route.pricedTollMeters=route.tolledMeters;route.referenceTollMeters=0;
  const auto *usedIdentity=needsTickets&&fixedIds.empty()?fares:fixed?fixed:fares;
  // Preserve itinerary encounter order even when fixed and ticket systems mix.
  // Ticket fares are positioned at the entry event; repeated journeys stay separate.
  std::vector<TollRoadCharge> ordered;
  ordered.reserve(breakdown.size());
  std::size_t nextFixed=0,nextTicket=fixedIds.size();
  for(const auto &event:billable) {
    if(event.rfind("entry:",0)==0)ordered.push_back(std::move(breakdown.at(nextTicket++)));
    else if(event.rfind("exit:",0)!=0)ordered.push_back(std::move(breakdown.at(nextFixed++)));
  }
  route.tollRoads=std::move(ordered);route.tollCountry=usedIdentity->country;route.tollCurrency=usedIdentity->currency;
  route.tollYear=usedIdentity->year;route.tollFractionDigits=usedIdentity->fractionDigits;
  route.tollVehicleClasses=usedIdentity->classes;route.tollSource=usedIdentity->source;route.tollVersion=usedIdentity->version;
  if(fixed&&fares&&!fixedIds.empty()&&needsTickets)
    route.tollVersion=fixed->version+"+"+fares->version;
  if(needsTickets) {
    route.tollSource=fixedIds.empty()?std::string():fixed->source;
    for(const auto &j:journeys) {
      const auto source=fares->journeySource(j);
      if(route.tollSource.find(source)==std::string::npos) {
        if(!route.tollSource.empty())route.tollSource+='\n';
        route.tollSource+=source;
      }
    }
  }
  return true;
}
} // namespace atlas

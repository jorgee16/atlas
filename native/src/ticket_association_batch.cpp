// Host-only national association from pinned source evidence.
// No Python dependency in the association/compiler itself.
#include "ticket_association_batch.hpp"
#include "ticket_sequence_alignment.hpp"
#include "ticket_official_inventory.hpp"
#include "ticket_ddie_audit.hpp"
#include "ticket_corridor_route.hpp"
#include "atlas/toll_crossings.hpp"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <proj.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <queue>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace atlas::ticket_batch {
namespace fs=std::filesystem;
using J=nlohmann::json;
using Id=uint64_t;
using E=uint32_t;
using Strings=std::set<std::string>;
namespace {
constexpr char captureSha[]="ebe294c8c4e6e02dd539126152a15a7b7c40c35e473530d77e01212e9025eef2";
constexpr char pbfSha[]="8cc5eb3632a4ece4a5b323f0b3bdfb594a353c443a44202295c62206a9219de7";
constexpr char censusSha[]="720c89ba17944888775d4da6ab9bbb88410fdeb03e0f11a1264b06ff0bc5585b";
constexpr char brisaSha[]="ea85e7e04c5cb8a88a435065e04577395d8b34b77cf5641e54723c158a7f392f";
constexpr char brisalSha[]="31e9d01b9e2350b962ff6e1def15cbb424d1b15c02cc147bd34d30e146e9c2d6";
constexpr char network[]="brisa-published";
constexpr double pi=3.14159265358979323846;
void check(bool value,const std::string& message){if(!value)throw std::runtime_error(message);}
std::string read(const fs::path& path){
  std::ifstream f(path,std::ios::binary);check(bool(f),"Cannot read "+path.string());
  return std::string(std::istreambuf_iterator<char>(f),{});
}
J readJson(const fs::path& path){return J::parse(read(path));}
void write(const fs::path& path,const std::string& s){
  std::ofstream f(path,std::ios::binary);f<<s;f.flush();check(bool(f),"Cannot write "+path.string());
}
void writeJson(const fs::path& path,const J& j){write(path,j.dump(2)+"\n");}
std::string sha(const fs::path& p){
  std::ifstream f(p,std::ios::binary);check(bool(f),"Cannot hash "+p.string());
  std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  check(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"SHA initialization failed");
  std::array<char,1<<16> data{};
  while(f){f.read(data.data(),data.size());auto n=f.gcount();if(n)check(EVP_DigestUpdate(ctx.get(),data.data(),size_t(n))==1,"SHA update failed");}
  check(f.eof(),"SHA read failed");
  unsigned char digest[EVP_MAX_MD_SIZE];unsigned n=0;
  check(EVP_DigestFinal_ex(ctx.get(),digest,&n)==1&&n==32,"SHA finalization failed");
  std::ostringstream s;s<<std::hex<<std::setfill('0');for(unsigned i=0;i<n;++i)s<<std::setw(2)<<unsigned(digest[i]);return s.str();
}
std::vector<std::string> split(const std::string& text,char delim){
  std::vector<std::string> result;size_t p=0;
  for(;;){auto e=text.find(delim,p);result.push_back(text.substr(p,e==std::string::npos?e:e-p));if(e==std::string::npos)break;p=e+1;}
  return result;
}
std::vector<std::string> lines(const std::string& s){auto r=split(s,'\n');for(auto& l:r)if(!l.empty()&&l.back()=='\r')l.pop_back();return r;}
std::string number(double v,int precision=9){std::ostringstream s;s<<std::fixed<<std::setprecision(precision)<<v;return s.str();}
bool starts(const std::string& s,const std::string& p){return s.compare(0,p.size(),p)==0;}
Point point(const J& j){return {j.at(0).get<double>(),j.at(1).get<double>()};}
Point gatePoint(const J& j){return {j.at("lat").get<double>(),j.at("lon").get<double>()};}
double metres(Point a,Point b){return std::hypot((a.lat-b.lat)*111320,(a.lon-b.lon)*111320*std::cos((a.lat+b.lat)*pi/360));}
Strings refs(const std::string& s){
  static const std::regex r(R"((?:^|[^A-Za-z0-9])[Aa]\s*0*([0-9]+)(?![0-9]))");
  Strings out;for(auto i=std::sregex_iterator(s.begin(),s.end(),r);i!=std::sregex_iterator();++i)out.insert("A"+std::to_string(std::stoul((*i)[1].str())));return out;
}
bool intersects(const Strings& a,const Strings& b){for(const auto& v:a)if(b.count(v))return true;return false;}
std::string normalized(std::string s){
  // Explicit Portuguese transliteration; preserve directional and PV/Nó qualifiers.
  const std::vector<std::pair<std::string,std::string>> accents={
    {"Á","a"},{"À","a"},{"Â","a"},{"Ã","a"},{"á","a"},{"à","a"},{"â","a"},{"ã","a"},
    {"É","e"},{"Ê","e"},{"é","e"},{"ê","e"},{"Í","i"},{"í","i"},{"Ó","o"},{"Ô","o"},{"Õ","o"},{"ó","o"},{"ô","o"},{"õ","o"},{"Ú","u"},{"ú","u"},{"Ç","c"},{"ç","c"}};
  for(auto& [a,b]:accents){size_t p=0;while((p=s.find(a,p))!=std::string::npos){s.replace(p,a.size(),b);p+=b.size();}}
  for(auto& c:s)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
  s=std::regex_replace(s,std::regex(R"(\(\s*a\s*[0-9]+\s*\))"),"");
  s=std::regex_replace(s,std::regex(R"(^(?:praca de portagem|portagem)\s+(?:de|do|da|dos|das)\s+)"),"");
  s=std::regex_replace(s,std::regex(R"(^no de (?:acesso )?)"),"");
  std::string out;for(unsigned char c:s)if((c>='a'&&c<='z')||(c>='0'&&c<='9'))out+=char(c);
  return out;
}
struct Device{std::string id,code,road,role,owner,chainage;std::optional<Point> coord;};
std::vector<Device> devices(const fs::path& path,const std::string& owner,PJ* projection){
  std::vector<Device> out;Strings seen;
  const std::regex ident("[0-9]{7}"),projected(R"([0-9]+(?:\.[0-9]{3})*)");
  for(auto l:lines(read(path))){
    // pdftotext -layout preserves the original rows. A form feed can
    // precede the first row of a page and is whitespace, not a device ID.
    std::istringstream f(l);std::vector<std::string> v;std::string w;while(f>>w)v.push_back(w);
    if(v.empty()||!std::regex_match(v[0],ident))continue;
    check(v.size()==4||v.size()==6,"Unrecognized official DDIE row: "+l);
    check(v[2]=="Entrada"||v[2]=="Saída","Unrecognized official direction: "+l);
    check(seen.insert(v[0]).second,"Duplicate official device "+v[0]);
    Device d{v[0],v[0].substr(0,4),v[1],v[2]=="Entrada"?"entry":"exit",owner,v[3],{}};
    // Brisal's VIA field is a lane number, not a motorway reference.
    // The pinned Litoral Centro document contains the A17 station family.
    if(owner=="Brisal"&&starts(d.code,"17"))d.road="A17";
    if(v.size()==6){
      check(std::regex_match(v[4],projected)&&std::regex_match(v[5],projected),"Bad projected coordinates");
      auto integer=[](std::string x){x.erase(std::remove(x.begin(),x.end(),'.'),x.end());return std::stol(x);};
      auto x=integer(v[4]),y=integer(v[5]);
      if(x&&y){
        auto p=proj_trans(projection,PJ_FWD,proj_coord(double(x),double(y),0,0));
        Point q{p.xy.y,p.xy.x};
        if(valid(q)&&q.lat>=36&&q.lat<=43&&q.lon>=-10&&q.lon<=-6)d.coord=q;
      }
    }
    out.push_back(std::move(d));
  }
  check(!out.empty(),"Missing official device rows: "+path.string());
  return out;
}
struct Station{Strings names,roles,mapped;};
struct Event{double offset;std::string id;E from,to;};
struct Interval{E from,to;double lo,hi;std::string network;};
struct Lane{
  Id node=0;E edge=0,from=0,to=0;double offset=0,length=0;Point pos{};
  std::string role,code,road,evidence,name;J match,trace,choices;
  bool known=false,eligible=false;
};
bool groupWitness(const Lane& l,const Lane& a){
  // No transitive clustering: every inherited identity needs its own
  // nearby witness, same directed corridor, and same unique official code.
  if(l.code.empty()||l.code!=a.code||l.road!=a.road||metres(l.pos,a.pos)>150)return false;
  const auto outside=[](const Lane& x){return x.trace.at(x.role=="entry"?"before":"after");};
  const auto ls=outside(l),as=outside(a);
  const auto lr=ls.value("outsideRefs",Strings{}),ar=as.value("outsideRefs",Strings{});
  if(!lr.empty()&&!ar.empty()&&!intersects(lr,ar))return false;
  return true;
}
bool named(const Strings& names,const std::string& s){return !s.empty()&&names.count(normalized(s));}
std::string directEvidence(const Strings& names,const J& gate,const J& way,const std::string& role){
  auto name=gate.at("tags").value("name",std::string{});
  if(named(names,name))return "exact_collection_name";
  if(!name.empty())return ""; // conflicting named collection cannot inherit a different identity
  // A destination only supports an exit. It cannot independently identify
  // an entering lane, and cannot override a competing official code.
  if(role=="exit")for(const auto& k:{"destination","destination:ref"}){
    for(auto& v:split(way.at("tags").value(k,std::string{}),';'))if(named(names,v))return "exact_exit_destination_or_ref";
  }
  return "";
}
J runStep(const Graph& graph,GraphStep step,const fs::path& out,const std::string& name,const std::string& request){
  write(out/("native-"+name+"-input.txt"),request);
  // The host workflow authenticates the immutable cache against a
  // checked-in digest manifest and checks the graph/solver revision.
  // Match the complete serialized request (including every collection
  // cut and query) before reusing a result. A changed request is a miss.
  std::string resultText;
  bool reused=false;
  if(const char* root=std::getenv("ATLAS_NATIVE_PROOF_CACHE")){
    const fs::path base(root);
    const auto input=base/("native-"+name+"-input.txt");
    const auto result=base/("native-"+name+".jsonl");
    // Only the three explicitly authenticated stages are cacheable.
    const std::map<std::string,std::pair<std::string,std::string>> pinned={
      {"geometry",{"1951e877fbb3ed3b7e0b3ee138010a223e56a96340eb6440bd1605d247cd18e7","5f18e9b7ba78f20043d834fdde344948a21fce2ae3a0811cd48ab9d9de248efd"}},
      {"stations",{"4de05674e3692e69e50cc6e746f06f190bac102beee356f36c26b90378f35eeb","82e4b80d14277033f6f99d3c9e648e2267a52b96580a7ce9ef5f877fe252f75f"}},
      {"station-role-recovery",{"8ae79916c2d463e6754e39886d6729a849a1de81dfd77078ee9bb87131ee1d73","a206de3e2a6159facb4560c2ee76e1fcb16a6114da688346e3d2f5ff5499c43c"}}
    };
    if(auto it=pinned.find(name);it!=pinned.end()&&fs::is_regular_file(input)&&fs::is_regular_file(result)&&
       sha(input)==it->second.first&&sha(result)==it->second.second&&read(input)==request){
      resultText=read(result);reused=true;
    }
  }
  if(!reused){
    std::istringstream in(request);std::ostringstream result;step(graph,in,result);resultText=result.str();
  }
  write(out/("native-"+name+".jsonl"),resultText);
  std::cout<<"NATIVE_PROOF_CACHE="<<J({{"stage",name},{"reused",reused}}).dump()<<'\n';
  J rows=J::array();for(const auto& l:lines(resultText))if(!l.empty())rows.push_back(J::parse(l));return rows;
}
std::optional<double> km(const std::string& s){
  if(s.empty()||!std::regex_match(s,std::regex(R"([0-9]+(?:\.[0-9]{3})*)")))return {};
  auto v=s;v.erase(std::remove(v.begin(),v.end(),'.'),v.end());return std::stod(v);
}
std::optional<double> corridorDistance(const Graph& graph,const std::set<E>& starts,const std::set<E>& goals,const std::string& ref,double limit,bool allowFlagless=false){
  if(starts.empty()||goals.empty()||limit>150000)return {};
  using Item=std::pair<double,E>;std::priority_queue<Item,std::vector<Item>,std::greater<Item>> q;
  std::unordered_map<E,double> best;for(auto s:starts){best[s]=0;q.push({0,s});}
  while(!q.empty()){
    auto [d,a]=q.top();q.pop();if(best.at(a)!=d)continue;
    if(goals.count(a))return d;
    if(best.size()>250000)return {};
    for(E i=graph.offset(a);i<graph.offset(a+1);++i){
      auto e=graph.edge(i);if(!e.allows(Profile::drive)||((e.attributes>>24)&0x7f)!=1)continue;
      auto flags=graph.roadFlags(e.road);if((flags&2)||(!(flags&4)&&!(allowFlagless&&flags==0)))continue;
      if(!refs(graph.road(e.road).ref).count(ref))continue;
      double next=d+e.distanceDm/10.;if(next>limit)continue;
      auto it=best.find(e.target);if(it==best.end()||next<it->second){best[e.target]=next;q.push({next,e.target});}
    }
  }return {};
}
}
void selfTest(){
  check(normalized("Portagem do Nó de Campo")=="campo","Name normalization");
  check(normalized("Grijó PV")!=normalized("Grijó Nó"),"Must preserve PV/Nó");
  check(refs("A 01;IP 1")==Strings{"A1"},"Motorway reference");
  J g={{"tags",{{"barrier","toll_booth"}}}},w={{"tags",{{"destination","Montijo;Palmela"},{"destination:ref","EN 252"}}}};
  check(directEvidence({"palmela"},g,w,"exit")=="exact_exit_destination_or_ref","Exit identity evidence");
  check(directEvidence({"palmela"},g,w,"entry").empty(),"Entry destination not sufficient");
  g["tags"]["name"]="Other plaza";check(directEvidence({"palmela"},g,w,"exit").empty(),"Contradictory gate name");
  Lane a,b;a.code=b.code="0213";a.road=b.road="A2";a.role="entry";b.role="exit";a.pos={40,-8};b.pos={40.0001,-8};
  a.trace={{"before",{{"outsideRefs",J::array({"EN 252"})}}}};b.trace={{"after",{{"outsideRefs",J::array({"EN 252"})}}}};
  check(groupWitness(a,b),"Opposite lanes of same station");
  b.code="0214";check(!groupWitness(a,b),"Different official identities");
  b.code=a.code;b.pos.lat+=.005;check(!groupWitness(a,b),"No transitive distant group");
  b.pos=a.pos;b.trace["after"]["outsideRefs"]=J::array({"EN 10"});check(!groupWitness(a,b),"Conflicting exterior references");
  check(km("274.920")==274920.&&km("10308")==10308.,"Preserve official chainage units");
  {
    using namespace atlas::ticket_sequence;
    const auto inf=std::numeric_limits<double>::infinity();
    std::vector<std::vector<double>> c{{0.1,inf,inf},{inf,inf,0.2}};
    auto best=align(c,3);
    check(best.matches.size()==2&&best.matches[1].physical==2,"Alignment skips extra physical station");
    check(margin(c,3,best,best.matches[0])>1.,"Unique station alignment");
    c={{0.,0.}};best=align(c,2);
    check(best.matches.size()==1&&margin(c,2,best,best.matches[0])<1e-8,"Ambiguous alignments cannot certify identity");
    c={{inf,0.},{0.,inf}};best=align(c,2);
    check(best.matches.size()==1,"Cannot reverse official station order");
    c={{inf}};check(align(c,1).matches.empty(),"Incompatible identity must remain unmatched");
  }
  {
    using atlas::ticket_inventory::parseRow;
    auto n=parseRow("named","708    A7 - Portagem EN206 PV     -     2+600");
    check(n.at("stationCode")=="0708"&&n.at("chainageMeters")==2600&&n.at("role").is_null(),"Ascendi named station format");
    auto a=parseRow("aedl","4123101 101 A41-Aguiar de sousa 34800 -8,425807 41,135021");
    check(a.at("stationCode")=="4123"&&a.at("role")=="exit"&&a.at("coordinate").size()==2,"AEDL decimal coordinates and exit");
    auto b=parseRow("aedl","4123104 104 Aguiar de sousa-A41 34800 -8,425807 41,135021");
    check(b.at("role")=="entry","AEDL entry direction");
    auto c=parseRow("oeste","12 A-8 Saída/Entrada 19,051");
    check(c.at("stationCode").is_null()&&c.at("chainageMeters")==19051&&c.at("role").is_null(),"Oeste anonymous item is not a tariff code");
    auto d=parseRow("electronic","2521 A25 W/E 25+621 8°30'34.00\" 40°41'12.00\"");
    check(d.at("chainageMeters")==25621&&d.at("coordinate").size()==2&&d.at("stationCode").is_null(),"Historical electronic device is not ticket identity");
  }
  {
    using namespace atlas::ticket_inventory;
    auto a=parseAuditedDocument("algarve","generic",
      "2205 Odiáxere O-E 9.100 37°10'10.80\"N\n\fCoord GPS (Long. Graus)\n8°39'35.94\"W\n");
    check(a.size()==1&&a[0]["coordinate"].size()==2&&a[0]["chainageMeters"]==9100,"Algarve split-page coordinate");
    auto b=parseAuditedDocument("beira-interior","electronic",
      "232091 PdC A23 - Guarda Sul (km 209+000) S/N S/N 209+000 7° 14' 5.31\" O\n\fCoord. GPS (P)\n40° 30' 34.49\" N\n");
    check(b.size()==1&&b[0]["coordinate"].size()==2,"Beira Interior split-page coordinate");
    auto c=parseAuditedDocument("norte-litoral","generic",
      "2803 2 Sul --> Norte 15+764 \"41.2662239074707\" \"-8.70164775848389\"\n");
    check(c.size()==1&&c[0]["coordinate"].size()==2&&c[0]["stationCode"].is_null(),"Norte Litoral decimal coordinates");
    auto d=parseAuditedDocument("lusoponte","generic",
      "0099014 14 Sul/Norte 5,1 38 40'33,58'' 9o10'25,34''\n");
    check(d.size()==1&&d[0]["coordinate"].size()==2&&d[0]["facilityCode"]=="0099","Lusoponte coordinate layout");
    bool rejected=false;try{parseAuditedDocument("algarve","generic","2205 Odiáxere O-E 9.100 37°10'10.80\"N\n\fCoord GPS (Long. Graus)\n");}
    catch(const std::exception&){rejected=true;}
    check(rejected,"Do not join a partial continuation page");
  }
  {
    using namespace atlas::ticket_corridor;
    struct Tiny {
      std::vector<E> offsets{0,2,4,5,6,6};
      std::vector<Edge> edges{
        {1,100,100,0,0x20000000u,1},{1,50,100,0,0x20000000u,2},
        {2,100,100,0,0x20000000u,3},{3,200,100,0,0x20000000u,4},
        {4,50,100,0,0x20000000u,5},{4,100,100,0,0x20000000u,6}};
      E nodeCount()const{return 5;}
      E offset(E n)const{return offsets.at(n);}
      Edge edge(E e)const{return edges.at(e);}
      Point point(E)const{return {40,-8};}
      bool turnAllowed(E n,int64_t incoming,E outgoing,int64_t,E)const{
        return !(n==1&&incoming==1&&outgoing==3);
      }
    } g;
    auto all=[](E,E,E){return true;};
    auto path=exactLanePath(g,{0,0,1},{5,3,4},100.,100,all);
    check(path.path&&path.path->steps.size()==3&&path.path->steps[0].edge==0&&path.path->steps[1].edge==3&&path.path->steps.back().edge==5,"Exact lane endpoints and turn restrictions");
    check(!exactLanePath(g,{0,0,1},{4,2,4},100.,100,all).path,"Restricted final approach must not be bypassed");
    check(!exactLanePath(g,{0,1,0},{5,3,4},100.,100,all).path,"Wrong directed entry rejected");
    auto neighbors=[](E node,auto visit){
      if(node==1){visit(0,0,1);visit(1,1,2);}
      if(node==2){visit(1,1,2);visit(2,2,3);}
    };
    auto classify=[](E e,E,E,E){return std::make_pair(e==0?Boundary::gate:e==2?Boundary::mainline:Boundary::link,std::string{});};
    auto access=closeApproach(1,neighbors,classify,[](E){return true;});
    check(access.closed&&access.links==std::set<E>{1},"Local paid approach closure");
    auto unknown=[](E e,E,E,E){return std::make_pair(e==0?Boundary::reject:e==2?Boundary::mainline:Boundary::link,std::string{"unknown_boundary"});};
    check(!closeApproach(1,neighbors,unknown,[](E){return true;}).closed,"Unknown gate must not certify ramp");
    Access exitOnly;exitOnly.nodes={1,2};exitOnly.gates={5};exitOnly.mainlines={6};
    exitOnly.links={7};exitOnly.blockers={{8,"unknown_collection_boundary"}};
    check(directedExitClosure(exitOnly,5,{{8,{0,1}}}),"Unreviewed inbound boundary cannot be an egress");
    check(!directedExitClosure(exitOnly,5,{{8,{1,0}}}),"Unknown outgoing collection must block exit proof");
    check(!directedExitClosure(exitOnly,5,{{8,{1,2}}}),"Unknown interior collection must block exit proof");
    exitOnly.blockers.push_back({9,"access_extent_limit"});
    check(!directedExitClosure(exitOnly,5,{{8,{0,1}}}),"Truncated closure must remain rejected");
    auto serviceNeighbors=[](E n,auto visit){
      if(n==1){visit(0,0,1);visit(1,1,2);}
      if(n==2){visit(1,1,2);}
    };
    auto service=[](E e){return e==1;};
    check(terminalServiceSpur(1,2,serviceNeighbors,service,[](E){return true;}),"Dead-end service branch");
    check(!terminalServiceSpur(0,1,serviceNeighbors,service,[](E){return true;}),"Open service branch rejected");
    check(chainageAgrees(19320,19967)&&!chainageAgrees(19320,25000),"Official corridor distance consistency");
    check(chainageAgrees(140240,141720)&&!chainageAgrees(140240,150000),"Long published corridor distance");
    auto pocketNeighbors=[](E n,auto visit){
      if(n==1){visit(0,0,1);visit(1,1,2);}
      if(n==2){visit(1,1,2);visit(2,2,3);}
      if(n==3){visit(2,2,3);visit(3,3,4);}
    };
    auto pocketService=[](E e){return e==1||e==2;};
    check(closedServicePocket(1,2,std::set<E>{1,3},pocketNeighbors,pocketService,[](E){return true;}),"Service pocket returns to proven approach");
    check(!closedServicePocket(1,2,std::set<E>{1},pocketNeighbors,pocketService,[](E){return true;}),"Service pocket open to exterior");
    check(closedServicePocket(1,1,std::set<E>{1},pocketNeighbors,pocketService,[](E){return true;}),"Service self-loop cannot leave approach");
    check(!closedServicePocket(1,2,std::set<E>{1,3},pocketNeighbors,pocketService,[](E){return false;}),"Service pocket outside extent");

  }
  std::cout<<"Native station identity, grouping, sequence alignment and national DDIE source audit self-tests passed\n";
}
void compile(const Graph& graph,const fs::path& graphPath,const fs::path& repo,const fs::path& evidence,
    const fs::path& output,GraphStep geometry,GraphStep stations,GraphStep topology){
  fs::create_directories(output);
  const auto config=repo/"tools/toll-binding-config",assets=repo/"android/native-app/src/main/assets";
  const auto binding=assets/"toll-bindings/Portugal/mainland.csv",retainedFile=config/"portugal-cascais-approaches.source.json";
  const auto brisa=repo/"docs/data/toll-evidence/Portugal/2026-11-08/brisa-ddie-physical-only.pdf",brisal=evidence/"brisal-ddie.pdf";
  check(sha(evidence/"collection-source.json")==captureSha&&sha(retainedFile)==censusSha&&sha(brisa)==brisaSha&&sha(brisal)==brisalSha,
        "Pinned collection or official source bytes changed");
  auto capture=readJson(evidence/"collection-source.json");check(capture.at("sourceSha256")==pbfSha,"Wrong original OSM snapshot");
  std::map<Id,J> current,retained,points,ways;
  for(const auto& p:capture.at("points"))current.emplace(p.at("id").get<Id>(),p);
  const auto retainedSource=readJson(retainedFile);
  for(const auto& p:retainedSource.at("chargeCandidates"))retained.emplace(p.at("id").get<Id>(),p);
  check(retained.size()==735,"Retained census incomplete");
  points=current;for(const auto& [id,p]:retained)points[id]=p;
  for(const auto& w:capture.at("ways"))ways.emplace(w.at("id").get<Id>(),w);
  check(points.size()==739&&!ways.empty(),"Pinned source census incomplete");
  auto original=lines(read(binding));std::vector<std::string> header,oldRows;
  std::map<std::string,std::string> digests;
  std::set<E> covered;std::map<E,std::vector<Event>> events;std::map<E,std::vector<Interval>> intervals;Strings existingEvents;
  for(const auto& l:original){
    if(starts(l,"#")){header.push_back(l);if(starts(l,"# graph.")){auto p=l.find('=');digests[l.substr(8,p-8)]=l.substr(p+1);}continue;}
    if(l.empty()||starts(l,"kind;"))continue;
    auto c=split(l,';');check(c.size()==7,"Invalid original binding row");
    E e=E(std::stoul(c[1]));
    if(c[0]=="coverage")covered.insert(e);
    else if(c[0]=="crossing"){
      events[e].push_back({std::stod(c[4]),c[6],E(std::stoul(c[2])),E(std::stoul(c[3]))});existingEvents.insert(c[6]);oldRows.push_back(l);
    }else if(c[0]=="network"){intervals[e].push_back({E(std::stoul(c[2])),E(std::stoul(c[3])),std::stod(c[4]),std::stod(c[5]),c[6]});oldRows.push_back(l);}
    else throw std::runtime_error("Unknown original binding row");
  }
  const Strings files={"nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin"};
  check(digests.size()==files.size(),"Incomplete graph identity");
  for(const auto& f:files)check(digests.at(f)==sha(graphPath/f),"Wrong graph file "+f);
  std::map<Id,std::string> known;
  auto loadReview=[&](const std::string& file){auto j=readJson(config/file);auto charges=j.value("chargePoints",J::object());for(auto& [id,event]:charges.items()){
    auto n=std::stoull(id);auto s=event.get<std::string>();auto [it,ok]=known.emplace(n,s);check(ok||it->second==s,"Conflicting reviewed node");
  }};
  loadReview("portugal-a5-mainline.json");const auto reviews=readJson(config/"portugal-fixed-corridors.json");
  for(const auto& c:reviews.at("corridors"))loadReview(c.at("review").get<std::string>());
  // Isolated pilot: the published Brisa matrix has Ascendi origins
  // but no A7/A11 destinations. Explicit operator section prices and
  // independent published common-destination fare differences are
  // required before generating any experimental intra-corridor fares.
  // Never modify the shipped catalog in this host association program.
  const char* pilotEnv=std::getenv("ATLAS_NORTH_STATION_PILOT");
  const bool northPilot=pilotEnv&&std::string(pilotEnv)=="1";
  const char* extensionEnv=std::getenv("ATLAS_EXTENDED_STATION_PILOT");
  const bool extendedPilot=northPilot&&extensionEnv&&std::string(extensionEnv)=="1";
  const char* recoveryEnv=std::getenv("ATLAS_RECOVERY_STATION_PILOT");
  const bool recoveryPilot=northPilot&&recoveryEnv&&std::string(recoveryEnv)=="1";
  const char* westEnv=std::getenv("ATLAS_WEST_STATION_PILOT");
  const bool westPilot=recoveryPilot&&westEnv&&std::string(westEnv)=="1";
  J westConfig=J::object(),pinnedAccess=J::object();
  const auto baseFareText=read(assets/"toll-fares/Portugal.csv");
  auto candidateFareText=baseFareText;
  J pilotConfig=J::object();
  if(northPilot){
    pilotConfig=readJson(config/"portugal-north-station-pilot.json");
    check(pilotConfig.at("schemaVersion")==1&&pilotConfig.at("country")=="Portugal"&&
      pilotConfig.at("year")==2026&&pilotConfig.at("status")=="isolated-experimental","Wrong north pilot evidence");
    using Cents=std::array<int,4>;
    std::map<std::pair<std::string,std::string>,Cents> basePairs;
    for(const auto& l:lines(baseFareText)){
      if(!starts(l,std::string(network)+";"))continue;
      auto f=split(l,';');check(f.size()==7,"Invalid published fare row");
      Cents v{};for(size_t k=0;k<4;++k)v[k]=int(std::lround(100.*std::stod(f[k+3])));
      check(basePairs.emplace(std::make_pair(f[1],f[2]),v).second,"Duplicate published fare pair");
    }
    const auto anchor=pilotConfig.at("commonPublishedDestination").get<std::string>();
    J compiled=J::array();std::set<std::pair<std::string,std::string>> added;
    for(const auto& corridor:pilotConfig.at("corridors")){
      const auto& stations=corridor.at("stations");const auto& sections=corridor.at("sections");
      check(stations.size()>=2&&sections.size()+1==stations.size(),"Noncontiguous pilot section list");
      std::vector<Cents> prefix(1,Cents{});
      for(size_t i=0;i<sections.size();++i){
        const auto& s=sections[i];auto a=stations[i].at("code").get<std::string>(),b=stations[i+1].at("code").get<std::string>();
        check(s.at("from")==a&&s.at("to")==b&&s.at("names").size()==s.at("cents").size()&&!s.at("cents").empty(),"Invalid reviewed section endpoints");
        Cents total{};for(const auto& row:s.at("cents")){
          auto p=row.get<Cents>();for(size_t k=0;k<4;++k){check(p[k]>0&&p[k]<10000,"Invalid section price");total[k]+=p[k];}
        }
        const auto& aa=basePairs.at({a,anchor});const auto& bb=basePairs.at({b,anchor});
        auto next=prefix.back();
        for(size_t k=0;k<4;++k){
          check(std::abs(aa[k]-bb[k])==total[k],"Operator section and independent published fare disagree");
          next[k]+=total[k];
        }
        prefix.push_back(next);
        compiled.push_back({{"road",corridor.at("road")},{"from",a},{"to",b},{"sectionCents",total},{"corroboratingDestination",anchor}});
      }
      for(size_t i=0;i<stations.size();++i)for(size_t j=0;j<stations.size();++j){
        if(i==j)continue;
        auto a=stations[i].at("code").get<std::string>(),b=stations[j].at("code").get<std::string>();
        check(!basePairs.count({a,b})&&added.emplace(a,b).second,"Pilot must not overwrite a published fare");
        candidateFareText+=std::string(network)+";"+a+";"+b;
        for(size_t k=0;k<4;++k)candidateFareText+=";"+number(std::abs(prefix[i][k]-prefix[j][k])/100.,2);
        candidateFareText+="\n";
      }
    }
    check(added.size()==32,"Unexpected pilot fare count");
    write(output/"Portugal.north-pilot-fares.csv",candidateFareText);
    writeJson(output/"north-pilot-section-audit.json",J{{"source",pilotConfig.at("source")},{"sections",compiled},{"derivedPairs",added.size()},{"productionPromotion",false}});
  }
  // The western pilot consumes actual operator matrix cells, including
  // explicit zero fares. Never replace a matrix cell by a sum of sections.
  // A21 is separate: all shared original destinations must corroborate
  // the independently published section prices before deriving candidates.
  if(westPilot){
    westConfig=readJson(config/"portugal-west-station-pilot.json");
    check(westConfig.at("schemaVersion")==1&&westConfig.at("country")=="Portugal"&&
      westConfig.at("year")==2026&&westConfig.at("status")=="candidate-only","Wrong western pilot evidence");
    using Cents=std::array<int,4>;
    std::map<std::pair<std::string,std::string>,Cents> basePairs;
    std::set<std::pair<std::string,std::string>> existing;
    for(const auto& l:lines(candidateFareText)){
      if(!starts(l,std::string(network)+";"))continue;
      auto f=split(l,';');check(f.size()==7,"Invalid candidate fare row");
      check(existing.emplace(f[1],f[2]).second,"Duplicate candidate fare pair");
    }
    for(const auto& l:lines(baseFareText)){
      if(!starts(l,std::string(network)+";"))continue;
      auto f=split(l,';');Cents v{};
      for(size_t k=0;k<4;++k)v[k]=int(std::lround(100.*std::stod(f[k+3])));
      basePairs.emplace(std::make_pair(f[1],f[2]),v);
    }
    size_t direct=0,derived=0;J audit=J::array();
    auto append=[&](const std::string& a,const std::string& b,const Cents& v){
      check(a!=b&&existing.emplace(a,b).second,"Western pilot must not overwrite fares");
      candidateFareText+=std::string(network)+";"+a+";"+b;
      for(auto c:v){check(c>=0&&c<10000,"Invalid western pilot fare");candidateFareText+=";"+number(c/100.,2);}
      candidateFareText+="\n";
    };
    for(const auto& corridor:westConfig.at("corridors")){
      const auto& stations=corridor.at("stations");Strings codes;
      for(const auto& station:stations){
        auto code=station.at("code").get<std::string>();
        bool entry=false,exit=false;
        for(const auto& [pair,v]:basePairs){entry|=pair.first==code;exit|=pair.second==code;}
        check(entry&&!exit&&codes.insert(code).second,"Western station is not an unmapped published origin");
      }
      check(codes.size()>=2&&corridor.at("sectionMeters").size()+1==codes.size(),"Invalid western corridor");
      if(corridor.contains("fares")){
        check(corridor.at("fares").size()==codes.size()*(codes.size()-1),"Incomplete operator matrix");
        for(const auto& f:corridor.at("fares")){
          auto a=f.at("entry").get<std::string>(),b=f.at("exit").get<std::string>();
          check(codes.count(a)&&codes.count(b),"Operator matrix contains wrong station");
          append(a,b,f.at("cents").get<Cents>());++direct;
        }
      }else{
        check(corridor.at("road")=="A21"&&corridor.at("sectionCents").size()+1==stations.size(),"Invalid A21 section evidence");
        std::vector<Cents> prefix(1,Cents{});
        for(size_t i=0;i+1<stations.size();++i){
          auto a=stations[i].at("code").get<std::string>(),b=stations[i+1].at("code").get<std::string>();
          auto v=corridor.at("sectionCents")[i].get<Cents>();auto next=prefix.back();
          size_t anchors=0;
          for(const auto& [pair,aa]:basePairs){
            if(pair.first!=a||!basePairs.count({b,pair.second}))continue;
            const auto& bb=basePairs.at({b,pair.second});
            for(size_t k=0;k<4;++k)check(v[k]>0&&std::abs(aa[k]-bb[k])==v[k],"A21 section disagrees with published fares");
            ++anchors;
          }
          check(anchors>=35,"A21 independent corroboration incomplete");
          for(size_t k=0;k<4;++k)next[k]+=v[k];
          prefix.push_back(next);
          audit.push_back({{"from",a},{"to",b},{"sectionCents",v},{"commonPublishedDestinations",anchors}});
        }
        for(size_t i=0;i<stations.size();++i)for(size_t j=0;j<stations.size();++j){
          if(i==j)continue;Cents v{};
          for(size_t k=0;k<4;++k)v[k]=std::abs(prefix[i][k]-prefix[j][k]);
          append(stations[i].at("code").get<std::string>(),stations[j].at("code").get<std::string>(),v);++derived;
        }
      }
    }
    check(direct==56&&derived==6,"Unexpected western pilot fare counts");
    pinnedAccess=readJson(config/"portugal-pinned-access.json");
    check(pinnedAccess.at("country")=="Portugal"&&pinnedAccess.at("year")==2026&&
          pinnedAccess.at("schemaVersion")==1&&pinnedAccess.at("status")=="candidate-only","Invalid access inventory");
    auto roadRows=lines(read(assets/"tolls/Portugal.csv"));
    for(const auto& corridor:pinnedAccess.at("corridors")){
      const auto& stations=corridor.at("stations");
      check(stations.size()>=2&&stations.size()==corridor.at("sectionMeters").size()+1,"Incomplete access sequence");
      if(corridor.at("road")!="A32"){
        for(const auto& a:stations)for(const auto& b:stations)if(a!=b)
          check(basePairs.count({a.at("code").get<std::string>(),b.at("code").get<std::string>()}),"Missing published directed pair");
        continue;
      }
      // Require the original IMT section row and independent agreement
      // with all shared published destinations, for each vehicle class.
      std::vector<Cents> prefix(1,Cents{});
      for(size_t i=1;i<stations.size();++i){
        auto row=corridor.at("sections")[i-1].get<std::string>();
        auto f=split(row,';');
        check(f.size()==7&&f[0]=="A32"&&std::count(roadRows.begin(),roadRows.end(),row)==1&&
          std::lround(1000.*std::stod(f[2]))==corridor.at("sectionMeters")[i-1].get<int>(),"Wrong A32 section");
        Cents v{},next=prefix.back();
        for(size_t k=0;k<4;++k){v[k]=int(std::lround(100.*std::stod(f[k+3])));next[k]+=v[k];}
        auto a=stations[i-1].at("code").get<std::string>(),b=stations[i].at("code").get<std::string>();
        size_t anchors=0;
        for(const auto& [pair,aa]:basePairs)if(pair.first==a&&basePairs.count({b,pair.second})){
          const auto& bb=basePairs.at({b,pair.second});
          for(size_t k=0;k<4;++k)check(v[k]>0&&aa[k]-bb[k]==v[k],"A32 independent price mismatch");
          ++anchors;
        }
        check(anchors==20,"A32 destination coverage changed");
        prefix.push_back(next);
        audit.push_back({{"from",a},{"to",b},{"sectionCents",v},{"commonPublishedDestinations",anchors}});
      }
      for(size_t i=0;i<stations.size();++i)for(size_t j=0;j<stations.size();++j)if(i!=j){
        Cents v{};for(size_t k=0;k<4;++k)v[k]=std::abs(prefix[i][k]-prefix[j][k]);
        append(stations[i].at("code").get<std::string>(),stations[j].at("code").get<std::string>(),v);
      }
    }
    write(output/"Portugal.north-pilot-fares.csv",candidateFareText);
    writeJson(output/"west-pilot-fare-audit.json",J{{"operatorSource",westConfig.at("source")},{"sectionSource",westConfig.at("sectionSource")},
      {"operatorMatrixPairs",direct},{"corroboratedA21Pairs",derived},{"sectionEvidence",audit},{"productionPromotion",false}});
  }
  std::map<std::string,Station> registry;
  auto names=readJson(repo/"docs/data/toll-candidates/Portugal.audit.json").at("stations");
  for(const auto& l:lines(candidateFareText)){
    if(l.empty()||starts(l,"#")||starts(l,"network;"))continue;auto c=split(l,';');check(c.size()==7,"Invalid fare row");
    for(size_t i=1;i<=2;++i){auto& r=registry[c[0]+":"+c[i]];r.roles.insert(i==1?"entry":"exit");if(names.contains(c[i]))for(auto& n:names.at(c[i]))r.names.insert(normalized(n.get<std::string>()));}
  }
  check(registry.size()==168,"Published station identities changed");
  for(const auto& e:existingEvents){auto p=e.find(':');if(p!=std::string::npos&&registry.count(e.substr(p+1)))registry[e.substr(p+1)].mapped.insert(e.substr(0,p));}
  // The earlier projection is an explicitly calibrated hypothesis, not a
  // lane coordinate. All historical groups, including fixed/open-system
  // identities, participate as competing candidates.
  std::unique_ptr<PJ_CONTEXT,decltype(&proj_context_destroy)> ctx(proj_context_create(),proj_context_destroy);
  check(bool(ctx),"PROJ context failed");
  std::unique_ptr<PJ,decltype(&proj_destroy)> raw(proj_create_crs_to_crs(ctx.get(),"EPSG:32629","EPSG:4326",nullptr),proj_destroy);
  check(bool(raw),"PROJ transform failed");
  std::unique_ptr<PJ,decltype(&proj_destroy)> projection(proj_normalize_for_visualization(ctx.get(),raw.get()),proj_destroy);
  check(bool(projection),"PROJ normalization failed");
  auto all=devices(evidence/"brisa-ddie.txt","Brisa",projection.get());auto second=devices(evidence/"brisal-ddie.txt","Brisal",projection.get());all.insert(all.end(),second.begin(),second.end());
  check(all.size()==854,"Official DDIE extraction does not reproduce 854 retained devices");
  std::map<std::string,std::vector<Device>> groups;Strings deviceIds;for(auto& d:all){check(deviceIds.insert(d.id).second,"Duplicate DDIE identity across operators");groups[d.code].push_back(d);}
  J inventory=J::array(),sourceReport=J::array(),supplementalSequences=J::array();
  std::map<std::string,std::map<std::string,std::set<double>>> officialChainages;
  std::set<std::pair<std::string,std::string>> supplementalNamed;
  std::map<std::string,std::set<double>> anonymousChainages;
  size_t importedSources=0,structuredSources=0,extraRows=0;
  const auto sourceDir=output/"official-ddie";
  const auto auditedSources=readJson(config/"portugal-imt-ddie-audited.json");
  check(auditedSources.at("schemaVersion")==1&&auditedSources.at("documents").size()==16,"Invalid pinned DDIE evidence");
  for(const auto& line:lines(read(config/"portugal-imt-ddie-sources.tsv"))){
    if(line.empty()||starts(line,"#"))continue;
    auto c=split(line,'\t');check(c.size()==5,"Invalid national DDIE manifest");
    const auto& key=c[0];const auto& owner=c[1];const auto& format=c[2];
    J report={{"concession",key},{"operator",owner},{"format",format},{"url",c[4]},{"observedRowsReference",std::stoul(c[3])}};
    const auto pdf=sourceDir/(key+".pdf"),txt=sourceDir/(key+".txt"),status=sourceDir/(key+".status");
    if(!fs::exists(pdf)||!fs::exists(txt)){
      report["status"]=fs::exists(status)?read(status):"unavailable";sourceReport.push_back(report);continue;
    }
    ++importedSources;report["sha256"]=sha(pdf);report["textSha256"]=sha(txt);
    const auto& audited=auditedSources.at("documents").at(key);
    check(report["sha256"]==audited.at("sha256"),"DDIE source changed since audit: "+key);
    report["pinnedPdfVerified"]=true;
    if(format=="baseline"){
      const std::string baselineOwner=key=="brisa"?"Brisa":"Brisal";
      check(report["sha256"]==(key=="brisa"?brisaSha:brisalSha),"Baseline official PDF changed");
      size_t count=0;for(auto& d:all)if(d.owner==baselineOwner){
        ++count;J r={{"concession",key},{"sourceId",d.id},{"stationCode",d.code},{"roads",refs(d.road)},{"role",d.role},{"chainageMeters",km(d.chainage)?J(*km(d.chainage)):J(nullptr)},{"coordinate",d.coord?J::array({d.coord->lat,d.coord->lon}):J(nullptr)},{"kind","station_device"},{"parseStatus","structured"}};
        inventory.push_back(r);if(auto k=km(d.chainage))for(auto& road:refs(d.road))officialChainages[road][d.code].insert(*k);
      }
      check(count==audited.at("rows").get<size_t>(),"Baseline row count changed: "+key);
      report["rows"]=count;report["structuredRows"]=count;report["status"]="parsed";++structuredSources;sourceReport.push_back(report);continue;
    }
    size_t count=0,structured=0;std::map<std::string,size_t> occurrences;
    auto extracted=atlas::ticket_inventory::parseAuditedDocument(key,format,read(txt));
    check(extracted.size()==audited.at("rows").get<size_t>(),"Audited source row count changed: "+key);
    for(auto r:extracted){
      ++count;++extraRows;auto sid=r.at("sourceId").get<std::string>();r["concession"]=key;r["sourceRowOccurrence"]=++occurrences[sid];
      if(r.at("parseStatus")=="structured"||r.at("parseStatus")=="chainage_and_coordinate")++structured;
      auto roads=r.at("roads").get<Strings>();
      if(r.at("kind")=="anonymous_collection"&&!r.at("chainageMeters").is_null())
        for(auto& road:roads)anonymousChainages[road].insert(r.at("chainageMeters").get<double>());
      if((r.at("kind")=="named_station"||r.at("kind")=="station_device")&&!r.at("stationCode").is_null()){
        auto code=r.at("stationCode").get<std::string>(),identity=std::string(network)+":"+code;
        r["publishedTicketIdentity"]=registry.count(identity)>0;
        if(registry.count(identity)){
          if(r.contains("name"))for(const auto& road:roads){
            auto label=normalized(r.at("name").get<std::string>());
            if(!label.empty()){registry[identity].names.insert(label);supplementalNamed.insert({road,code});}
          }
          if(!r.at("chainageMeters").is_null())for(auto& road:roads)
            officialChainages[road][code].insert(r.at("chainageMeters").get<double>());
          if(format=="aedl"&&!r.at("coordinate").is_null()&&roads.size()==1&&!r.at("role").is_null()){
            auto role=r.at("role").get<std::string>();
            for(const auto& road:roads)groups[code].push_back({key+":"+sid+":"+std::to_string(occurrences[sid]),code,road,role,owner,
                r.at("chainageMeters").is_null()?"":std::to_string(uint64_t(r.at("chainageMeters").get<double>())),point(r.at("coordinate"))});
          }
        }
      }
      inventory.push_back(std::move(r));
    }
    report["rows"]=count;report["structuredRows"]=structured;
    const auto expected=std::stoul(c[3]);
    report["status"]=count==0?"no_rows":(expected&&count!=expected?"row_count_changed":(structured==count?"parsed":"partial"));
    if(count&&structured==count&&(!expected||expected==count))++structuredSources;
    sourceReport.push_back(report);
  }
  for(const auto& [road,codes]:officialChainages){
    std::vector<std::pair<double,std::string>> ordered;
    for(const auto& [code,positions]:codes){
      if(!registry.count(std::string(network)+":"+code)||positions.empty()||*positions.rbegin()-*positions.begin()>300)continue;
      ordered.emplace_back((*positions.begin()+*positions.rbegin())/2,code);
    }
    std::sort(ordered.begin(),ordered.end());
    std::vector<std::string> ids;std::vector<double> gaps;
    auto flush=[&](){
      if(ids.size()>=3)supplementalSequences.push_back({{"road",road},{"operator","IMT DDIE"},{"stations",ids},{"meters",gaps},{"diagnosticOnly",false},{"source","official_device_chainage"}});
      ids.clear();gaps.clear();
    };
    for(size_t i=0;i<ordered.size();++i){
      if(i&&ordered[i].first-ordered[i-1].first<=300){flush();continue;}
      if(i+1<ordered.size()&&ordered[i+1].first-ordered[i].first<=300){flush();continue;}
      if(!ids.empty())gaps.push_back(ordered[i].first-ordered[i-1].first);
      ids.push_back(ordered[i].second);
    }
    flush();
  }
  writeJson(output/"official-ddie-inventory.json",inventory);
  writeJson(output/"official-ddie-sources.json",sourceReport);
  writeJson(output/"official-ddie-derived-sequences.json",supplementalSequences);
  writeJson(output/"official-ddie-anonymous-chainages.json",anonymousChainages);
  check(sourceReport.size()==16&&importedSources==16,"All 16 audited IMT PDFs required");
  check(inventory.size()==auditedSources.at("sourceRows").get<size_t>(),"National source inventory row count changed");
  std::cout<<"DDIE_IMPORT="<<J({{"sources",sourceReport.size()},{"downloaded",importedSources},{"structuredSources",structuredSources},{"rows",inventory.size()},{"supplementalRows",extraRows},{"derivedSequences",supplementalSequences.size()}}).dump()<<'\n';
  std::map<std::string,double> calibrated;auto a1=readJson(config/"portugal-a1-coimbra-fatima.json"),a1source=readJson(config/"portugal-a1-coimbra-fatima.source.json");
  for(const auto& [node,ev]:a1.at("chargePoints").items()){
    auto c=split(ev.get<std::string>(),':');if(c.size()!=3)continue;
    auto p=point(a1source.at("coordinates").at(node));for(const auto& d:groups[c[2]])if(d.coord){
      auto dist=metres(p,*d.coord);auto it=calibrated.find(c[2]);if(it==calibrated.end()||dist<it->second)calibrated[c[2]]=dist;
    }
  }
  check(std::count_if(calibrated.begin(),calibrated.end(),[](auto& p){return p.second<750;})>=8,"Official coordinate hypothesis failed controls");
  // Native conversion of retained OSM source ways into the same geometry
  // kernel input. No live network source is needed for routine association.
  std::set<Id> stable;for(auto& [id,p]:current)if(!retained.count(id)||metres(gatePoint(p),gatePoint(retained.at(id)))<=2)stable.insert(id);
  std::ostringstream request;request<<std::setprecision(17);
  for(auto& [id,p]:points){auto q=gatePoint(p);request<<"G "<<id<<' '<<q.lat<<' '<<q.lon<<'\n';}
  for(auto& [id,w]:ways){
    auto ns=w.at("nodes").get<std::vector<Id>>();
    if(std::none_of(ns.begin(),ns.end(),[&](Id n){return stable.count(n)&&points.count(n);}))continue;
    request<<"W "<<id<<' '<<w.at("version").get<unsigned>()<<' '<<ns.size()<<'\n';
    for(auto n:ns){auto p=point(capture.at("coordinates").at(std::to_string(n)));request<<p.lat<<' '<<p.lon<<' '<<(stable.count(n)&&points.count(n)?n:0)<<'\n';}
  }
  auto geometryRows=runStep(graph,geometry,output,"geometry",request.str());
  std::map<Id,std::vector<J>> matches;std::map<Id,std::set<E>> near;std::map<Id,std::set<std::pair<E,int64_t>>> seen;
  for(auto& r:geometryRows){auto n=r.at("node").get<Id>();auto e=r.at("edge").get<E>();if(r.at("kind")=="near")near[n].insert(e);
    else if(seen[n].emplace(e,std::llround(r.at("offsetMeters").get<double>()*1000)).second)matches[n].push_back(r);}
  check(std::count_if(matches.begin(),matches.end(),[](auto& p){return p.second.size()==1;})==712,"Pinned geometry regression: expected 712 unique witnesses");
  // P1: recover unresolved nodes using independently retained original
  // way geometry. Preserve the baseline matcher and report alternatives
  // separately until the direction and collection identity are reviewed.
  std::set<Id> unresolved;
  for(const auto& [n,_]:points)if(matches[n].size()!=1)unresolved.insert(n);
  std::ostringstream historical;historical<<std::setprecision(17);
  for(auto n:unresolved){auto q=gatePoint(points.at(n));historical<<"G "<<n<<' '<<q.lat<<' '<<q.lon<<'\n';}
  std::set<std::pair<Id,unsigned>> historicalWays;
  J historySources=J::array();
  for(const auto& entry:reviews.at("corridors")){
    auto review=readJson(config/entry.at("review").get<std::string>());
    if(!review.contains("sourceSha256"))continue;
    auto file=config/entry.at("source").get<std::string>();
    check(sha(file)==review.at("sourceSha256").get<std::string>(),"Historical geometry source hash changed");
    auto src=readJson(file);
    if(!src.contains("ways")||!src.contains("coordinates"))continue;
    const auto& coords=src.at("coordinates");size_t retainedWays=0;
    for(const auto& way:src.at("ways")){
      auto ns=way.at("nodes").get<std::vector<Id>>();
      if(!way.contains("version")||ns.size()<2)continue;
      auto version=way.at("version").get<unsigned>();auto id=way.at("id").get<Id>();
      bool hasGate=false,complete=true;
      for(auto n:ns){
        auto key=std::to_string(n);if(!coords.contains(key)){complete=false;break;}
        if(unresolved.count(n)&&metres(point(coords.at(key)),gatePoint(points.at(n)))<=2.)hasGate=true;
      }
      if(!complete||!hasGate||!historicalWays.emplace(id,version).second)continue;
      historical<<"W "<<id<<' '<<version<<' '<<ns.size()<<'\n';++retainedWays;
      for(auto n:ns){auto q=point(coords.at(std::to_string(n)));
        historical<<q.lat<<' '<<q.lon<<' '<<(unresolved.count(n)&&metres(q,gatePoint(points.at(n)))<=2.?n:0)<<'\n';}
    }
    historySources.push_back({{"source",file.filename().string()},{"ways",retainedWays},{"sha256",sha(file)}});
  }
  std::map<Id,std::map<std::pair<E,int64_t>,J>> historicalMatches;
  if(!historicalWays.empty())for(auto& row:runStep(graph,geometry,output,"historical-geometry",historical.str())){
    if(row.at("kind")!="match")continue;
    auto n=row.at("node").get<Id>();auto e=row.at("edge").get<E>();
    historicalMatches[n].emplace(std::make_pair(e,std::llround(row.at("offsetMeters").get<double>()*1000)),row);
  }
  J geometryRecovery=J::array();size_t recoveredUnique=0;
  for(auto n:unresolved){
    J alternatives=J::array();for(const auto& [_,v]:historicalMatches[n])alternatives.push_back(v);
    recoveredUnique+=alternatives.size()==1;
    geometryRecovery.push_back({{"osmNode",n},{"coordinate",J::array({gatePoint(points.at(n)).lat,gatePoint(points.at(n)).lon})},
      {"nearEdges",near[n]},{"historicalWitnesses",alternatives},{"status",alternatives.size()==1?"historical_unique_candidate":"historical_evidence_insufficient"},{"productionPromotion",false}});
  }
  writeJson(output/"geometry-recovery-worklist.json",geometryRecovery);
  writeJson(output/"geometry-recovery-sources.json",historySources);
  std::cout<<"HISTORICAL_GEOMETRY_AUDIT="<<J({{"unresolved",unresolved.size()},{"historicalWays",historicalWays.size()},{"uniqueCandidates",recoveredUnique},{"productionPromotion",false}}).dump()<<'\n';
  std::set<E> cuts;for(const auto& [e,_]:events)cuts.insert(e);for(const auto& [_,vs]:matches)for(auto& v:vs)cuts.insert(v.at("edge").get<E>());
  request.str("");request.clear();for(auto e:cuts)request<<"B "<<e<<'\n';
  for(auto& [n,vs]:matches)if(vs.size()==1){auto& v=vs.front();request<<"S "<<n<<' '<<v.at("edge")<<' '<<v.at("fromNode")<<' '<<v.at("toNode")<<'\n';}
  auto tracesRows=runStep(graph,stations,output,"stations",request.str());std::map<Id,J> traces;for(auto& t:tracesRows)traces[t.at("node").get<Id>()]=t;
  std::map<Id,std::set<E>> unknownByNode;std::map<E,std::set<Id>> edgeNodes;std::set<E> uncertain;size_t controls=0,roles=0;
  for(const auto& [n,vs]:matches)for(const auto& v:vs)edgeNodes[v.at("edge").get<E>()].insert(n);
  J reviewedOffsetAudit=J::array();size_t reconciledOffsets=0;
  for(auto& [n,p]:points){
    auto& vs=matches[n];bool confirmed=false;
    for(auto& v:vs){
      auto e=v.at("edge").get<E>();
      if(!known.count(n)||!events.count(e))continue;
      for(const auto& event:events.at(e)){
        if(event.id!=known.at(n)||event.from!=v.at("fromNode")||event.to!=v.at("toNode"))continue;
        const double measured=v.at("offsetMeters"),delta=std::abs(measured-event.offset);
        // Existing exact-hash, reviewed source-node identity remains the
        // authority. The new continuous geometry witness can differ by
        // centimetres due to length normalization. Allow at most 20 cm
        // only for a unique node, edge and event; retain the old offset.
        const bool sameUniqueCrossing=vs.size()==1&&edgeNodes.at(e).size()==1&&events.at(e).size()==1&&
          measured>=0&&measured<v.at("lengthMeters").get<double>()&&
          event.offset>=0&&event.offset<v.at("lengthMeters").get<double>()&&
          std::abs(graph.edge(e).distanceDm/10.-v.at("lengthMeters").get<double>())<1e-6;
        if(delta<.02||(sameUniqueCrossing&&delta<=.20)){
          confirmed=true;
          if(delta>=.02){
            ++reconciledOffsets;
            reviewedOffsetAudit.push_back({{"osmNode",n},{"edge",e},{"event",event.id},{"reviewedOffsetMeters",event.offset},{"measuredOffsetMeters",measured},{"differenceMeters",delta},{"reviewedOffsetRetained",true}});
          }
        }
      }
    }
    if(!confirmed){if(vs.empty()){unknownByNode[n]=near[n];uncertain.insert(near[n].begin(),near[n].end());}else for(auto& v:vs)unknownByNode[n].insert(v.at("edge").get<E>());}
    if(traces.count(n)&&!traces[n].at("role").get<std::string>().empty()){
      ++roles;
      if(known.count(n)&&(starts(known.at(n),"entry:")||starts(known.at(n),"exit:"))){
        ++controls;check(starts(known.at(n),traces[n].at("role").get<std::string>()+":"),"Previously reviewed station role contradicted");
      }
    }
  }
  check(controls==25&&roles==371,"Pinned directed-role regression");
  writeJson(output/"reviewed-offset-reconciliation.json",reviewedOffsetAudit);
  J recoveryConfig=J::object();
  if(recoveryPilot){
    recoveryConfig=readJson(config/"portugal-station-recovery.json");
    check(recoveryConfig.at("schemaVersion")==1&&recoveryConfig.at("country")=="Portugal"&&
      recoveryConfig.at("year")==2026&&recoveryConfig.at("status")=="candidate-only","Wrong recovery evidence");
    const auto fixedConfig=readJson(config/"portugal-fixed-facility-targets.json");
    std::set<Id> fixedNodes;
    for(const auto& f:fixedConfig.at("facilities"))for(const auto& l:f.at("lanes"))fixedNodes.insert(l.at("node").get<Id>());
    auto mainSide=[](const J& side){
      return side.at("mainlines").size()==1&&!side.at("outside").get<bool>()&&
        !side.at("truncated").get<bool>()&&side.at("paidOnly").get<bool>();
    };
    auto retrySide=[](const J& side){
      return side.at("mainlines").empty()&&side.at("truncated").get<bool>();
    };
    std::ostringstream retry;
    for(auto e:cuts)retry<<"B "<<e<<'\n';
    std::map<Id,std::string> requested;
    for(const auto& [n,t]:traces){
      if(t.at("role")!=""||known.count(n)||fixedNodes.count(n)||matches[n].size()!=1)continue;
      const auto& v=matches[n].front();auto e=v.at("edge").get<E>();const auto g=graph.edge(e);
      if(uncertain.count(e)||covered.count(e)||events.count(e)||edgeNodes[e].size()!=1||
        ((g.attributes>>24)&0x7fU)!=1||!(graph.roadFlags(g.road)&2u))continue;
      const auto& before=t.at("before");const auto& after=t.at("after");
      std::string role;
      if(retrySide(before)&&mainSide(after))role="entry";
      if(mainSide(before)&&retrySide(after))role="exit";
      if(role.empty())continue;
      retry<<"R "<<n<<' '<<e<<' '<<v.at("fromNode").get<E>()<<' '<<v.at("toNode").get<E>()<<'\n';
      requested.emplace(n,role);
    }
    J audit=J::array();size_t recovered=0;
    if(!requested.empty())for(const auto& t:runStep(graph,stations,output,"station-role-recovery",retry.str())){
      auto n=t.at("node").get<Id>();const auto& old=traces.at(n);auto role=requested.at(n);
      const auto paidKey=role=="entry"?"after":"before",outsideKey=role=="entry"?"before":"after";
      const auto& paid=t.at(paidKey);const auto& outside=t.at(outsideKey);
      // The paid-side witness must remain exactly the same, and the
      // previously truncated exterior must close without any mainline.
      // No new station ID, fare or graph coverage is created here.
      bool valid=t.at("role")==role&&paid==old.at(paidKey)&&outside.at("outside").get<bool>()&&
        outside.at("mainlines").empty()&&!outside.at("truncated").get<bool>();
      auto oldRefs=old.at(outsideKey).at("outsideRefs").get<Strings>();
      auto newRefs=outside.at("outsideRefs").get<Strings>();
      if(!std::includes(newRefs.begin(),newRefs.end(),oldRefs.begin(),oldRefs.end()))valid=false;
      audit.push_back({{"osmNode",n},{"edge",t.at("edge")},{"previous",old},{"retry",t},
        {"directionRecovered",valid},{"productionPromotion",false}});
      if(valid){traces[n]=t;++recovered;}
    }
    writeJson(output/"station-role-recovery-audit.json",audit);
    std::cout<<"STATION_ROLE_RECOVERY_AUDIT="<<J({{"attempted",requested.size()},{"recoveredDirections",recovered},{"productionPromotion",false}}).dump()<<'\n';
  }
  J aliasAudit=J::array();
  auto reviewedAlias=[&](const Lane& l,const J& point,const J& way)->std::string{
    if(!recoveryPilot||!l.eligible||l.known)return "";
    const auto& tags=way.at("tags");
    if(tags.value("oneway",std::string{})!="yes"||tags.value("highway",std::string{})!="motorway_link")return "";
    // The existing unique coordinate + official-role filter has already
    // selected this code. Bind the independent spelling exception only
    // to the observed source way and exterior road, not to other
    // destinations with similar words.
    for(const auto& alias:recoveryConfig.at("aliases")){
      if(alias.at("road")!=l.road||alias.at("code")!=l.code||
        alias.value("role",std::string("exit"))!=l.role||
        point.at("tags").value("name",std::string{})!=alias.value("expectedName",std::string{})||
        tags.value("destination",std::string{})!=alias.at("destination").get<std::string>()||
        tags.value("destination:ref",std::string{})!=alias.at("destinationRef").get<std::string>()||
        !l.trace.at(l.role=="entry"?"before":"after").at("outsideRefs").get<Strings>().count(alias.at("exteriorRef").get<std::string>()))continue;
      for(const auto& n:alias.at("nodes")){
        if(n.at("node").get<Id>()!=l.node||n.at("way")!=l.match.at("sourceWay")||
           (n.contains("edge")&&(n.at("edge")!=l.edge||n.at("from")!=l.from||n.at("to")!=l.to)))continue;
        J audit={{"osmNode",l.node},{"edge",l.edge},{"station",l.code},{"road",l.road},{"role",l.role},
          {"sourceWay",l.match.at("sourceWay")},{"officialCandidates",l.choices},{"sourceDestination",alias.at("destination")},
          {"sourceName",point.at("tags").value("name",std::string{})},{"exteriorRef",alias.at("exteriorRef")},{"productionPromotion",false}};
        // An identity is not sufficient for activation. Keep known
        // navigation failures in the worklist; never hide a failing
        // pair while retaining its charge event in a release.
        if(alias.contains("deferredReason")){
          audit["status"]="deferred_route_proof";audit["reason"]=alias.at("deferredReason");
          aliasAudit.push_back(std::move(audit));return "";
        }
        audit["status"]="matched";aliasAudit.push_back(std::move(audit));
        return alias.contains("expectedName")?"reviewed_scoped_named_lane_alias":"reviewed_scoped_exit_alias";
      }
    }
    return "";
  };
  std::vector<Lane> lanes;J rejected=J::array();
  std::map<std::string,std::vector<size_t>> byStation;
  for(auto& [n,p]:points){
    if(matches[n].size()!=1||!traces.count(n)||traces[n].at("role")==""){
      if(!known.count(n))rejected.push_back({{"osmNode",n},{"reason",matches[n].size()!=1?"geometry":"local_direction"}});
      continue;
    }
    const auto& t=traces[n];auto role=t.at("role").get<std::string>();const auto& paid=t.at(role=="entry"?"after":"before");
    const auto roads=paid.at("mainlines").get<Strings>();
    if(roads.size()!=1)continue;
    auto q=gatePoint(p);J choices=J::array();std::string code;
    for(auto& [k,ds]:groups){
      double distance=1e20;Strings ids;
      for(auto& d:ds)if(d.role==role&&d.coord&&intersects(roads,refs(d.road))){distance=std::min(distance,metres(q,*d.coord));ids.insert(d.id);}
      if(distance<=1500){choices.push_back({{"stationId",k},{"meters",distance},{"devices",ids}});code=k;}
    }
    if(choices.size()!=1||!registry.count(std::string(network)+":"+code)||!registry.at(std::string(network)+":"+code).roles.count(role)){
      if(!known.count(n))rejected.push_back({{"osmNode",n},{"reason","official_identity_missing_or_ambiguous"},{"officialCandidates",choices},{"role",role}});
      continue;
    }
    auto& v=matches[n].front();E e=v.at("edge").get<E>();
    Lane l;l.node=n;l.edge=e;l.from=v.at("fromNode").get<E>();l.to=v.at("toNode").get<E>();l.offset=v.at("offsetMeters");l.length=v.at("lengthMeters");l.pos=q;l.role=role;l.code=code;l.road=*roads.begin();l.name=p.at("tags").value("name",std::string{});l.match=v;l.trace=t;l.choices=choices;
    l.evidence=directEvidence(registry.at(std::string(network)+":"+code).names,p,ways.at(v.at("sourceWay").get<Id>()),role);
    l.known=known.count(n)&&known.at(n)==role+":"+network+":"+code;
    if(l.known)l.evidence="previous_reviewed_identity";
    l.eligible=!known.count(n)&&!covered.count(e)&&!events.count(e)&&!uncertain.count(e)&&edgeNodes[e].size()==1&&l.offset>=0&&l.offset<l.length&&
      (p.at("tags").value("barrier",std::string{})=="toll_booth"||p.at("tags").value("highway",std::string{})=="toll_gantry");
    if(l.evidence.empty())l.evidence=reviewedAlias(l,p,ways.at(v.at("sourceWay").get<Id>()));
    byStation[code+":"+l.road].push_back(lanes.size());lanes.push_back(std::move(l));
  }
  if(recoveryPilot){
    writeJson(output/"station-reviewed-alias-audit.json",aliasAudit);
    size_t matched=0,deferred=0;
    for(const auto& row:aliasAudit){if(row.at("status")=="matched")++matched;else ++deferred;}
    std::cout<<"STATION_REVIEWED_ALIAS_AUDIT="<<J({{"matchedLanes",matched},{"deferredLanes",deferred},{"productionPromotion",false}}).dump()<<'\n';
  }
  // Sequence evidence is computed from all directed physical lanes,
  // including ones rejected by the old coordinate-only identity filter.
  // Source station names and official section lengths are independent of
  // the graph; topology determines order and the actual distances.
  struct Physical {
    std::string road;std::vector<Lane> lanes;std::set<E> nodes;
    Strings codes,anchors;bool entry=false,exit=false,conflict=false;
  };
  std::vector<Physical> physical;
  auto sequenceConfig=readJson(config/"portugal-ticket-corridor-sequences.json");
  check(sequenceConfig.at("schemaVersion")==1&&sequenceConfig.at("year")==2026,"Wrong sequence evidence version");
  auto sequences=sequenceConfig.at("sequences");
  for(const auto& seq:supplementalSequences)sequences.push_back(seq);
  std::map<std::string,Strings> sequenceCodes;
  for(const auto& seq:sequences){
    auto road=seq.at("road").get<std::string>();
    for(auto& c:seq.at("stations")){
      auto code=c.get<std::string>();check(registry.count(std::string(network)+":"+code),"Unknown tariff identity in corridor sequence "+code);
      sequenceCodes[road].insert(code);
    }
  }
  auto exterior=[](const Lane& l){return l.trace.at(l.role=="entry"?"before":"after").value("outsideRefs",Strings{});};
  auto compatible=[&](const Lane& a,const Lane& b){
    auto ar=exterior(a),br=exterior(b);
    return a.road==b.road&&metres(a.pos,b.pos)<=150&&(ar.empty()||br.empty()||intersects(ar,br));
  };
  for(auto& [n,p]:points){
    if(matches[n].size()!=1||!traces.count(n)||traces[n].at("role")=="")continue;
    const auto& t=traces[n];auto role=t.at("role").get<std::string>();const auto& paid=t.at(role=="entry"?"after":"before");
    auto roads=paid.at("mainlines").get<Strings>();
    if(roads.size()!=1||!sequenceCodes.count(*roads.begin()))continue;
    const auto& v=matches[n].front();Lane l;l.node=n;l.edge=v.at("edge");l.from=v.at("fromNode");l.to=v.at("toNode");l.offset=v.at("offsetMeters");l.length=v.at("lengthMeters");
    l.role=role;l.road=*roads.begin();l.pos=gatePoint(p);l.name=p.at("tags").value("name",std::string{});l.match=v;l.trace=t;
    l.eligible=!known.count(n)&&!covered.count(l.edge)&&!events.count(l.edge)&&!uncertain.count(l.edge)&&edgeNodes[l.edge].size()==1&&l.offset>=0&&l.offset<l.length&&
      (p.at("tags").value("barrier",std::string{})=="toll_booth"||p.at("tags").value("highway",std::string{})=="toll_gantry");
    Strings plausible,exact;
    bool fixedKnown=false;
    if(known.count(n)){
      auto c=split(known.at(n),':');
      if(c.size()==3&&c[0]==role&&c[1]==network){plausible.insert(c[2]);exact.insert(c[2]);}
      else fixedKnown=true;
    }
    const auto& way=ways.at(v.at("sourceWay").get<Id>());
    // All official groups (including competing fixed facilities) can
    // constrain identity. Missing coordinates do not create a match.
    Strings geographic;
    for(const auto& [code,ds]:groups){
      for(const auto& d:ds)if(d.role==role&&d.coord&&refs(d.road).count(l.road)&&metres(l.pos,*d.coord)<=1500){geographic.insert(code);break;}
    }
    for(const auto& code:sequenceCodes.at(l.road)){
      const auto& station=registry.at(std::string(network)+":"+code);
      if(!station.roles.count(role))continue;
      if(!geographic.empty()&&!geographic.count(code))continue;
      plausible.insert(code);
      auto evidence=directEvidence(station.names,p,way,role);
      if(!evidence.empty())exact.insert(code);
    }
    if(fixedKnown)plausible.clear();
    if(known.count(n)&&!fixedKnown){
      auto c=split(known.at(n),':');plausible={c[2]};exact=plausible;
    }
    // A nonempty collection name is a restriction, never silently replaced
    // by an unrelated official identity inferred from distance.
    if(!l.name.empty()&&!known.count(n))plausible=exact;
    if(exact.size()==1){l.code=*exact.begin();l.evidence=known.count(n)?"previous_reviewed_identity":"exact_corridor_name_or_destination";}
    l.choices=plausible;l.known=known.count(n)>0;
    std::vector<size_t> candidates;
    for(size_t i=0;i<physical.size();++i)if(physical[i].road==l.road&&
      std::all_of(physical[i].lanes.begin(),physical[i].lanes.end(),[&](const Lane& a){return compatible(l,a);}))candidates.push_back(i);
    // Complete-link clustering; no merge across ambiguous neighboring
    // interchanges. An ambiguous cluster is ineligible as an anchor.
    if(candidates.size()>1){for(auto i:candidates)physical[i].conflict=true;continue;}
    if(candidates.empty()){Physical cluster;cluster.road=l.road;physical.push_back(std::move(cluster));candidates.push_back(physical.size()-1);}
    auto& pgroup=physical[candidates.front()];
    if(pgroup.lanes.empty())pgroup.codes=plausible;
    else{Strings intersection;std::set_intersection(pgroup.codes.begin(),pgroup.codes.end(),plausible.begin(),plausible.end(),std::inserter(intersection,intersection.begin()));pgroup.codes=std::move(intersection);}
    if(exact.size()==1)pgroup.anchors.insert(*exact.begin());
    pgroup.conflict=pgroup.conflict||fixedKnown||pgroup.anchors.size()>1;
    auto ns=paid.value("mainlineNodes",std::set<E>{});pgroup.nodes.insert(ns.begin(),ns.end());
    pgroup.entry|=role=="entry";pgroup.exit|=role=="exit";pgroup.lanes.push_back(std::move(l));
  }
  // Existing named matches remain the baseline. This stage contributes
  // only sequence-supported proposals, not a production binding.
  J sequenceProof=J::array();std::map<Id,std::set<std::string>> sequenceVotes;
  std::map<Id,Lane> sequenceLanes;std::map<Id,Strings> sequenceMethods;size_t windows=0;
  size_t directOfficialGroups=0;
  std::map<std::pair<std::string,std::string>,size_t> namedClusterCount;
  for(const auto& p:physical)if(!p.conflict&&p.entry&&p.exit&&p.anchors.size()==1)
    ++namedClusterCount[{p.road,*p.anchors.begin()}];
  for(const auto& p:physical){
    if(p.conflict||!p.entry||!p.exit||p.anchors.size()!=1)continue;
    auto code=*p.anchors.begin();auto k=std::make_pair(p.road,code);
    if(!supplementalNamed.count(k)||namedClusterCount[k]!=1||!p.codes.count(code))continue;
    ++directOfficialGroups;
    for(auto& l:p.lanes)if(l.eligible){
      sequenceVotes[l.node].insert(code);sequenceLanes[l.node]=l;
      sequenceMethods[l.node].insert("official_station_name_and_directed_group");
    }
  }
  for(const auto& seq:sequences){
    auto road=seq.at("road").get<std::string>();auto ids=seq.at("stations").get<std::vector<std::string>>();
    auto gaps=seq.at("meters").get<std::vector<double>>();check(gaps.size()+1==ids.size(),"Wrong official section sequence");
    std::vector<double> chain{0.};for(double g:gaps){check(g>0&&std::isfinite(g),"Invalid section length");chain.push_back(chain.back()+g);}
    const bool diagnostic=seq.value("diagnosticOnly",false);
    std::vector<size_t> candidates;for(size_t i=0;i<physical.size();++i){
      auto& p=physical[i];if(p.road==road&&!p.conflict&&p.entry&&p.exit&&!p.nodes.empty()&&!p.codes.empty())candidates.push_back(i);
    }
    std::map<size_t,size_t> anchors;
    for(size_t i=0;i<ids.size();++i){
      std::vector<size_t> matches;
      for(auto j:candidates){auto& p=physical[j];if(p.anchors==Strings{ids[i]}&&p.codes.count(ids[i]))matches.push_back(j);}
      if(matches.size()==1)anchors[i]=matches.front();
    }
    // Cache directed mainline distances within each corridor. Never use
    // straight-line distance as the ordering oracle.
    std::map<std::pair<size_t,size_t>,std::optional<double>> distances;
    auto dist=[&](size_t a,size_t b){
      auto key=std::make_pair(a,b);auto it=distances.find(key);
      if(it!=distances.end())return it->second;
      return distances.emplace(key,corridorDistance(graph,physical[a].nodes,physical[b].nodes,road,150000)).first->second;
    };
    auto agrees=[](double a,double b){return std::abs(a-b)<=std::max(650.,b*.06);};
    for(auto left=anchors.begin();left!=anchors.end();++left){
      auto right=std::next(left);if(right==anchors.end())break;
      size_t li=left->first,ri=right->first,a=left->second,b=right->second;
      double span=chain[ri]-chain[li];if(ri<=li+1||a==b||span>120000)continue;
      auto ab=dist(a,b),ba=dist(b,a);
      if(!ab||!ba||!agrees(*ab,span)||!agrees(*ba,span))continue;
      ++windows;
      struct Located{size_t cluster;double along;};
      std::vector<Located> ordered;
      for(auto c:candidates){
        if(c==a||c==b)continue;
        auto ac=dist(a,c),ca=dist(c,a),cb=dist(c,b),bc=dist(b,c);
        if(!ac||!ca||!cb||!bc)continue;
        if(!agrees(*ac+*cb,*ab)||!agrees(*bc+*ca,*ba))continue;
        double along=(*ac+*ca)/2;
        if(along>200&&along<span-200)ordered.push_back({c,along});
      }
      std::sort(ordered.begin(),ordered.end(),[](auto& x,auto& y){return x.along<y.along;});
      // Nearly coincident different physical clusters are not reliably
      // ordered; skip this window rather than impose an arbitrary order.
      bool tied=false;for(size_t j=1;j<ordered.size();++j)if(ordered[j].along-ordered[j-1].along<150)tied=true;
      if(tied||ordered.empty())continue;
      const double inf=std::numeric_limits<double>::infinity();
      std::vector<std::vector<double>> cost(ri-li-1,std::vector<double>(ordered.size(),inf));
      for(size_t i=li+1;i<ri;++i){
        double expected=chain[i]-chain[li],remaining=chain[ri]-chain[i];
        for(size_t j=0;j<ordered.size();++j){
          auto c=ordered[j].cluster;auto& p=physical[c];
          if(!p.codes.count(ids[i])||(!p.anchors.empty()&&!p.anchors.count(ids[i])))continue;
          auto ac=dist(a,c),ca=dist(c,a),cb=dist(c,b),bc=dist(b,c);
          if(!agrees(*ac,expected)||!agrees(*ca,expected)||!agrees(*cb,remaining)||!agrees(*bc,remaining))continue;
          cost[i-li-1][j]=(std::abs(*ac-expected)+std::abs(*ca-expected)+std::abs(*cb-remaining)+std::abs(*bc-remaining))/(4*std::max(650.,span*.06));
        }
      }
      auto best=atlas::ticket_sequence::align(cost,ordered.size());
      for(auto m:best.matches){
        auto code=ids[li+1+m.official];auto c=ordered[m.physical].cluster;
        double margin=atlas::ticket_sequence::margin(cost,ordered.size(),best,m);
        const bool strong=margin>=1.0&&!diagnostic;
        auto& p=physical[c];J ns=J::array();for(auto& l:p.lanes)ns.push_back(l.node);
        sequenceProof.push_back({{"road",road},{"stationId",code},{"leftAnchor",ids[li]},{"rightAnchor",ids[ri]},{"expectedFromLeftMeters",chain[li+1+m.official]-chain[li]},{"graphFromLeftMeters",ordered[m.physical].along},{"alignmentMargin",margin},{"diagnosticOnly",diagnostic},{"strongCandidate",strong},{"osmNodes",ns}});
        if(strong)for(auto& l:p.lanes)if(l.eligible){
          sequenceVotes[l.node].insert(code);sequenceLanes[l.node]=l;sequenceMethods[l.node].insert("two_anchor_sequence_alignment");
        }
      }
    }
  }
  writeJson(output/"sequence-alignment-witnesses.json",sequenceProof);
  size_t sequenceAddedLanes=0;
  for(auto& [n,votes]:sequenceVotes){
    if(votes.size()!=1)continue;auto l=sequenceLanes.at(n);auto code=*votes.begin();
    auto method=sequenceMethods[n].count("official_station_name_and_directed_group")?"official_station_name_and_directed_group":"two_anchor_sequence_alignment";
    // Existing unique coordinate-based evidence is not overwritten.
    auto it=std::find_if(lanes.begin(),lanes.end(),[&](const Lane& a){return a.node==n;});
    if(it!=lanes.end()){if(it->code!=code)continue;if(it->evidence.empty())it->evidence=method;continue;}
    l.code=code;l.evidence=method;
    byStation[code+":"+l.road].push_back(lanes.size());lanes.push_back(std::move(l));++sequenceAddedLanes;
  }
  // P2: recover named station groups when projected DDIE coordinates
  // contradict the original OSM collection name. Identity is confirmed
  // against the published station registry and official chainage on an
  // independent directed motorway path, not against a radius.
  struct NamedGroup{
    std::string road,code;
    std::vector<Lane> members;
    std::set<E> mainlineNodes;
    bool entry=false,exit=false,exactCollection=false,conflict=false;
  };
  std::map<std::pair<std::string,std::string>,NamedGroup> namedGroups;
  std::map<Id,Lane> directedPool;
  std::map<Id,Strings> directCodes;
  std::set<Id> reservedFixedNodes;
  const auto fixedReservationConfig=readJson(config/"portugal-fixed-facility-targets.json");
  for(const auto& f:fixedReservationConfig.at("facilities"))
    for(const auto& l:f.at("lanes"))reservedFixedNodes.insert(l.at("node").get<Id>());
  auto hasOfficialRole=[&](const std::string& code,const std::string& road,const std::string& role){
    auto it=groups.find(code);
    if(it!=groups.end()&&std::any_of(it->second.begin(),it->second.end(),[&](const Device& d){
      return d.role==role&&refs(d.road).count(road)>0&&bool(km(d.chainage));}))return true;
    // Ascendi and some other operators publish named stations, not
    // individual lane directions. The fare registry establishes that
    // a role exists; the directed graph trace establishes the role of
    // the physical lane. Neither is sufficient independently.
    const auto r=officialChainages.find(road);
    const auto id=registry.find(std::string(network)+":"+code);
    return supplementalNamed.count({road,code})&&id!=registry.end()&&id->second.roles.count(role)&&
      r!=officialChainages.end()&&r->second.count(code)&&!r->second.at(code).empty();
  };
  for(const auto& [n,p]:points){
    if(reservedFixedNodes.count(n)||matches[n].size()!=1||!traces.count(n))continue;
    const auto& t=traces.at(n);auto role=t.at("role").get<std::string>();if(role!="entry"&&role!="exit")continue;
    const auto& paid=t.at(role=="entry"?"after":"before");auto roads=paid.at("mainlines").get<Strings>();
    if(roads.size()!=1)continue;
    const auto& v=matches[n].front();const auto& way=ways.at(v.at("sourceWay").get<Id>());
    Lane l;l.node=n;l.edge=v.at("edge");l.from=v.at("fromNode");l.to=v.at("toNode");l.offset=v.at("offsetMeters");l.length=v.at("lengthMeters");
    l.role=role;l.road=*roads.begin();l.pos=gatePoint(p);l.name=p.at("tags").value("name",std::string{});l.match=v;l.trace=t;
    l.eligible=!known.count(n)&&!covered.count(l.edge)&&!events.count(l.edge)&&!uncertain.count(l.edge)&&edgeNodes[l.edge].size()==1&&l.offset>=0&&l.offset<l.length&&
      (p.at("tags").value("barrier",std::string{})=="toll_booth"||p.at("tags").value("highway",std::string{})=="toll_gantry");
    l.known=known.count(n)>0;
    Strings codes;
    for(const auto& [identity,station]:registry){
      if(!starts(identity,std::string(network)+":")||!station.roles.count(role))continue;
      auto code=identity.substr(identity.find(':')+1);
      if(!hasOfficialRole(code,l.road,role))continue;
      if(!directEvidence(station.names,p,way,role).empty())codes.insert(code);
    }
    if(l.known){
      auto ev=split(known.at(n),':');
      if(ev.size()!=3||ev[0]!=role||ev[1]!=network)continue;
      codes={ev[2]};
    }
    directCodes[n]=codes;
    directedPool.emplace(n,l);
    if(codes.size()!=1)continue;
    auto code=*codes.begin();l.code=code;
    l.evidence=l.known?"previous_reviewed_identity":directEvidence(registry.at(std::string(network)+":"+code).names,p,way,role);
    auto& g=namedGroups[{l.road,code}];g.road=l.road;g.code=code;
    g.exactCollection|=l.known||l.evidence=="exact_collection_name";
    if(!std::all_of(g.members.begin(),g.members.end(),[&](const Lane& a){return compatible(l,a);}))g.conflict=true;
    g.members.push_back(l);
  }
  // Recover anonymous parallel lanes only where they are compatible with
  // every named lane and with no other named station cluster.
  std::map<Id,std::vector<std::pair<std::string,std::string>>> membership;
  for(const auto& [n,l]:directedPool){
    if(!l.eligible||!l.name.empty()||!directCodes.at(n).empty())continue;
    for(const auto& [key,g]:namedGroups){
      if(g.conflict||g.members.empty()||g.road!=l.road||!hasOfficialRole(g.code,g.road,l.role))continue;
      if(!std::all_of(g.members.begin(),g.members.end(),[&](const Lane& a){return compatible(l,a);}))continue;
      membership[n].push_back(key);
    }
  }
  for(const auto& [n,choices]:membership)if(choices.size()==1){
    auto& g=namedGroups.at(choices.front());auto l=directedPool.at(n);l.code=g.code;
    if(std::all_of(g.members.begin(),g.members.end(),[&](const Lane& a){return compatible(l,a);}))g.members.push_back(std::move(l));
    else g.conflict=true;
  }
  for(auto& [key,g]:namedGroups)for(const auto& l:g.members){
    g.entry|=l.role=="entry";g.exit|=l.role=="exit";
    const auto nodes=l.trace.at(l.role=="entry"?"after":"before").value("mainlineNodes",std::set<E>{});
    g.mainlineNodes.insert(nodes.begin(),nodes.end());
  }
  auto stationChainage=[&](const NamedGroup& g)->std::optional<double>{
    auto r=officialChainages.find(g.road);if(r==officialChainages.end())return {};
    auto k=r->second.find(g.code);if(k==r->second.end()||k->second.empty()||*k->second.rbegin()-*k->second.begin()>300.)return {};
    return (*k->second.begin()+*k->second.rbegin())*.5;
  };
  // A pairwise cache avoids recomputing the same directed mainline
  // distances for every triangle. Two matching distances from a target
  // are not enough: the two independent anchor groups must also agree
  // with each other, and each must have its own original name witness.
  using NamedKey=std::pair<std::string,std::string>;
  struct NamedSpacing{double expected,forward,reverse;};
  std::map<std::pair<NamedKey,NamedKey>,std::optional<NamedSpacing>> namedSpacingCache;
  auto spacing=[&](const NamedKey& ka,const NamedKey& kb)->std::optional<NamedSpacing>{
    if(ka==kb||ka.first!=kb.first)return {};
    const auto key=std::make_pair(ka,kb);
    auto cached=namedSpacingCache.find(key);
    if(cached!=namedSpacingCache.end())return cached->second;
    const auto& a=namedGroups.at(ka);const auto& b=namedGroups.at(kb);
    auto ac=stationChainage(a),bc=stationChainage(b);
    std::optional<NamedSpacing> result;
    if(ac&&bc&&!a.conflict&&!b.conflict&&a.entry&&a.exit&&b.entry&&b.exit&&
       !a.mainlineNodes.empty()&&!b.mainlineNodes.empty()){
      const double gap=std::abs(*ac-*bc);
      if(gap>=1000.&&gap<=110000.){
        const auto tolerance=std::max(650.,gap*.06);
        auto ab=corridorDistance(graph,a.mainlineNodes,b.mainlineNodes,a.road,gap+tolerance,true);
        auto ba=corridorDistance(graph,b.mainlineNodes,a.mainlineNodes,a.road,gap+tolerance,true);
        if(ab&&ba&&std::abs(*ab-gap)<=tolerance&&std::abs(*ba-gap)<=tolerance)
          result=NamedSpacing{gap,*ab,*ba};
      }
    }
    namedSpacingCache.emplace(key,result);
    namedSpacingCache.emplace(std::make_pair(kb,ka),result?
      std::optional<NamedSpacing>{NamedSpacing{result->expected,result->reverse,result->forward}}:std::nullopt);
    return result;
  };
  auto hasIndependentName=[](const NamedGroup& g){
    return std::any_of(g.members.begin(),g.members.end(),[](const Lane& l){
      return l.known||l.evidence=="exact_collection_name"||l.evidence=="exact_exit_destination_or_ref";
    });
  };
  J namedGroupAudit=J::array();size_t namedAdded=0,namedCorrected=0,namedCertifiedGroups=0;
  std::map<std::string,size_t> namedNewByRoad;
  for(auto& [key,g]:namedGroups){
    auto chain=stationChainage(g);
    if(g.conflict||!g.entry||!g.exit||!chain||g.mainlineNodes.empty())continue;
    J corroboration=J::array(),triangles=J::array();size_t reviewedAnchors=0;
    std::vector<NamedKey> anchors;
    bool lower=false,upper=false;
    for(const auto& [otherKey,other]:namedGroups){
      if(key==otherKey||!hasIndependentName(other))continue;
      auto ck=stationChainage(other);auto witness=spacing(key,otherKey);
      if(!ck||!witness)continue;
      bool reviewed=std::any_of(other.members.begin(),other.members.end(),[](const Lane& l){return l.known;});
      anchors.push_back(otherKey);reviewedAnchors+=reviewed;
      if(other.exactCollection){lower|=*ck<*chain;upper|=*ck>*chain;}
      corroboration.push_back({{"station",other.code},{"officialDistanceMeters",witness->expected},
        {"forwardMeters",witness->forward},{"reverseMeters",witness->reverse},{"previouslyReviewed",reviewed},
        {"exactCollectionName",other.exactCollection}});
    }
    bool strongTriangle=false;
    for(size_t i=0;i<anchors.size();++i)for(size_t j=i+1;j<anchors.size();++j){
      const auto& a=namedGroups.at(anchors[i]);const auto& b=namedGroups.at(anchors[j]);
      auto cross=spacing(anchors[i],anchors[j]);if(!cross)continue;
      // Exact independent station labels are required at all three
      // physical groups. Both anchors may lie on the same side of an
      // end station. A named exit is sufficient only in a mutually
      // corroborated triangle; no nearest-distance identity fallback.
      if(!hasIndependentName(g))continue;
      strongTriangle=true;
      triangles.push_back({{"anchorA",a.code},{"anchorB",b.code},{"expectedMeters",cross->expected},
        {"forwardMeters",cross->forward},{"reverseMeters",cross->reverse}});
    }
    bool identityProven=strongTriangle||(lower&&upper)||(g.exactCollection&&reviewedAnchors>0);
    J ns=J::array();
    if(identityProven)++namedCertifiedGroups;
    for(auto l:g.members){
      ns.push_back({{"osmNode",l.node},{"edge",l.edge},{"role",l.role},{"eligible",l.eligible},{"evidence",l.evidence}});
      if(!identityProven||!l.eligible)continue;
      auto it=std::find_if(lanes.begin(),lanes.end(),[&](const Lane& a){return a.node==l.node;});
      if(!l.evidence.empty())l.evidence="named_group_and_official_bidirectional_chainage";
      l.choices=J::array({J({{"stationId",g.code},{"evidence","named_group_and_chainage"}})});
      if(it!=lanes.end()){
        if(it->code==g.code){
          if(it->evidence.empty()&&!l.evidence.empty())it->evidence=l.evidence;
          continue;
        }
        // The old projected DDIE coordinate can identify the next
        // interchange instead of the observed collection. Replace
        // ONLY an unreviewed, unnamed coordinate-only hypothesis,
        // with a mutually corroborated three-station proof. Never
        // overwrite a reviewed or directly named conflicting event.
        if(!strongTriangle||it->known||!it->eligible||!it->evidence.empty()||known.count(l.node))continue;
        ns.back()["supersededCoordinateHypothesis"]=it->code;
        *it=std::move(l);++namedCorrected;++namedNewByRoad[g.road];
        continue;
      }
      lanes.push_back(std::move(l));++namedAdded;++namedNewByRoad[g.road];
    }
    namedGroupAudit.push_back({{"road",g.road},{"station",g.code},{"members",ns},{"exactCollectionName",g.exactCollection},
      {"identityProven",identityProven},{"chainageMeters",*chain},{"corroboratingAnchors",corroboration},
      {"mutuallyCorroboratedTriangles",triangles},{"productionPromotion",false}});
  }
  // Corrections change the station key; rebuild once rather than retain
  // a stale reference to the old coordinate-only identity.
  byStation.clear();
  for(size_t i=0;i<lanes.size();++i)byStation[lanes[i].code+":"+lanes[i].road].push_back(i);
  writeJson(output/"named-group-chainage-audit.json",namedGroupAudit);
  std::cout<<"NAMED_GROUP_CHAINAGE_AUDIT="<<J({{"groups",namedGroups.size()},{"identityProvenGroups",namedCertifiedGroups},
    {"newLanes",namedAdded},{"correctedCoordinateHypotheses",namedCorrected},{"newOrCorrectedByRoad",namedNewByRoad},{"productionPromotion",false}}).dump()<<'\n';
  // Pilot station identity hypotheses come from the retained exact
  // source-way IDs, local exit destinations and paired entry ramps.
  // All lanes must still agree with the live distributed graph and
  // independently extracted DDIE chainage. No distance-only gate match.
  if(northPilot){
    J pilotAudit=J::array();
    J stationCorridors=pilotConfig.at("corridors");
    if(extendedPilot)for(const auto& corridor:pilotConfig.at("existingFareCorridors"))stationCorridors.push_back(corridor);
    if(westPilot)for(const auto& corridor:westConfig.at("corridors"))stationCorridors.push_back(corridor);
    if(westPilot)for(const auto& corridor:pinnedAccess.at("corridors"))stationCorridors.push_back(corridor);
    for(const auto& corridor:stationCorridors){
      auto road=corridor.at("road").get<std::string>();
      std::vector<std::vector<Lane>> stationLanes;
      std::vector<std::set<E>> anchors;
      std::vector<double> chainages;
      bool corridorProven=true;
      const bool scopedAccess=corridor.value("pinnedAccess",false);
      const bool westernCorridor=corridor.value("westPilot",false)||scopedAccess;
      const bool existingFareCorridor=!corridor.contains("sections")&&!westernCorridor;
      std::vector<bool> validStations;
      std::vector<bool> independentAnchors;
      for(const auto& station:corridor.at("stations")){
        bool stationProven=true,independentAnchor=false;
        auto code=station.at("code").get<std::string>();
        std::vector<Lane> found;std::set<E> ns;Strings rolesFound;
        auto official=officialChainages.find(road);
        if(westernCorridor){
          const auto& st=registry.at(std::string(network)+":"+code);
          check(st.names.count(station.at("officialName").get<std::string>())&&st.roles==Strings{"entry","exit"},
            "Western pilot identity not present in the published registry");
          double gap=chainages.empty()?0.:corridor.at("sectionMeters")[chainages.size()-1].get<double>();
          check(chainages.empty()||(gap>0.&&gap<50000.),"Invalid western published section length");
          if(scopedAccess&&road!="A32"){
            check(hasOfficialRole(code,road,"entry")&&hasOfficialRole(code,road,"exit"),"Missing directed DDIE evidence");
            if(!chainages.empty()){
              const auto& prev=corridor.at("stations")[chainages.size()-1].at("code").get<std::string>();
              const auto& a=officialChainages.at(road).at(prev);
              const auto& b=officialChainages.at(road).at(code);
              check(!a.empty()&&!b.empty()&&std::abs(std::abs(*a.begin()-*b.begin())-gap)<1.0,"DDIE station spacing changed");
            }
          }
          chainages.push_back(chainages.empty()?0.:chainages.back()+gap);
        }else{
        check(official!=officialChainages.end()&&official->second.count(code)&&
          (supplementalNamed.count({road,code})||(existingFareCorridor&&
            hasOfficialRole(code,road,"entry")&&hasOfficialRole(code,road,"exit"))),
          "Missing independent named operator chainage");
        const auto& kmValues=official->second.at(code);
        check(!kmValues.empty()&&*kmValues.rbegin()-*kmValues.begin()<=300.,"Ambiguous operator station chainage");
        chainages.push_back((*kmValues.begin()+*kmValues.rbegin())*.5);
        }
        for(const auto& item:station.at("lanes")){
          const auto n=item.at("node").get<Id>();
          const auto e=item.at("edge").get<E>();auto role=item.at("role").get<std::string>();
          if(!points.count(n)||matches[n].size()!=1||!traces.count(n)||reservedFixedNodes.count(n)||
             known.count(n)||covered.count(e)||events.count(e)||uncertain.count(e)||edgeNodes[e].size()!=1){stationProven=false;continue;}
          const auto& v=matches[n].front();const auto& t=traces.at(n);
          if(v.at("edge").get<E>()!=e||v.at("sourceWay")!=item.at("way")||t.at("role")!=role){stationProven=false;continue;}
          const auto& paid=t.at(role=="entry"?"after":"before");
          const auto& tags=ways.at(v.at("sourceWay").get<Id>()).at("tags");
          if(paid.at("mainlines").get<Strings>()!=Strings{road}||
             tags.value("oneway",std::string{})!="yes"||tags.value("highway",std::string{})!="motorway_link"){stationProven=false;continue;}
          if(westernCorridor){
            const auto& outside=t.at(role=="entry"?"before":"after");
            if(!outside.at("outside").get<bool>()||outside.at("truncated").get<bool>()||
              outside.at("outsideRefs").get<Strings>()!=item.at("outsideRefs").get<Strings>()||
              points.at(n).at("tags").value("name",std::string{})!=item.at("gateName").get<std::string>()||
              tags.value("destination",std::string{})!=item.at("destination").get<std::string>()||
              tags.value("destination:ref",std::string{})!=item.at("destinationRef").get<std::string>()){
              stationProven=false;continue;
            }
            // Scoped source-name review is pinned to each observed lane,
            // not inferred from proximity. Marinha Grande Sul requires
            // independently named neighbours and matching section lengths.
            if(station.at("independentName").get<bool>()&&role=="exit"&&
               (!item.at("destination").get<std::string>().empty()||
                !item.at("gateName").get<std::string>().empty()))independentAnchor=true;
          }else if(existingFareCorridor){
            const auto& outside=t.at(role=="entry"?"before":"after");
            auto ext=station.at("expectedExteriorRef").get<std::string>();
            if(!outside.at("outsideRefs").get<Strings>().count(ext)||
              (role=="exit"&&(tags.value("destination",std::string{})!=station.at("expectedExitDestination").get<std::string>()||
               tags.value("destination:ref",std::string{})!=station.value("expectedExitDestinationRef",ext)))){stationProven=false;continue;}
            // A unique official geographic identity OR an exact source
            // exit name independently anchors this physical station.
            // A bad coordinate cannot alone select a different code.
            Strings nearCodes;
            for(const auto& [otherCode,ds]:groups){
              for(const auto& d:ds)if(d.role==role&&d.coord&&refs(d.road).count(road)&&metres(gatePoint(points.at(n)),*d.coord)<=1500.){
                nearCodes.insert(otherCode);break;
              }
            }
            auto evidence=directEvidence(registry.at(std::string(network)+":"+code).names,points.at(n),ways.at(v.at("sourceWay").get<Id>()),role);
            // A scoped access alias is independent of the wrong DDIE
            // coordinate only if its canonical published fare name is
            // still present and the exact source destination and
            // exterior reference above match. The bidirectional spacing
            // proof across the whole corridor remains mandatory.
            const bool scopedOfficialName=role=="exit"&&station.contains("officialName")&&
              registry.at(std::string(network)+":"+code).names.count(station.at("officialName").get<std::string>());
            if(nearCodes==Strings{code}||!evidence.empty()||scopedOfficialName)independentAnchor=true;
            if(!nearCodes.empty()&&!nearCodes.count(code)){stationProven=false;continue;}
          }else if(!directEvidence(registry.at(std::string(network)+":"+code).names,points.at(n),ways.at(v.at("sourceWay").get<Id>()),role).empty()){
            independentAnchor=true;
          }
          Lane l;l.node=n;l.edge=e;l.from=v.at("fromNode");l.to=v.at("toNode");l.offset=v.at("offsetMeters");l.length=v.at("lengthMeters");
          l.role=role;l.road=road;l.code=code;l.pos=gatePoint(points.at(n));l.name=points.at(n).at("tags").value("name",std::string{});
          l.match=v;l.trace=t;l.eligible=l.offset>=0&&l.offset<l.length;
          l.evidence=scopedAccess?"pinned_directed_access_and_published_section":westernCorridor?"retained_west_named_access_imt_section_pilot":"retained_named_access_and_operator_chainage_pilot";
          l.choices=J::array({J{{"stationId",code},{"evidence",l.evidence}}});
          if(!l.eligible||!std::all_of(found.begin(),found.end(),[&](const Lane& a){return groupWitness(a,l);})){stationProven=false;continue;}
          auto nodes=paid.at("mainlineNodes").get<std::set<E>>();ns.insert(nodes.begin(),nodes.end());
          rolesFound.insert(role);found.push_back(std::move(l));
        }
        if(rolesFound!=Strings{"entry","exit"}||found.size()!=station.at("lanes").size()||ns.empty())stationProven=false;
        if(existingFareCorridor&&!independentAnchor)stationProven=false;
        corridorProven&=stationProven;
        validStations.push_back(stationProven);independentAnchors.push_back(independentAnchor);
        stationLanes.push_back(std::move(found));anchors.push_back(std::move(ns));
      }
      // Compare the actual clipped collection-to-collection distance
      // when the minimum mainline anchor distance disagrees. Never
      // widen the official tolerance. Use legal directed turns and
      // exclude all intermediate observed or uncertain collections.
      // These distances corroborate identity only; the later paid
      // approach closure and actual price replay remain mandatory.
      auto gateSpacing=[&](size_t a,size_t b,double gap,double tol){
        J proof=J::array();std::optional<double> best;
        for(const auto& entry:stationLanes[a])if(entry.role=="entry")
          for(const auto& exit:stationLanes[b])if(exit.role=="exit"){
            using atlas::ticket_corridor::Lane;
            auto r=atlas::ticket_corridor::exactLanePath(graph,Lane{entry.edge,entry.from,entry.to},Lane{exit.edge,exit.from,exit.to},
              gap+tol+entry.length+exit.length,120000,[&](E e,E from,E to){
                if(e==entry.edge||e==exit.edge)return true;
                if(cuts.count(e)||uncertain.count(e)||events.count(e))return false;
                const auto v=graph.edge(e);const auto flags=graph.roadFlags(v.road);
                const auto rr=refs(graph.road(v.road).ref);
                if(((v.attributes>>24)&0x7fU)!=1)return false;
                if(!(flags&2u))return rr==Strings{road};
                if(!rr.empty()&&rr!=Strings{road})return false;
                auto near=[&](Point p){return (metres(p,entry.pos)<=3000.||metres(p,exit.pos)<=3000.);};
                return near(graph.point(from))&&near(graph.point(to));
              });
            if(!r.path){proof.push_back({{"entryEdge",entry.edge},{"exitEdge",exit.edge},{"rejected",r.reason}});continue;}
            double clipped=r.path->meters-entry.offset-(exit.length-exit.offset);
            double mainline=0.;
            for(const auto& step:r.path->steps){
              if(step.edge==entry.edge||step.edge==exit.edge)continue;
              const auto v=graph.edge(step.edge);
              if(!(graph.roadFlags(v.road)&2u))mainline+=v.distanceDm/10.;
            }
            if(clipped<=0.||mainline<=0.)continue;
            proof.push_back({{"entryEdge",entry.edge},{"exitEdge",exit.edge},{"clippedMeters",clipped},
              {"mainlineMeters",mainline},{"accessMeters",clipped-mainline},{"agrees",std::abs(clipped-gap)<=tol}});
            // Select the shortest legal crossing distance, not the
            // alternative whose length happens to fit the target.
            if(!best||clipped<*best)best=clipped;
          }
        return std::make_pair(best,proof);
      };
      // Published interchange distances refer to the junction, not the
      // shortest merge-to-diverge gap. Measure like-for-like distances on
      // both carriageways. Require both ramp roles and keep the original
      // section tolerance; never extrapolate from a single direction.
      auto junctionSpacing=[&](size_t a,size_t b,double gap)->std::optional<double>{
        auto nodes=[&](size_t index,const std::string& role){
          std::set<E> out;
          for(const auto& lane:stationLanes[index])if(lane.role==role){
            auto ns=lane.trace.at(role=="entry"?"after":"before").at("mainlineNodes").get<std::set<E>>();
            out.insert(ns.begin(),ns.end());
          }
          return out;
        };
        auto merge=corridorDistance(graph,nodes(a,"entry"),nodes(b,"entry"),road,gap+2000.,true);
        auto diverge=corridorDistance(graph,nodes(a,"exit"),nodes(b,"exit"),road,gap+2000.,true);
        if(!merge||!diverge||std::abs(*merge-*diverge)>1300.)return {};
        return (*merge+*diverge)*.5;
      };
      auto exactExitName=[&](size_t i){
        const auto& station=corridor.at("stations")[i];
        auto name=station.at("officialName").get<std::string>();
        for(const auto& lane:station.at("lanes"))if(lane.at("role")=="exit"){
          if(normalized(lane.at("gateName").get<std::string>())==name)return true;
          for(const auto& s:split(lane.at("destination").get<std::string>(),';'))
            if(normalized(s)==name)return true;
        }
        return false;
      };
      J spacingProof=J::array();std::vector<bool> validSections;
      for(size_t i=1;i<anchors.size();++i){
        double gap=std::abs(chainages[i]-chainages[i-1]),tol=std::max(650.,gap*.06);
        auto ab=corridorDistance(graph,anchors[i-1],anchors[i],road,gap+tol,true);
        auto ba=corridorDistance(graph,anchors[i],anchors[i-1],road,gap+tol,true);
        bool ok=ab&&ba&&std::abs(*ab-gap)<=tol&&std::abs(*ba-gap)<=tol;
        J row={{"from",corridor.at("stations")[i-1].at("code")},{"to",corridor.at("stations")[i].at("code")},
          {"expectedMeters",gap},{"toleranceMeters",tol},{"forwardMeters",ab?J(*ab):J(nullptr)},
          {"reverseMeters",ba?J(*ba):J(nullptr)},{"mainlineAgrees",ok}};
        // The independent IMT named section length is published to
        // 0.1 km. Only use it when it agrees with the exact DDIE
        // chainage within its stated rounding precision and both
        // directed graph distances pass the unchanged tolerance.
        // This is a second official length, not an arbitrary increase
        // of the tolerance and never a way to repair a wrong identity.
        if(extendedPilot&&!ok&&validStations[i-1]&&validStations[i]&&
           independentAnchors[i-1]&&independentAnchors[i]&&
           existingFareCorridor&&ab&&ba&&corridor.contains("independentSectionLengths")){
          const auto& spec=corridor.at("independentSectionLengths");
          check(spec.at("year")==2026&&spec.at("precisionMeters")==100,"Invalid independent section source");
          for(const auto& section:spec.at("sections")){
            if(section.at("from")!=row.at("from")||section.at("to")!=row.at("to"))continue;
            double declared=section.at("meters").get<double>();
            if(std::abs(declared-gap)>50.||declared<=0.)continue;
            const double tolerance=std::max(650.,declared*.06);
            if(std::abs(*ab-declared)<=tolerance&&std::abs(*ba-declared)<=tolerance){
              ok=true;row["independentNamedSectionMeters"]=declared;
              row["independentNamedSectionSource"]=spec.at("source");
              row["independentNamedSectionAgrees"]=true;
            }
          }
        }
        if(extendedPilot&&!ok&&validStations[i-1]&&validStations[i]){
          auto [forward,forwardProof]=gateSpacing(i-1,i,gap,tol);
          auto [reverse,reverseProof]=gateSpacing(i,i-1,gap,tol);
          ok=forward&&reverse&&std::abs(*forward-gap)<=tol&&std::abs(*reverse-gap)<=tol;
          row["gateForwardMeters"]=forward?J(*forward):J(nullptr);row["gateReverseMeters"]=reverse?J(*reverse):J(nullptr);
          row["gateForwardPaths"]=forwardProof;row["gateReversePaths"]=reverseProof;
        }
        // IMT section length (tariff basis) and DDIE device chainage
        // measure different endpoints. Only use the latter for geometry.
        if(!ok&&scopedAccess&&road=="A32"&&ab&&ba&&validStations[i-1]&&validStations[i]){
          auto physical=[&](size_t idx)->std::optional<double>{
            std::set<double> km;Strings roles;
            for(const auto& r:inventory){
              if(r.value("concession","")!="douro-litoral"||r.value("kind","")!="station_device"||
                 r.at("stationCode")!=corridor.at("stations")[idx].at("code"))continue;
              km.insert(r.at("chainageMeters").get<double>());
              roles.insert(r.at("role").get<std::string>());
            }
            if(km.size()!=1||roles!=Strings{"entry","exit"})return {};
            return *km.begin();
          };
          auto a=physical(i-1),b=physical(i);
          if(a&&b&&*b>*a){
            double spacing=*b-*a;
            row["deviceSpacingMeters"]=spacing;
            ok=std::abs(spacing-gap)<=100.&&std::abs(*ab-spacing)<=tol&&std::abs(*ba-spacing)<=tol;
            row["deviceSpacingAgrees"]=ok;
          }
        }
        if(!ok&&westernCorridor&&(corridor.contains("fares")||scopedAccess)&&validStations[i-1]&&validStations[i]&&
           independentAnchors[i-1]&&independentAnchors[i]&&ab&&ba){
          auto forward=junctionSpacing(i-1,i,gap),reverse=junctionSpacing(i,i-1,gap);
          row["junctionForwardMeters"]=forward?J(*forward):J(nullptr);
          row["junctionReverseMeters"]=reverse?J(*reverse):J(nullptr);
          ok=forward&&reverse&&*forward>=*ab&&*reverse>=*ba&&
             std::abs(*forward-gap)<=tol&&std::abs(*reverse-gap)<=tol;
          row["junctionAgrees"]=ok;
        }
        ok=ok&&validStations[i-1]&&validStations[i];
        corridorProven&=ok;validSections.push_back(ok);row["agrees"]=ok;spacingProof.push_back(std::move(row));
      }
      // A broken adjacency must not invalidate an independently
      // anchored contiguous subcorridor. Require >=3 groups and >=2
      // independent identities for partial recovery; all route and
      // matcher checks below still apply to every eligible lane pair.
      if(westernCorridor&&std::count(independentAnchors.begin(),independentAnchors.end(),true)<2) corridorProven=false;
      std::vector<bool> acceptedStations(stationLanes.size(),corridorProven);
      J components=J::array();
      if(extendedPilot&&!corridorProven){
        for(size_t first=0;first<stationLanes.size();){
          size_t last=first;
          while(last+1<stationLanes.size()&&validSections[last])++last;
          size_t identities=0;bool valid=true;
          for(size_t i=first;i<=last;++i){identities+=independentAnchors[i];valid&=validStations[i];}
          // A two-station component cannot rely on inferred sequence identity.
          // Require literal source matches at BOTH ends, both published fare
          // cells, and the original bidirectional mainline spacing check.
          const bool namedPair=westernCorridor&&(corridor.contains("fares")||scopedAccess)&&last==first+1&&
            identities==2&&valid&&spacingProof.at(first).at("mainlineAgrees").get<bool>()&&
            exactExitName(first)&&exactExitName(last);
          bool accepted=valid&&identities>=2&&(last-first+1>=3||namedPair);
          for(size_t i=first;i<=last;++i)acceptedStations[i]=accepted;
          components.push_back({{"first",corridor.at("stations")[first].at("code")},{"last",corridor.at("stations")[last].at("code")},
            {"independentAnchors",identities},{"exactNamedPair",namedPair},{"accepted",accepted}});
          first=last+1;
        }
      }
      size_t inserted=0;
      for(size_t i=0;i<stationLanes.size();++i)if(acceptedStations[i])for(auto& l:stationLanes[i]){
        auto it=std::find_if(lanes.begin(),lanes.end(),[&](const Lane& a){return a.node==l.node;});
        if(it!=lanes.end()){
          // No overwrite of a reviewed or named contradictory event.
          if(it->known||(!it->evidence.empty()&&it->code!=l.code))continue;
          *it=std::move(l);
        }else lanes.push_back(std::move(l));
        ++inserted;
      }
      pilotAudit.push_back({{"road",road},{"identityAndChainageProven",corridorProven},
        {"insertedLanes",inserted},{"spacing",spacingProof},{"stationValidity",validStations},
        {"independentAnchors",independentAnchors},{"acceptedStations",acceptedStations},{"components",components}});
    }
    byStation.clear();for(size_t i=0;i<lanes.size();++i)byStation[lanes[i].code+":"+lanes[i].road].push_back(i);
    writeJson(output/"north-pilot-station-audit.json",pilotAudit);
    std::cout<<"NORTH_PILOT_STATIONS="<<pilotAudit.dump()<<'\n';
  }
  // National expansion from the authenticated successful reference.
  // Examine every missing published identity in a single batch. A
  // hypothesis needs independent identity evidence and two immutable
  // reference stations forming a mutually corroborated chainage
  // triangle. New hypotheses never become anchors in the same pass.
  if(const char* root=std::getenv("ATLAS_CERTIFIED_REFERENCE")){
    const fs::path base(root);
    check(sha(base/"release-candidate-events.json")=="9a8130084e7d87a9ce8117d834b7e4cef13493680c7906dd64ac93a6c80f652b"&&
          sha(base/"station-candidates.json")=="b3c52d8e15b0089048932d2ca8b396c0383952777c5b728a803e4e93822e7e6f"&&
          sha(base/"national-station-missing-roles.json")=="dc7572a63fa031b6c7d18c7c78b2f1c5f2d4b0d4fe9312fb48ad5d589e4f0ebc",
          "National expansion reference changed");
    const auto missing=readJson(base/"national-station-missing-roles.json");
    std::set<std::string> missingIds;for(const auto& row:missing)missingIds.insert(row.at("station").get<std::string>());
    using Key=std::pair<std::string,std::string>;
    struct Reference{std::set<E> nodes;Strings roles;};
    std::map<Key,Reference> references;
    std::map<Id,std::string> frozen;
    auto addReference=[&](const J& row){
      const auto n=row.at("osmNode").get<Id>();
      auto event=row.at("event").get<std::string>();auto fields=split(event,':');
      if(fields.size()!=3||fields[1]!=network||missingIds.count(fields[1]+":"+fields[2]))return;
      if(matches[n].size()!=1||!traces.count(n)||matches[n].front()!=row.at("graphWitness"))return;
      const auto& t=traces.at(n);
      if(t.at("role")!=fields[0])return;
      const auto& paid=t.at(fields[0]=="entry"?"after":"before");
      auto roads=paid.at("mainlines").get<Strings>();
      if(roads.size()!=1)return;
      auto ns=paid.at("mainlineNodes").get<std::set<E>>();
      if(ns.empty())return;
      auto& a=references[{*roads.begin(),fields[2]}];
      a.nodes.insert(ns.begin(),ns.end());a.roles.insert(fields[0]);
      frozen[n]=event;
    };
    for(const auto& row:readJson(base/"release-candidate-events.json"))addReference(row);
    for(const auto& row:readJson(base/"station-candidates.json"))
      if(row.at("alreadyReviewed").get<bool>())addReference(row);
    auto chain=[&](const Key& k)->std::optional<double>{
      auto r=officialChainages.find(k.first);if(r==officialChainages.end())return {};
      auto v=r->second.find(k.second);
      if(v==r->second.end()||v->second.empty()||*v->second.rbegin()-*v->second.begin()>300.)return {};
      return (*v->second.begin()+*v->second.rbegin())*.5;
    };
    struct Gap{double expected,forward,reverse;};
    auto gapProof=[&](const Key& a,const std::set<E>& an,const Key& b,const std::set<E>& bn)->std::optional<Gap>{
      if(a==b||a.first!=b.first||an.empty()||bn.empty())return {};
      auto x=chain(a),y=chain(b);if(!x||!y)return {};
      double gap=std::abs(*x-*y);if(gap<1000.||gap>110000.)return {};
      double tol=std::max(650.,gap*.06);
      auto ab=corridorDistance(graph,an,bn,a.first,gap+tol,true);
      auto ba=corridorDistance(graph,bn,an,a.first,gap+tol,true);
      if(!ab||!ba||std::abs(*ab-gap)>tol||std::abs(*ba-gap)>tol)return {};
      return Gap{gap,*ab,*ba};
    };
    std::map<std::pair<Key,Key>,bool> referencePairs;
    auto referenceAgrees=[&](const Key& a,const Key& b){
      auto key=std::minmax(a,b);auto k=std::make_pair(key.first,key.second);
      auto it=referencePairs.find(k);if(it!=referencePairs.end())return it->second;
      return referencePairs.emplace(k,bool(gapProof(a,references.at(a).nodes,b,references.at(b).nodes))).first->second;
    };
    std::map<Id,const Lane*> priorLanes;
    for(const auto& l:lanes)priorLanes[l.node]=&l;
    struct Hypothesis{size_t physicalIndex;Key key;J evidence;};
    std::vector<Hypothesis> hypotheses;
    std::map<size_t,size_t> physicalVotes;
    std::map<std::string,size_t> identityVotes;
    std::map<std::string,J> work;
    for(const auto& row:missing){
      auto id=row.at("station").get<std::string>();
      work[id]=J{{"identity",id},{"officialRoads",row.at("officialRoads")},
        {"requiredRoles",row.at("requiredRoles")},{"physicalCandidates",J::array()},
        {"status",row.at("officialRoads").empty()?"missing_official_corridor":"no_strong_physical_match"}};
    }
    for(size_t i=0;i<physical.size();++i){
      const auto& p=physical[i];
      if(p.conflict||!p.entry||!p.exit||p.nodes.empty()||p.codes.empty())continue;
      for(const auto& code:p.codes){
        const std::string id=std::string(network)+":"+code;Key k{p.road,code};
        if(!missingIds.count(id)||!chain(k)||!hasOfficialRole(code,p.road,"entry")||!hasOfficialRole(code,p.road,"exit"))continue;
        if(!p.anchors.empty()&&p.anchors!=Strings{code})continue;
        bool independentName=p.anchors==Strings{code};Strings geographicRoles;
        bool conflict=false;J members=J::array();
        for(const auto& l:p.lanes){
          members.push_back({{"node",l.node},{"edge",l.edge},{"role",l.role}});
          if(!l.eligible||frozen.count(l.node)||reservedFixedNodes.count(l.node)){conflict=true;break;}
          auto old=priorLanes.find(l.node);
          if(old!=priorLanes.end()&&(!old->second->evidence.empty()||old->second->known)){conflict=true;break;}
          Strings geo;
          for(const auto& [other,ds]:groups)for(const auto& d:ds)
            if(d.role==l.role&&d.coord&&refs(d.road).count(p.road)&&metres(l.pos,*d.coord)<=1500.){
              geo.insert(other);break;
            }
          if(!geo.empty()&&!geo.count(code)){conflict=true;break;}
          if(geo==Strings{code})geographicRoles.insert(l.role);
        }
        if(conflict)continue;
        J audit={{"road",p.road},{"station",code},{"members",members},{"independentName",independentName},
          {"geographicRoles",geographicRoles},{"anchorWitnesses",J::array()}};
        if(!independentName&&geographicRoles!=Strings{"entry","exit"}){
          audit["status"]="insufficient_independent_identity";work[id]["physicalCandidates"].push_back(audit);continue;
        }
        std::vector<Key> anchors;
        for(const auto& [a,ref]:references){
          if(ref.roles!=Strings{"entry","exit"})continue;
          auto proof=gapProof(k,p.nodes,a,ref.nodes);if(!proof)continue;
          anchors.push_back(a);
          audit["anchorWitnesses"].push_back({{"station",a.second},{"expectedMeters",proof->expected},
            {"forwardMeters",proof->forward},{"reverseMeters",proof->reverse}});
        }
        bool triangle=false;
        for(size_t a=0;a<anchors.size()&&!triangle;++a)
          for(size_t b=a+1;b<anchors.size()&&!triangle;++b)if(referenceAgrees(anchors[a],anchors[b])){
            triangle=true;audit["independentTriangle"]={anchors[a].second,anchors[b].second};
          }
        audit["status"]=triangle?"strong_hypothesis":"missing_independent_chainage_triangle";
        work[id]["physicalCandidates"].push_back(audit);
        if(triangle){
          hypotheses.push_back({i,k,audit});++physicalVotes[i];++identityVotes[id];
        }
      }
    }
    // A one-to-one assignment, not a greedy nearest-station match.
    // Every ambiguous group or identity remains deferred.
    size_t accepted=0,added=0;
    for(const auto& h:hypotheses){
      auto id=std::string(network)+":"+h.key.second;
      if(physicalVotes[h.physicalIndex]!=1||identityVotes[id]!=1){work[id]["status"]="ambiguous_assignment";continue;}
      const auto& p=physical[h.physicalIndex];
      for(auto l:p.lanes){
        l.code=h.key.second;l.evidence="immutable_reference_two_anchor_national_alignment";
        l.choices=J::array({J{{"stationId",l.code},{"evidence",l.evidence}}});
        auto it=std::find_if(lanes.begin(),lanes.end(),[&](const Lane& a){return a.node==l.node;});
        if(it!=lanes.end()){
          check(it->evidence.empty()&&!it->known&&it->eligible,"National hypothesis overwrites proven identity");
          *it=std::move(l);
        }else lanes.push_back(std::move(l));
        ++added;
      }
      ++accepted;work[id]["status"]="candidate_pending_route_certification";
    }
    J audit=J::array();std::map<std::string,size_t> counts;
    for(auto& [id,row]:work){++counts[row.at("status").get<std::string>()];audit.push_back(std::move(row));}
    writeJson(output/"national-remaining-identity-audit.json",audit);
    std::cout<<"NATIONAL_REMAINING_IDENTITY_AUDIT="<<J({{"identities",work.size()},{"referenceGroups",references.size()},
      {"physicalGroups",physical.size()},{"strongHypotheses",hypotheses.size()},{"acceptedCandidates",accepted},{"candidateLanes",added},
      {"statusCounts",counts},{"productionPromotion",false}}).dump()<<'\n';
    byStation.clear();for(size_t i=0;i<lanes.size();++i)byStation[lanes[i].code+":"+lanes[i].road].push_back(i);
  }
  // Chainage comparisons use actual directed motorway paths, not straight
  // line distances. They are evidence only; a matching spacing does not
  // independently authorize a monetary event.
  struct Group{std::string code,road;double km;std::set<E> nodes;bool named;};
  std::vector<Group> corridorGroups;
  for(auto& [_,is]:byStation){
    auto& first=lanes[is.front()];std::set<double> kms;std::set<E> ns;bool anchor=false;
    for(auto& d:groups[first.code])if(refs(d.road).count(first.road))if(auto k=km(d.chainage))kms.insert(*k);
    if(kms.empty()||*kms.rbegin()-*kms.begin()>300)continue;
    for(auto i:is){auto& l=lanes[i];anchor=anchor||!l.evidence.empty();auto nodes=l.trace.at(l.role=="entry"?"after":"before").value("mainlineNodes",std::set<E>{});ns.insert(nodes.begin(),nodes.end());}
    if(!ns.empty())corridorGroups.push_back({first.code,first.road,(*kms.begin()+*kms.rbegin())/2,ns,anchor});
  }
  std::sort(corridorGroups.begin(),corridorGroups.end(),[](auto& a,auto& b){return std::tie(a.road,a.km,a.code)<std::tie(b.road,b.km,b.code);});
  J chainages=J::array();
  for(size_t i=1;i<corridorGroups.size();++i){auto& a=corridorGroups[i-1];auto& b=corridorGroups[i];double expected=b.km-a.km;if(a.road!=b.road||expected<500||expected>120000)continue;
    double tolerance=std::max(500.,expected*.08);
    auto forward=corridorDistance(graph,a.nodes,b.nodes,a.road,expected+tolerance),reverse=corridorDistance(graph,b.nodes,a.nodes,a.road,expected+tolerance);
    bool match=forward&&reverse&&std::abs(*forward-expected)<=tolerance&&std::abs(*reverse-expected)<=tolerance;
    chainages.push_back({{"road",a.road},{"stationA",a.code},{"stationB",b.code},{"expectedMeters",expected},{"forwardMeters",forward?J(*forward):J(nullptr)},{"reverseMeters",reverse?J(*reverse):J(nullptr)},{"bothDirectionsAgree",match},{"hasNamedAnchor",a.named||b.named}});
  }
  writeJson(output/"corridor-chainage-witnesses.json",chainages);
  J candidates=J::array(),promoted=J::array();std::vector<std::string> newRows;Strings candidateIds;
  // Strong direct identity evidence is carried to neighboring lanes only
  // with an independent opposite role and a compatible exterior approach.
  // Never infer a different station for a named but conflicting gate.
  for(auto& [_,is]:byStation)for(auto i:is){
    auto& l=lanes[i];std::optional<Id> anchor,opposite;
    for(auto j:is)if(i!=j&&groupWitness(l,lanes[j])){
      if(l.role!=lanes[j].role)opposite=lanes[j].node;
      if(!lanes[j].evidence.empty())anchor=lanes[j].node;
    }
    if(!l.evidence.empty())anchor=l.node;
    bool inherited=l.evidence.empty()&&anchor&&l.name.empty();
    std::string id=l.role+":"+network+":"+l.code;
    J row={{"osmNode",l.node},{"event",id},{"graphWitness",l.match},{"localTrace",l.trace},{"officialCandidates",l.choices},{"directEvidence",l.evidence},{"identityAnchor",anchor?J(*anchor):J(nullptr)},{"oppositeLane",opposite?J(*opposite):J(nullptr)},{"alreadyReviewed",l.known}};
    bool accept=l.eligible&&anchor&&opposite&&(!l.evidence.empty()||inherited);
    row["experimental"]=accept;
    if(accept){
      auto e=l.edge;check(!events.count(e),"Two experimental events claim one edge");
      covered.insert(e);events[e].push_back({l.offset,id,l.from,l.to});unknownByNode[l.node].clear();candidateIds.insert(std::string(network)+":"+l.code);
      auto prefix=std::to_string(e)+";"+std::to_string(l.from)+";"+std::to_string(l.to)+";";
      newRows.push_back("crossing;"+prefix+number(l.offset)+";"+number(l.length,1)+";"+id);
      double lo=l.role=="entry"?l.offset:0,hi=l.role=="entry"?l.length:l.offset;
      if(hi>lo){intervals[e].push_back({l.from,l.to,lo,hi,network});newRows.push_back("network;"+prefix+number(lo)+";"+number(hi)+";"+network);}
      promoted.push_back(row);
    }
    candidates.push_back(std::move(row));
  }
  writeJson(output/"station-candidates.json",candidates);writeJson(output/"station-rejected.json",rejected);writeJson(output/"experimental-station-events.json",promoted);
  // P2: expose exact named alternatives even when the old projected
  // coordinate is ambiguous. Keep direction and identity separate.
  J identityWorklist=J::array();size_t namedUnique=0;
  for(const auto& rejectedRow:rejected){
    auto n=rejectedRow.at("osmNode").get<Id>();
    if(matches[n].size()!=1||!traces.count(n))continue;
    auto& t=traces.at(n);auto role=t.at("role").get<std::string>();auto& v=matches[n].front();
    auto& sourceWay=ways.at(v.at("sourceWay").get<Id>());
    auto road=refs(v.value("ref",std::string{}));auto wr=refs(sourceWay.at("tags").value("ref",std::string{}));road.insert(wr.begin(),wr.end());
    for(auto side:{"before","after"})for(const auto& ref:t.at(side).at("mainlines"))road.insert(ref.get<std::string>());
    J alternatives=J::array();
    for(const auto& [identity,station]:registry){
      if(!starts(identity,std::string(network)+":")||(!role.empty()&&!station.roles.count(role)))continue;
      auto code=identity.substr(identity.find(':')+1);Strings matchedRoads;double closest=1e20;
      for(const auto& d:groups[code])if((role.empty()||d.role==role)&&intersects(road,refs(d.road))){
        auto rr=refs(d.road);for(const auto& ref:rr)if(road.count(ref))matchedRoads.insert(ref);
        if(d.coord)closest=std::min(closest,metres(gatePoint(points.at(n)),*d.coord));
      }
      if(matchedRoads.empty())continue;
      auto evidence=directEvidence(station.names,points.at(n),sourceWay,role);
      if(evidence.empty())continue;
      alternatives.push_back({{"identity",identity},{"evidence",evidence},{"roads",matchedRoads},{"officialDistanceMeters",closest<1e19?J(closest):J(nullptr)}});
    }
    namedUnique+=alternatives.size()==1;
    identityWorklist.push_back({{"osmNode",n},{"reason",rejectedRow.at("reason")},{"role",role},{"trace",t},{"graphWitness",v},
      {"namedAlternatives",alternatives},{"productionPromotion",false}});
  }
  writeJson(output/"station-identity-direction-worklist.json",identityWorklist);
  std::cout<<"STATION_IDENTITY_WORKLIST="<<J({{"candidates",identityWorklist.size()},{"uniqueNamedAlternatives",namedUnique},{"productionPromotion",false}}).dump()<<'\n';
  std::set<E> unknown;for(auto& [_,es]:unknownByNode)unknown.insert(es.begin(),es.end());
  request.str("");request.clear();request<<std::setprecision(17);
  for(auto& [e,vs]:events){std::sort(vs.begin(),vs.end(),[](auto& a,auto& b){return a.offset<b.offset;});request<<"B "<<e<<' '<<vs.size();for(auto& v:vs)request<<' '<<v.id;request<<'\n';}
  for(auto e:unknown)request<<"U "<<e<<'\n';for(auto e:covered)request<<"C "<<e<<'\n';
  for(auto& [e,vs]:intervals)for(auto& v:vs)request<<"A "<<e<<' '<<v.from<<' '<<v.to<<' '<<v.lo<<' '<<v.hi<<' '<<v.network<<'\n';
  auto topologyRows=runStep(graph,topology,output,"topology",request.str());
  size_t closed=0,conflicts=0,interior=0,unknownCount=0;double interiorMeters=0;
  for(auto& r:topologyRows){
    if(r.at("kind")=="component"){closed+=r.at("closed").get<bool>();conflicts+=r.at("states").size()>1;}
    else if(r.at("kind")=="summary")unknownCount=r.at("unknownBoundaryEdges");
    else if(r.at("kind")=="interior"){
      auto e=r.at("edge").get<E>();check(covered.insert(e).second&&!events.count(e)&&!intervals.count(e),"Interior overlaps prior binding");
      auto length=r.at("lengthMeters").get<double>();++interior;interiorMeters+=length;
      newRows.push_back("network;"+std::to_string(e)+";"+std::to_string(r.at("fromNode").get<E>())+";"+std::to_string(r.at("toNode").get<E>())+";0.000000000;"+number(length,1)+";"+r.at("network").get<std::string>());
    }
  }
  // Fixed facilities require their own operator lane/sense proof. The
  // candidate queue includes all unmapped stable internal IDs, without
  // confusing the August official Brisa code with a legacy internal ID.
  J missingFixed=J::array();
  for(auto& l:lines(read(assets/"toll-charges/Portugal.csv"))){
    if(l.empty()||starts(l,"#")||starts(l,"charge;"))continue;auto c=split(l,';');check(c.size()==7,"Invalid fixed tariff row");
    if(existingEvents.count(c[0]))continue;
    J hints=J::array();
    auto road=refs(c[1]);auto name=normalized(c[2]);
    for(auto& [n,p]:points)if(!known.count(n)&&matches[n].size()==1){
      auto& v=matches[n].front();auto& w=ways.at(v.at("sourceWay").get<Id>());
      auto observed=refs(v.value("ref",std::string{}));
      auto fromWay=refs(w.at("tags").value("ref",std::string{}));observed.insert(fromWay.begin(),fromWay.end());
      if(traces.count(n))for(auto side:{"before","after"})for(auto& x:traces.at(n).at(side).at("mainlines"))observed.insert(x.get<std::string>());
      if(!intersects(road,observed))continue;
      bool sameName=normalized(p.at("tags").value("name",std::string{}))==name;
      if(sameName)hints.push_back({{"osmNode",n},{"graphWitness",v},{"evidence","exact_name_and_corridor_only"}});
    }
    missingFixed.push_back({{"chargeId",c[0]},{"road",c[1]},{"name",c[2]},{"status","requires_operator_lane_and_direction_proof"},{"hints",hints}});
  }
  J physicalHints=J::array();
  for(auto& r:inventory){
    if(r.at("coordinate").is_null()||r.at("concession")=="brisa"||r.at("concession")=="litoral-centro")continue;
    auto q=point(r.at("coordinate"));auto roads=r.at("roads").get<Strings>();if(roads.empty())continue;
    J hints=J::array();
    for(auto& [n,p]:points){
      if(matches[n].size()!=1||metres(q,gatePoint(p))>750)continue;
      auto& v=matches[n].front();auto observed=refs(v.value("ref",std::string{}));
      auto& w=ways.at(v.at("sourceWay").get<Id>());auto wr=refs(w.at("tags").value("ref",std::string{}));observed.insert(wr.begin(),wr.end());
      if(traces.count(n))for(auto side:{"before","after"})for(auto& x:traces.at(n).at(side).at("mainlines"))observed.insert(x.get<std::string>());
      if(intersects(roads,observed))hints.push_back({{"osmNode",n},{"edge",v.at("edge")},{"meters",metres(q,gatePoint(p))}});
    }
    physicalHints.push_back({{"concession",r.at("concession")},{"sourceId",r.at("sourceId")},{"kind",r.at("kind")},{"status","historical_location_hint_only"},{"candidates",hints}});
  }
  writeJson(output/"official-ddie-physical-hints.json",physicalHints);
  writeJson(output/"missing-fixed-facilities.json",missingFixed);
  // A fixed tariff's catalogue ID is not automatically the historical
  // DDIE station code. Export source candidates separately, never bind
  // a charge from a code or projected coordinate alone.
  J fixedSourceAudit=J::array();
  for(const auto& item:missingFixed){
    auto id=item.at("chargeId").get<std::string>();auto code=id.substr(id.find(':')+1);
    auto road=refs(item.at("road").get<std::string>());J deviceRows=J::array();
    std::set<Id> nearby;
    for(const auto& d:all)if(d.owner=="Brisa"&&d.code==code&&intersects(road,refs(d.road))){
      J row={{"device",d.id},{"role",d.role},{"chainage",d.chainage},{"coordinate",nullptr}};
      if(d.coord){
        row["coordinate"]=J::array({d.coord->lat,d.coord->lon});
        for(const auto& [n,p]:points)if(!known.count(n)&&matches[n].size()==1&&metres(*d.coord,gatePoint(p))<=750){
          auto& v=matches[n].front();auto observed=refs(v.value("ref",std::string{}));
          auto& w=ways.at(v.at("sourceWay").get<Id>());auto wr=refs(w.at("tags").value("ref",std::string{}));observed.insert(wr.begin(),wr.end());
          if(traces.count(n))for(auto side:{"before","after"})for(auto& x:traces.at(n).at(side).at("mainlines"))observed.insert(x.get<std::string>());
          if(intersects(road,observed))nearby.insert(n);
        }
      }
      deviceRows.push_back(std::move(row));
    }
    J hints=J::array();for(auto n:nearby)hints.push_back({{"osmNode",n},{"witness",matches[n].front()},{"name",points.at(n).at("tags").value("name",std::string{})}});
    fixedSourceAudit.push_back({{"chargeId",id},{"catalogueName",item.at("name")},{"historicalCodeHypothesis",code},{"deviceRows",deviceRows},{"nearbyUniqueGeometry",hints},{"productionPromotion",false},{"requiresIndependentOperatorIdentityAndDirection",true}});
  }
  writeJson(output/"fixed-facility-source-crosswalk.json",fixedSourceAudit);
  // P1 fixed tolls: recover the entire corridor candidate set, even when
  // official coordinates are demonstrably bad. No charge is inferred
  // from proximity or an internal identifier.
  J fixedCorridorWorklist=J::array();
  for(const auto& item:missingFixed){
    auto road=refs(item.at("road").get<std::string>());J alternatives=J::array();
    for(const auto& [n,p]:points){
      if(known.count(n)||matches[n].size()!=1||!traces.count(n))continue;
      auto& v=matches[n].front();auto& t=traces.at(n);
      auto observed=refs(v.value("ref",std::string{}));auto wr=refs(ways.at(v.at("sourceWay").get<Id>()).at("tags").value("ref",std::string{}));observed.insert(wr.begin(),wr.end());
      for(auto side:{"before","after"})for(auto& ref:t.at(side).at("mainlines"))observed.insert(ref.get<std::string>());
      if(!intersects(road,observed))continue;
      alternatives.push_back({{"osmNode",n},{"point",J::array({gatePoint(p).lat,gatePoint(p).lon})},{"tags",p.at("tags")},
        {"witness",v},{"trace",t},{"matchesName",normalized(p.at("tags").value("name",std::string{}))==normalized(item.at("name").get<std::string>())}});
    }
    fixedCorridorWorklist.push_back({{"chargeId",item.at("chargeId")},{"name",item.at("name")},{"road",item.at("road")},{"candidates",alternatives},{"requiresIndependentOperatorIdentity",true}});
  }
  writeJson(output/"fixed-facility-corridor-worklist.json",fixedCorridorWorklist);
  std::ostringstream payload;for(auto& l:header)payload<<l<<'\n';payload<<"kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId\n";
  for(auto e:covered)payload<<"coverage;"<<e<<";;;;;\n";for(auto& l:oldRows)payload<<l<<'\n';for(auto& l:newRows)payload<<l<<'\n';
  auto candidate=output/"mainland.topology-candidate.csv";write(candidate,payload.str());
  // Test actual production crossing matcher on EVERY experimental event,
  // using the candidate CSV and the exact installed graph. This is an edge
  // behavior proof, not a complete trip or independent tariff identity proof.
  auto matcher=TollCrossingMatcher::parse(payload.str());matcher.validateGraph(graph);
  J eventAudit=J::array();
  std::map<Id,J> laneIndex;
  for(const auto& r:candidates)laneIndex[r.at("osmNode").get<Id>()]=r;
  size_t edgeChecks=0,semanticChecks=0;
  for(const auto& row:promoted){
    const auto& v=row.at("graphWitness");auto id=row.at("event").get<std::string>();
    E e=v.at("edge"),a=v.at("fromNode"),b=v.at("toNode");double offset=std::stod(number(v.at("offsetMeters").get<double>())),length=v.at("lengthMeters");
    auto n=row.at("osmNode").get<Id>();
    check(a<graph.nodeCount()&&e>=graph.offset(a)&&e<graph.offset(a+1)&&graph.edge(e).target==b,"Candidate directed edge mismatch");
    check(graph.edge(e).allows(Profile::drive)&&std::abs(graph.edge(e).distanceDm/10.-length)<1e-6&&offset>=0&&offset<length,"Candidate graph length/offset mismatch");
    auto role=id.substr(0,id.find(':')),identity=id.substr(id.find(':')+1);
    check(registry.count(identity)&&registry.at(identity).roles.count(role),"Candidate has no published fare identity");
    auto opposite=row.at("oppositeLane").get<Id>(),identityAnchor=row.at("identityAnchor").get<Id>();
    check(laneIndex.count(opposite)&&laneIndex.count(identityAnchor),"Candidate missing independent station witness");
    const auto otherId=laneIndex.at(opposite).at("event").get<std::string>();
    check(otherId.substr(otherId.find(':')+1)==identity&&otherId.substr(0,otherId.find(':'))!=role,"Wrong opposite-role station witness");
    const auto anchorId=laneIndex.at(identityAnchor).at("event").get<std::string>();
    check(anchorId.substr(anchorId.find(':')+1)==identity&&!laneIndex.at(identityAnchor).at("directEvidence").get<std::string>().empty(),"Wrong station identity witness");
    check(metres(gatePoint(points.at(n)),gatePoint(points.at(opposite)))<=150&&metres(gatePoint(points.at(n)),gatePoint(points.at(identityAnchor)))<=150,"Station witness outside grouping bound");
    ++semanticChecks;
    auto test=[&](E from,E to,double lo,double hi){return matcher.match(digests,"Portugal",{{e,from,to,lo,hi,"",true}});};
    auto full=test(a,b,0.,length);
    check(full&&full->complete&&full->chargeIds==std::vector<std::string>{id},"Full crossing not recognized: "+id);++edgeChecks;
    auto before=test(a,b,0.,offset);
    check(before&&before->chargeIds.empty(),"Charge incorrectly counted before gate: "+id);++edgeChecks;
    const auto afterStart=offset+(length-offset)*.5;
    auto after=test(a,b,afterStart,length);
    check(after&&after->chargeIds.empty(),"Charge incorrectly counted after gate: "+id);++edgeChecks;
    auto wrong=test(b,a,0.,length);
    check(!wrong,"Reversed edge accepted: "+id);++edgeChecks;
    check(!entryExitJourneys({id}),"Single ticket event produced a complete journey");++edgeChecks;
    eventAudit.push_back({{"event",id},{"osmNode",n},{"edge",e},{"sourceWay",v.at("sourceWay")},{"identityAnchor",identityAnchor},{"oppositeLane",opposite},{"graphAndMatcherChecks","passed"},{"identityChecks","internal_consistency_only"},{"independentTariffIdentity","pending"},{"completePaidRoute","pending"}});
  }
  writeJson(output/"experimental-event-validation.json",eventAudit);
  std::cout<<"EXPERIMENTAL_EVENT_AUDIT="<<J({{"events",promoted.size()},{"runtimeChecks",edgeChecks},{"identityConsistencyChecks",semanticChecks},{"productionPromotion",false}}).dump()<<'\n';

  // Directed route-level proof, separate from weak-component closure.
  // Search actual Atlas routes from the upstream node of an entry lane
  // to the downstream node of a different exit lane. Require the exact
  // endpoint edges, a published four-class fare, no unknown collection
  // edge, no intermediate event, and a continuous paid motorway corridor.
  // Never publish the resulting experimental binding automatically.
  struct RouteGate{E edge,from,to;std::string code,role,road;bool candidate;};
  std::map<E,RouteGate> routeGates;
  for(const auto& row:candidates){
    if(!row.at("experimental").get<bool>()&&!row.at("alreadyReviewed").get<bool>())continue;
    auto id=split(row.at("event").get<std::string>(),':');
    if(id.size()!=3||id[1]!=network)continue;
    const auto& v=row.at("graphWitness");E e=v.at("edge");
    if(!events.count(e)||events.at(e).size()!=1||events.at(e).front().id!=row.at("event"))continue;
    const auto role=id[0];auto roads=row.at("localTrace").at(role=="entry"?"after":"before").at("mainlines").get<Strings>();
    if(roads.size()!=1)continue;
    routeGates.emplace(e,RouteGate{e,v.at("fromNode"),v.at("toNode"),id[2],role,*roads.begin(),row.at("experimental")});
  }
  // Independently certify the paid side of each station as a bounded
  // local ramp component. Reverse adjacency is built once. Mainline
  // carriageways are boundaries, not flood-fill connections. A ramp can
  // be approved only if all its connections are same-corridor paid
  // carriageways or correctly oriented ticket lanes of the same station.
  struct IncomingLane{E edge,from;};
  std::vector<E> reverseOffsets(size_t(graph.nodeCount())+1,0);
  for(E a=0;a<graph.nodeCount();++a)for(E e=graph.offset(a);e<graph.offset(a+1);++e){
    const auto v=graph.edge(e);if(v.allows(Profile::drive))++reverseOffsets[size_t(v.target)+1];
  }
  for(size_t i=1;i<reverseOffsets.size();++i)reverseOffsets[i]+=reverseOffsets[i-1];
  std::vector<IncomingLane> incoming(reverseOffsets.back());
  {
    auto cursor=reverseOffsets;
    for(E a=0;a<graph.nodeCount();++a)for(E e=graph.offset(a);e<graph.offset(a+1);++e){
      const auto v=graph.edge(e);if(v.allows(Profile::drive))incoming[cursor[v.target]++]={e,a};
    }
  }
  struct RoadEvidence{uint32_t flags;Strings refs;};
  std::map<E,RoadEvidence> roadEvidence;
  auto roadInfo=[&](const Edge& e)->const RoadEvidence&{
    auto it=roadEvidence.find(e.road);
    if(it!=roadEvidence.end())return it->second;
    return roadEvidence.emplace(e.road,RoadEvidence{graph.roadFlags(e.road),refs(graph.road(e.road).ref)}).first->second;
  };
  auto sameCorridorMainline=[&](E e,const std::string& ref){
    const auto v=graph.edge(e);const auto& road=roadInfo(v);
    return ((v.attributes>>24)&0x7fU)==1&&!(road.flags&2u)&&road.refs==Strings{ref};
  };
  auto samePaidMainline=[&](E e,const std::string& ref){
    return sameCorridorMainline(e,ref)&&(graph.roadFlags(graph.edge(e).road)&4u);
  };
  // Independently read station chainage from pinned official documents
  // (not hand-entered sequence hypotheses). A directionless named list
  // supplies chainage only; lane role and access closure remain mandatory.
  auto officialStationKm=[&](const std::string& road,const std::string& code)->std::optional<double>{
    std::set<double> values;Strings rolesFound;
    auto group=groups.find(code);
    if(group!=groups.end())for(const auto& d:group->second)if(refs(d.road)==Strings{road}){
      if(auto k=km(d.chainage)){values.insert(*k);rolesFound.insert(d.role);}
    }
    if((values.empty()||rolesFound!=Strings{"entry","exit"})&&supplementalNamed.count({road,code})){
      const auto r=officialChainages.find(road);
      const auto st=registry.find(std::string(network)+":"+code);
      if(r!=officialChainages.end()&&r->second.count(code)&&st!=registry.end()&&st->second.roles==Strings{"entry","exit"}){
        values=r->second.at(code);rolesFound=st->second.roles;
      }
    }
    if(values.empty()||rolesFound!=Strings{"entry","exit"}||*values.rbegin()-*values.begin()>300.)return {};
    return (*values.begin()+*values.rbegin())/2.;
  };
  auto fullReviewedInterval=[&](E e){
    auto it=intervals.find(e);if(it==intervals.end())return false;
    const auto& vs=it->second;
    return vs.size()==1&&vs.front().network==network&&vs.front().lo<=1e-6&&
      std::abs(vs.front().hi-graph.edge(e).distanceDm/10.)<1e-6;
  };
  auto neighbors=[&](E node,auto visit){
    for(E e=graph.offset(node);e<graph.offset(node+1);++e){
      auto v=graph.edge(e);if(v.allows(Profile::drive))visit(e,node,v.target);
    }
    for(E i=reverseOffsets[node];i<reverseOffsets[size_t(node)+1];++i)
      visit(incoming[i].edge,incoming[i].from,node);
  };
  std::map<E,atlas::ticket_corridor::Access> accessProofs;
  std::set<E> directedExitProofs,unresolvedExitBoundaries;
  J accessAudit=J::array();size_t closedAccesses=0;std::set<E> closedAccessEdges,terminalServiceEdges;
  for(const auto& [gateEdge,gate]:routeGates){
    using atlas::ticket_corridor::Boundary;
    const E seed=gate.role=="entry"?gate.to:gate.from;
    auto service=[&](E id){
      auto x=graph.edge(id);auto& info=roadInfo(x);
      return ((x.attributes>>24)&0x7fU)==7&&info.flags==0&&info.refs.empty()&&
        !unknown.count(id)&&!events.count(id)&&!covered.count(id)&&!intervals.count(id);
    };
    std::map<E,std::pair<E,E>> provisionalService,unresolvedIncoming;
    auto classify=[&](E e,E from,E to,E node)->std::pair<Boundary,std::string>{
      if(unknown.count(e)){
        // Only a uniquely witnessed collection on a directed, still
        // toll-flagged link is eligible as an unresolved inbound cut.
        // Never waive a geometry uncertainty, a known conflicting
        // event, or an edge already marked reviewed.
        const auto v=graph.edge(e);
        const auto flags=graph.roadFlags(v.road);
        if(gate.role=="exit"&&node==to&&from!=to&&v.target==to&&
           (flags&6u)==6u&&((v.attributes>>24)&0x7fU)==1&&
           !uncertain.count(e)&&!events.count(e)&&!covered.count(e)&&!intervals.count(e)&&
           edgeNodes.count(e)&&edgeNodes.at(e).size()==1){
          auto n=*edgeNodes.at(e).begin();
          const auto& witnesses=matches.at(n);
          if(witnesses.size()==1&&witnesses.front().at("edge").get<E>()==e&&
             witnesses.front().at("fromNode").get<E>()==from&&witnesses.front().at("toNode").get<E>()==to&&
             ways.at(witnesses.front().at("sourceWay").get<Id>()).at("tags").value("oneway",std::string{})=="yes")
            unresolvedIncoming.emplace(e,std::make_pair(from,to));
        }
        return {Boundary::reject,"unknown_collection_boundary"};
      }
      if(events.count(e)){
        const auto& ev=events.at(e);
        if(ev.size()!=1)return {Boundary::reject,"multiple_collection_events"};
        const auto id=split(ev.front().id,':');
        if(id.size()!=3||id[1]!=network||id[2]!=gate.code)
          return {Boundary::reject,"foreign_collection_boundary"};
        if(ev.front().from!=from||ev.front().to!=to||
            !((id[0]=="entry"&&node==to&&from!=to)||(id[0]=="exit"&&node==from&&from!=to)))
          return {Boundary::reject,"wrong_boundary_orientation"};
        return {Boundary::gate,""};
      }
      if(samePaidMainline(e,gate.road))return {Boundary::mainline,""};
      if(intervals.count(e)&&!fullReviewedInterval(e))return {Boundary::reject,"conflicting_reviewed_interval"};
      const auto v=graph.edge(e);const auto& road=roadInfo(v);
      // A tiny terminal service spur is not a way out of the paid
      // approach. Prove its weak topology separately; never certify
      // its own edges as paid mainline or access.
      if(service(e)){
        E other=from==node?to:from;
        // Defer until all ramp nodes are known; never traverse or certify
        // the service road as a paid link.
        provisionalService.emplace(e,std::make_pair(node,other));
        return {Boundary::terminal,""};
      }
      if(((v.attributes>>24)&0x7fU)!=1||!(road.flags&2u)||
          (!road.refs.empty()&&road.refs!=Strings{gate.road}))
        return {Boundary::reject,"open_or_foreign_road_connection"};
      if(covered.count(e)&&!fullReviewedInterval(e))return {Boundary::reject,"covered_without_ticket_interval"};
      return {Boundary::link,""};
    };
    auto proof=atlas::ticket_corridor::closeApproach(seed,neighbors,classify,
      [&](E node){return metres(graph.point(seed),graph.point(node))<=3500.;});
    if(!proof.gates.count(gateEdge))proof.closed=false;
    for(const auto& [e,endpoints]:provisionalService){
      const auto [attachment,other]=endpoints;
      if(!atlas::ticket_corridor::closedServicePocket(attachment,other,proof.nodes,neighbors,service,
            [&](E n){return metres(graph.point(attachment),graph.point(n))<=500.;})){
        proof.closed=false;proof.terminalSpurs.erase(e);
        proof.blockers.emplace_back(e,"service_pocket_has_unproven_external_connection_or_extent");
      }
    }
    const bool directedExit=gate.role=="exit"&&
      atlas::ticket_corridor::directedExitClosure(proof,gateEdge,unresolvedIncoming);
    if(directedExit){
      directedExitProofs.insert(gateEdge);
      for(const auto& [edge,why]:proof.blockers){(void)why;unresolvedExitBoundaries.insert(edge);}
    }
    if(proof.closed){++closedAccesses;closedAccessEdges.insert(proof.links.begin(),proof.links.end());terminalServiceEdges.insert(proof.terminalSpurs.begin(),proof.terminalSpurs.end());}
    J blocking=J::array();for(const auto& [e,why]:proof.blockers){
      J row={{"edge",e},{"reason",why}};
      if(e<graph.edgeCount()){auto v=graph.edge(e);row["ref"]=graph.road(v.road).ref;row["flags"]=graph.roadFlags(v.road);row["roadClass"]=(v.attributes>>24)&0x7fU;}
      blocking.push_back(row);
    }
    accessAudit.push_back({{"station",gate.code},{"role",gate.role},{"road",gate.road},{"gateEdge",gateEdge},{"closed",proof.closed},{"directedExitClosed",directedExit},{"unresolvedIncomingCuts",unresolvedIncoming},{"linkEdges",proof.links},{"terminalServiceSpurs",proof.terminalSpurs},{"mainlineBoundaries",proof.mainlines},{"collectionBoundaries",proof.gates},{"blockers",blocking}});
    accessProofs.emplace(gateEdge,std::move(proof));
  }
  writeJson(output/"paid-access-closure-audit.json",accessAudit);
  std::cout<<"DIRECTED_EXIT_CLOSURE_AUDIT="<<J({{"exitLanes",directedExitProofs},{"unresolvedIncomingEdges",unresolvedExitBoundaries},{"productionPromotion",false}}).dump()<<'\n';
  // Read the published fare cells independently of TollTariffs::parse.
  // An absent class or directed pair is not an implicit zero.
  std::map<std::pair<std::string,std::string>,std::array<double,4>> fareCells;
  const auto& fareText=candidateFareText;
  for(const auto& l:lines(fareText)){
    if(l.empty()||starts(l,"#")||starts(l,"network;"))continue;
    auto c=split(l,';');if(c.size()!=7||c[0]!=network)continue;
    std::array<double,4> values{};bool complete=true;
    for(size_t i=0;i<4;++i){
      size_t used=0;try{values[i]=std::stod(c[i+3],&used);}
      catch(const std::exception&){complete=false;break;}
      if(used!=c[i+3].size()||!std::isfinite(values[i])||values[i]<0)complete=false;
    }
    if(complete)fareCells.emplace(std::make_pair(c[1],c[2]),values);
  }
  auto fareTariffs=TollTariffs::parse(fareText,"Portugal");
  auto fixedTariffs=TollTariffs::parse(read(assets/"toll-charges/Portugal.csv"),"Portugal");
  auto roadTariffs=TollTariffs::parse(read(assets/"tolls/Portugal.csv"),"Portugal");
  struct Pair{RouteGate entry,exit;double distance;};
  std::vector<Pair> pairs;
  for(auto& [_,a]:routeGates)if(a.role=="entry")for(auto& [__,b]:routeGates)
    if(b.role=="exit"&&a.code!=b.code&&a.road==b.road&&(a.candidate||b.candidate)&&fareCells.count({a.code,b.code})){
      auto d=metres(graph.point(a.to),graph.point(b.from));
      if(d>=500&&d<=130000)pairs.push_back({a,b,d});
    }
  std::sort(pairs.begin(),pairs.end(),[](auto& a,auto& b){
    return std::tie(a.distance,a.entry.edge,a.exit.edge)<std::tie(b.distance,b.entry.edge,b.exit.edge);
  });
  // Audit every eligible directed lane pair in the pinned candidate set.
  // The eligibility filters above and per-path search budgets still apply;
  // this does not assert exhaustive national fare coverage.
  std::map<std::string,size_t> attemptedByRoad;
  std::set<std::pair<std::string,std::string>> attemptedStationPairs, exactStationPairs;
  std::map<std::pair<E,std::string>,size_t> blockerFrequency;
  std::map<E,J> blockerDetails;
  J routeProof=J::array();std::map<E,Interval> routeInterior;
  std::set<E> routeValidatedLanes;size_t routeAttempts=0,routeExact=0,routePriceChecks=0;
  std::map<std::string,size_t> routeRejections;
  size_t forcedLaneRoutes=0,chainageRoutes=0;std::set<E> routeAccessEdges,flaglessMainlineEdges;
  auto makeBinding=[&](const std::map<E,Interval>& extra){
    std::ostringstream result;for(const auto& l:header)result<<l<<'\n';
    result<<"kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId\n";
    for(auto e:covered)result<<"coverage;"<<e<<";;;;;\n";
    for(auto& [e,_]:extra)if(!covered.count(e))result<<"coverage;"<<e<<";;;;;\n";
    for(auto& l:oldRows)result<<l<<'\n';for(auto& l:newRows)result<<l<<'\n';
    for(auto& [e,v]:extra)result<<"network;"<<e<<';'<<v.from<<';'<<v.to<<";0.000000000;"<<number(v.hi,1)<<';'<<v.network<<'\n';
    return result.str();
  };
  for(auto& p:pairs){
    ++routeAttempts;++attemptedByRoad[p.entry.road];
    attemptedStationPairs.emplace(p.entry.code,p.exit.code);
    J row={{"entry",p.entry.code},{"exit",p.exit.code},{"road",p.entry.road},{"entryEdge",p.entry.edge},{"exitEdge",p.exit.edge}};
    auto reject=[&](const std::string& reason){row["status"]="rejected";row["reason"]=reason;++routeRejections[reason];routeProof.push_back(row);};
    using atlas::ticket_corridor::Lane;
    const Lane entry{p.entry.edge,p.entry.from,p.entry.to},exit{p.exit.edge,p.exit.from,p.exit.to};
    const auto& entryAccess=accessProofs.at(entry.edge);
    const auto& exitAccess=accessProofs.at(exit.edge);
    const bool exitUsable=exitAccess.closed||directedExitProofs.count(exit.edge);
    auto approvedAccess=[&](E e){return (entryAccess.closed&&entryAccess.links.count(e))||
      (exitUsable&&exitAccess.links.count(e));};
    // Start with the existing strict proof. Only if it fails may a
    // corridor-specific missing-flag hypothesis be tested, with both
    // independently closed approaches and two official station positions.
    auto entryKm=officialStationKm(p.entry.road,p.entry.code),exitKm=officialStationKm(p.exit.road,p.exit.code);
    std::optional<double> expectedChainage;
    if(entryKm&&exitKm)expectedChainage=std::abs(*entryKm-*exitKm);
    const bool chainageEligible=entryAccess.closed&&exitUsable&&expectedChainage&&
      *expectedChainage>=1000.&&*expectedChainage<=atlas::ticket_corridor::maxOfficialChainageMeters;
    auto flaglessCorridor=[&](E e){
      return sameCorridorMainline(e,p.entry.road)&&graph.roadFlags(graph.edge(e).road)==0;
    };
    auto eligibleEdge=[&](E e,bool permitFlagless){
      if(unknown.count(e))return false;
      if(e==entry.edge||e==exit.edge)return true;
      if(events.count(e))return false;
      if(intervals.count(e))return fullReviewedInterval(e);
      if(covered.count(e))return false;
      return samePaidMainline(e,p.entry.road)||approvedAccess(e)||(permitFlagless&&flaglessCorridor(e));
    };
    const auto limit=p.distance*2.5+6000.;
    auto found=atlas::ticket_corridor::exactLanePath(graph,entry,exit,limit,120000,[&](E e,E,E){return eligibleEdge(e,false);});
    bool chainageMode=false;
    if(!found.path&&chainageEligible){
      row["strictFailure"]=found.reason;
      // Official motorway chainage can exclude station approach roads.
      // Bound the search extension by the measured closed approach edges
      // (and 7 km absolute cap); do not change the chainage tolerance.
      std::set<E> approachEdges=entryAccess.links;
      approachEdges.insert(exitAccess.links.begin(),exitAccess.links.end());
      approachEdges.insert(entry.edge);approachEdges.insert(exit.edge);
      double approachBudget=0.;
      for(auto e:approachEdges)approachBudget+=graph.edge(e).distanceDm/10.;
      approachBudget=std::min(7000.,approachBudget);
      found=atlas::ticket_corridor::exactLanePath(graph,entry,exit,std::min(limit,*expectedChainage+std::max(1500.,*expectedChainage*.03)+approachBudget),120000,[&](E e,E,E){return eligibleEdge(e,true);});
      if(found.path){
        double mainlineMeters=0.,accessMeters=0.;bool allNonMainlineProven=true;
        for(const auto& step:found.path->steps){
          auto length=graph.edge(step.edge).distanceDm/10.;
          if(sameCorridorMainline(step.edge,p.entry.road))mainlineMeters+=length;
          else if(step.edge==entry.edge||step.edge==exit.edge||approvedAccess(step.edge))accessMeters+=length;
          else allNonMainlineProven=false;
        }
        row["chainageMainlineMeters"]=mainlineMeters;row["chainageProvenAccessMeters"]=accessMeters;
        bool fullAgrees=atlas::ticket_corridor::chainageAgrees(*expectedChainage,found.path->meters);
        bool mainlineAgrees=allNonMainlineProven&&accessMeters<=approachBudget+1e-6&&
          atlas::ticket_corridor::chainageAgrees(*expectedChainage,mainlineMeters);
        if(fullAgrees||mainlineAgrees){
          row["chainageBasis"]=fullAgrees?"full_route":"mainline_excluding_proven_access";
          // Require at least one independently flagged main carriageway
          // on the witnessed route; do not infer an entirely free road
          // to be paid solely from station code proximity.
          bool hasPaidMainline=false;
          for(const auto& step:found.path->steps)hasPaidMainline|=samePaidMainline(step.edge,p.entry.road);
          if(hasPaidMainline)chainageMode=true;
          else{found.path.reset();found.reason="no_paid_mainline_anchor";}
        }else{found.path.reset();found.reason="official_chainage_mismatch";}
      }
    }
    bool constrained=bool(found.path);
    if(expectedChainage)row["officialChainageDistanceMeters"]=*expectedChainage;
    row["chainageEligible"]=chainageEligible;
    row["chainageMode"]=chainageMode;
    // Unrestricted diagnostic routes still cannot create missing-flag
    // evidence. Only a successful constrained chainage search can.
    if(!found.path){
      row["constrainedFailure"]=found.reason;
      found=atlas::ticket_corridor::exactLanePath(graph,entry,exit,limit,120000,[](E,E,E){return true;});
    }
    if(!found.path){reject(found.reason);continue;}
    ++forcedLaneRoutes;
    auto trip=std::make_optional(atlas::ticket_corridor::materialize(graph,*found.path,roadTariffs));
    check(trip->legs.front().edge==entry.edge&&trip->legs.back().edge==exit.edge,"Forced lane path did not preserve endpoints");
    row["meters"]=trip->meters;row["edgeCount"]=trip->legs.size();
    row["constrainedCorridorPath"]=constrained;
    row["entryAccessClosed"]=entryAccess.closed;row["exitAccessClosed"]=exitAccess.closed;
    row["directedExitAccessProof"]=bool(directedExitProofs.count(exit.edge));
    if(trip->legs.size()<2||trip->meters>limit){reject("corridor_detour");continue;}
    std::vector<std::string> expectedEvents={"entry:"+std::string(network)+":"+p.entry.code,"exit:"+std::string(network)+":"+p.exit.code};
    std::map<E,Interval> extra;std::string problem;
    J blockers=J::array();std::set<E> accessAdded,flaglessAdded;
    std::set<std::pair<E,std::string>> pairBlockers;
    auto block=[&](const Leg& leg,const std::string& why){
      if(problem.empty())problem=why;
      auto v=graph.edge(leg.edge);
      J detail={{"edge",leg.edge},{"from",leg.from},{"to",leg.to},{"ref",leg.road.ref},{"name",leg.road.name},{"flags",graph.roadFlags(v.road)},{"roadClass",(v.attributes>>24)&0x7fU},{"reason",why}};
      if(pairBlockers.emplace(leg.edge,why).second)++blockerFrequency[{leg.edge,why}];
      if(!blockerDetails.count(leg.edge))blockerDetails.emplace(leg.edge,detail);
      if(blockers.size()<40)blockers.push_back(std::move(detail));
    };
    for(size_t i=0;i<trip->legs.size();++i){
      const auto& leg=trip->legs[i];auto e=leg.edge;
      if(unknown.count(e)){block(leg,"unknown_collection_boundary");continue;}
      if(i==0||i+1==trip->legs.size())continue;
      if(events.count(e)){block(leg,"intermediate_collection_event");continue;}
      if(intervals.count(e)){
        if(!fullReviewedInterval(e))block(leg,"conflicting_existing_interval");
        continue;
      }
      if(covered.count(e)){block(leg,"covered_without_ticket_interval");continue;}
      if(!samePaidMainline(e,p.entry.road)&&!approvedAccess(e)&&!(chainageMode&&flaglessCorridor(e))){
        // Keep the rejection conservative, but distinguish the evidence
        // missing at this exact edge rather than a generic corridor error.
        const auto v=graph.edge(e);const auto& info=roadInfo(v);
        if(flaglessCorridor(e))
          block(leg,!chainageEligible?"flagless_mainline_without_closed_approaches_or_chainage":"flagless_mainline_without_constrained_chainage_proof");
        else if(((v.attributes>>24)&0x7fU)==1&&(info.flags&2u))
          block(leg,(!info.refs.empty()&&info.refs!=Strings{p.entry.road})?"foreign_motorway_link":"motorway_link_without_closed_access_proof");
        else if(sameCorridorMainline(e,p.entry.road))
          block(leg,"same_corridor_mainline_with_unproven_flags");
        else
          block(leg,"unproven_access_or_corridor_edge");
        continue;
      }
      if(approvedAccess(e)&&!sameCorridorMainline(e,p.entry.road))accessAdded.insert(e);
      if(chainageMode&&flaglessCorridor(e))flaglessAdded.insert(e);
      extra[e]={leg.from,leg.to,0.,graph.edge(e).distanceDm/10.,network};
    }
    if(!problem.empty()){
      row["blockers"]=blockers;row["uniqueBlockerCount"]=pairBlockers.size();
      row["entryAccessBlockers"]=entryAccess.blockers;row["exitAccessBlockers"]=exitAccess.blockers;
      reject(problem);continue;
    }
    auto trial=TollCrossingMatcher::parse(makeBinding(extra));trial.validateGraph(graph);
    std::vector<TollEdgeTraversal> traversals;
    for(const auto& leg:trip->legs)traversals.push_back({leg.edge,leg.from,leg.to,0.,graph.edge(leg.edge).distanceDm/10.,leg.road.ref,(leg.road.flags&4u)!=0});
    auto matched=trial.match(digests,"Portugal",traversals);
    if(!matched||!matched->complete||!matched->ticketCoverageComplete||!matched->accessCrossingsComplete||matched->chargeIds!=expectedEvents){
      reject("wrong_or_incomplete_charge_sequence");continue;
    }

    const auto expected=fareCells.at({p.entry.code,p.exit.code});
    J amounts=J::array();bool ok=true;
    for(int cls=1;cls<=4;++cls){
      auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
      const auto published=fareTariffs.entryExitFare({network,p.entry.code,p.exit.code},cls);
      check(published&&std::abs(*published-expected[cls-1])<1e-6,"Fare parser disagrees with explicit directed cell");
      auto applied=applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,trial,digests,false);
      if(!applied||!q.tollPriceExact||std::abs(q.tollEuros-expected[cls-1])>1e-6||
          q.edges!=trip->edges||q.nodes!=trip->nodes||q.meters!=trip->meters||q.seconds!=trip->seconds){ok=false;break;}
      amounts.push_back(q.tollEuros);
    }
    if(!ok){reject("production_matcher_or_price_rejected");continue;}
    ++routeExact;routePriceChecks+=4;routeValidatedLanes.insert(p.entry.edge);routeValidatedLanes.insert(p.exit.edge);
    exactStationPairs.emplace(p.entry.code,p.exit.code);
    for(auto& [e,v]:extra){
      auto [it,inserted]=routeInterior.emplace(e,v);
      check(inserted||(it->second.from==v.from&&it->second.to==v.to&&it->second.hi==v.hi&&it->second.network==v.network),"Conflicting route proof");
    }
    routeAccessEdges.insert(accessAdded.begin(),accessAdded.end());
    flaglessMainlineEdges.insert(flaglessAdded.begin(),flaglessAdded.end());
    if(chainageMode)++chainageRoutes;
    row["status"]="experimental_complete_quote";row["prices"]=amounts;row["interiorEdges"]=extra.size();row["accessEdges"]=accessAdded;row["flaglessMainlineEdges"]=flaglessAdded;row["routeEdges"]=trip->edges;
    routeProof.push_back(row);
  }
  check(routeAttempts==pairs.size()&&routeProof.size()==pairs.size(),"Eligible lane pair missing from exhaustive audit");
  writeJson(output/"directed-corridor-route-proof.json",routeProof);
  J worklist=J::array();
  std::vector<std::pair<std::pair<E,std::string>,size_t>> ranked(blockerFrequency.begin(),blockerFrequency.end());
  std::sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){
    if(a.second!=b.second)return a.second>b.second;
    return a.first<b.first;
  });
  for(const auto& [key,count]:ranked){
    auto row=blockerDetails.at(key.first);
    row["reason"]=key.second;row["affectedLanePairs"]=count;
    worklist.push_back(std::move(row));
  }
  writeJson(output/"directed-corridor-blocker-worklist.json",worklist);
  J coverageAudit={{"eligibleLanePairs",pairs.size()},{"attemptedLanePairs",routeAttempts},{"exactLanePairs",routeExact},
    {"distinctAttemptedStationPairs",attemptedStationPairs.size()},{"distinctExactStationPairs",exactStationPairs.size()},
    {"attemptedByRoad",attemptedByRoad},{"uniqueBlockingEdges",blockerDetails.size()},{"scope","eligible directed candidate lane pairs only"},{"productionPromotion",false}};
  writeJson(output/"directed-corridor-coverage-audit.json",coverageAudit);
  std::cout<<"DIRECTED_EXHAUSTIVE_AUDIT="<<coverageAudit.dump()<<'\n';
  // This separate candidate cannot change the shipped binding or the
  // earlier candidate used by the established regression matrix.
  if(!routeInterior.empty()){
    auto routeBinding=makeBinding(routeInterior);
    auto merged=TollCrossingMatcher::parse(routeBinding);merged.validateGraph(graph);
    write(output/"mainland.directed-corridor-candidate.csv",routeBinding);
  }
  // Independent ordinary navigation routes: the forced lane proof
  // cannot alone establish what Atlas actually selects for a user.
  // Never authorize a binding based solely on a successful price.
  J ordinaryAudit=J::array();size_t ordinaryExact=0,ordinaryAlternate=0;
  auto mergedText=makeBinding(routeInterior);
  auto mergedMatcher=TollCrossingMatcher::parse(mergedText);mergedMatcher.validateGraph(graph);
  auto traversalsOf=[&](const Route& route){
    std::vector<TollEdgeTraversal> result;
    for(const auto& leg:route.legs){const auto full=graph.edge(leg.edge).distanceDm/10.;
      result.push_back({leg.edge,leg.from,leg.to,std::clamp(full-leg.distance,0.,full),full,leg.road.ref,(leg.road.flags&4u)!=0});
    }
    return result;
  };
  auto ordinaryRoute=[&](Point from,Point to,int cls){
    RouteOptions op;op.tariffs=&roadTariffs;op.tariffCountry="Portugal";op.vehicleClass=cls;
    auto r=routeFromPosition(graph,from,to,op,std::nullopt);
    if(r)calibrateDriveEta(*r,graph);
    return r;
  };
  J exteriorAccessAudit=J::array();std::set<E> exteriorAccessEdges;
  size_t exteriorAccessExact=0;
  auto appendFree=[](std::string text,const std::set<E>& edges){
    if(!text.empty()&&text.back()!='\n')text+='\n';
    for(auto e:edges)text+="coverage;"+std::to_string(e)+";;;;;\n";
    return text;
  };
  // A longer exterior fork is not a generic length exception.
  // Independently certified entry lanes may split at a common node:
  // one graph edge contains the crossing, the other ends immediately
  // before the crossing on the parallel lane. Prove the same exterior
  // local road, exact station identity and physical collection position
  // before certifying the event-free branch as exterior.
  std::map<E,const J*> certifiedGateRows;
  for(const auto& row:candidates){
    const auto e=row.at("graphWitness").at("edge").get<E>();
    if(routeValidatedLanes.count(e)&&routeGates.count(e)&&accessProofs.at(e).closed)
      certifiedGateRows.emplace(e,&row);
  }
  auto exteriorEntryFork=[&](E edge,E from,E to,E next,const std::string& expected)->J{
    J result={{"proven",false}};
    if(cuts.count(edge)||uncertain.count(edge)||!certifiedGateRows.count(next))return result;
    const auto& actual=routeGates.at(next);
    if(actual.role!="entry"||actual.from!=to||!events.count(next)||events.at(next).size()!=1)return result;
    const auto& ev=events.at(next).front();
    if(ev.id!=expected||ev.from!=to||ev.offset>.02)return result;
    const auto& actualRow=*certifiedGateRows.at(next);
    const auto& trace=actualRow.at("localTrace").at("before");
    const auto exteriorRefs=trace.at("outsideRefs").get<Strings>();
    if(!trace.at("outside").get<bool>()||trace.at("truncated").get<bool>()||
       !trace.at("mainlines").empty()||exteriorRefs.empty())return result;
    const auto length=graph.edge(edge).distanceDm/10.;
    if(length<=100.||length>500.)return result;
    const auto actualPoint=gatePoint(points.at(actualRow.at("osmNode").get<Id>()));
    for(E peer=graph.offset(from);peer<graph.offset(from+1);++peer){
      if(peer==edge||!certifiedGateRows.count(peer)||!events.count(peer)||events.at(peer).size()!=1)continue;
      const auto& other=routeGates.at(peer);const auto& oe=events.at(peer).front();
      if(other.role!="entry"||other.code!=actual.code||other.road!=actual.road||
         oe.id!=expected||oe.from!=from||oe.to!=other.to||
         std::abs(oe.offset-length)>2.0)continue;
      const auto& peerRow=*certifiedGateRows.at(peer);
      const auto& side=peerRow.at("localTrace").at("before");
      if(!side.at("outside").get<bool>()||side.at("truncated").get<bool>()||
         !side.at("mainlines").empty()||side.at("outsideRefs").get<Strings>()!=exteriorRefs)continue;
      const auto& paid=peerRow.at("localTrace").at("after");
      const auto& actualPaid=actualRow.at("localTrace").at("after");
      if(paid.at("mainlineNodes")!=actualPaid.at("mainlineNodes"))continue;
      const auto separation=metres(actualPoint,gatePoint(points.at(peerRow.at("osmNode").get<Id>())));
      if(separation>50.)continue;
      // The branch ends exactly at the independently witnessed gate,
      // not at a paid mainline or another collection. Refuse any
      // additional incoming or outgoing connection at this endpoint
      // unless it is an already certified entry of the same identity.
      bool safe=true;
      for(E e=graph.offset(to);e<graph.offset(to+1);++e){
        if(!graph.edge(e).allows(Profile::drive)||e==next)continue;
        if(!certifiedGateRows.count(e)||!events.count(e)||events.at(e).size()!=1||
          events.at(e).front().id!=expected||events.at(e).front().offset>.02)safe=false;
      }
      for(E i=reverseOffsets[to];i<reverseOffsets[size_t(to)+1];++i)
        if(incoming[i].edge!=edge)safe=false;
      if(!safe)continue;
      return J{{"proven",true},{"peerEntryEdge",peer},{"actualEntryEdge",next},
        {"peerEntryOffsetMeters",oe.offset},{"branchMeters",length},{"physicalGateSeparationMeters",separation},
        {"exteriorRefs",exteriorRefs},{"sharedPaidMainlineNodes",paid.at("mainlineNodes")}};
    }
    return result;
  };
  // Exterior chains can have several graph edges after a verified exit
  // (or before an entry). Prove the entire weakly connected access
  // component, not merely the route that produced a missing price.
  // Stop at independently certified collection boundaries and public
  // non-tolled roads; refuse every paid mainline, unknown collection,
  // conflicting station, or unbounded continuation. Nothing inside the
  // paid network is classified free by this proof.
  auto proveExteriorChain=[&](E seed,E start,E target,const std::string& code,const std::string& road){
    J audit={{"proven",false},{"seed",seed},{"station",code},{"road",road}};
    std::set<E> visited,component,gateBoundaries,publicBoundaries,blockers;
    std::queue<E> pending;pending.push(start);pending.push(target);
    double length=0.;bool truncated=false;
    while(!pending.empty()){
      E node=pending.front();pending.pop();
      if(!visited.insert(node).second)continue;
      if(visited.size()>256||length>3000.){truncated=true;break;}
      auto inspect=[&](E edge,E from,E to,bool outbound){
        const auto v=graph.edge(edge);if(!v.allows(Profile::drive))return;
        if(cuts.count(edge)||events.count(edge)||unknown.count(edge)||uncertain.count(edge)){
          if(unknown.count(edge)||uncertain.count(edge)||!certifiedGateRows.count(edge)||
             !events.count(edge)||events.at(edge).size()!=1){blockers.insert(edge);return;}
          const auto& g=routeGates.at(edge);
          if(g.code!=code||g.road!=road||g.role!=(outbound?"entry":"exit")){
            blockers.insert(edge);return;
          }
          gateBoundaries.insert(edge);return;
        }
        const auto cls=(v.attributes>>24)&0x7fU;
        const auto flags=graph.roadFlags(v.road);
        auto rr=refs(graph.road(v.road).ref);
        if(intervals.count(edge)||routeInterior.count(edge)||(!rr.empty()&&rr!=Strings{road})){
          blockers.insert(edge);return;
        }
        if(!(flags&2u)&&!(flags&4u)&&cls>=3&&cls<=6){
          publicBoundaries.insert(edge);return;
        }
        if(!(flags&2u)||(cls!=1&&cls!=2)||v.distanceDm==0){
          blockers.insert(edge);return;
        }
        if(component.insert(edge).second)length+=v.distanceDm/10.;
        E next=outbound?to:from;
        if(!visited.count(next))pending.push(next);
      };
      for(E e=graph.offset(node);e<graph.offset(node+1);++e)inspect(e,node,graph.edge(e).target,true);
      for(auto i=reverseOffsets[node];i<reverseOffsets[size_t(node)+1];++i)
        inspect(incoming[i].edge,incoming[i].from,node,false);
    }
    bool ok=!truncated&&length<=3000.&&blockers.empty()&&component.count(seed)&&
      !gateBoundaries.empty()&&!publicBoundaries.empty();
    audit["proven"]=ok;audit["componentEdges"]=component;audit["gateBoundaries"]=gateBoundaries;
    audit["publicBoundaries"]=publicBoundaries;audit["blockers"]=blockers;
    audit["componentMeters"]=length;audit["truncated"]=truncated;
    return audit;
  };
  J chainAudit=J::array();
  for(const auto& p:pairs){
    J row={{"entry",p.entry.code},{"exit",p.exit.code},{"road",p.entry.road},{"entryEdge",p.entry.edge},{"exitEdge",p.exit.edge}};
    auto trip=ordinaryRoute(graph.point(p.entry.from),graph.point(p.exit.to),1);
    if(!trip){row["status"]="unroutable";ordinaryAudit.push_back(row);continue;}
    auto actual=mergedMatcher.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
    std::vector<std::string> expected={"entry:"+std::string(network)+":"+p.entry.code,"exit:"+std::string(network)+":"+p.exit.code};
    row["actualEdges"]=trip->edges;
    if(actual){row["events"]=actual->chargeIds;row["unreviewedEdges"]=actual->unreviewedEdges;}
    if(!actual||actual->chargeIds!=expected){++ordinaryAlternate;row["status"]="different_or_unproven_crossing_sequence";ordinaryAudit.push_back(row);continue;}
    J amounts=J::array();bool ok=true;
    const auto& expectedAmounts=fareCells.at({p.entry.code,p.exit.code});
    for(int cls=1;cls<=4;++cls){
      auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
      bool applied=applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,mergedMatcher,digests,true);
      if(!applied||!q.tollPriceExact||std::abs(q.tollEuros-expectedAmounts[cls-1])>1e-6||
          q.edges!=trip->edges||q.nodes!=trip->nodes||q.meters!=trip->meters||q.seconds!=trip->seconds){ok=false;break;}
      amounts.push_back(q.tollEuros);
    }
    row["status"]=ok?"ordinary_route_exact":"ordinary_route_incomplete";row["prices"]=amounts;
    ordinaryExact+=ok;ordinaryAudit.push_back(row);
    if(ok)continue;
    if(actual->unreviewedEdges.size()>1){
      // Some routes also contain a previously proven single-link
      // exterior. Reuse only already certified rows, then prove all
      // remaining missing links as closed station exterior components.
      auto trialText=appendFree(mergedText,exteriorAccessEdges);
      auto partial=TollCrossingMatcher::parse(trialText);partial.validateGraph(graph);
      auto remaining=partial.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
      if(!remaining||remaining->chargeIds!=expected||!remaining->ticketCoverageComplete)continue;
      std::set<E> proposed;J components=J::array();
      bool valid=true;
      auto ts=traversalsOf(*trip);
      std::optional<size_t> first,last;
      for(size_t i=0;i<ts.size();++i){
        auto one=mergedMatcher.match(digests,"Portugal",{ts[i]},nullptr,&graph);
        if(!one||!one->complete)continue;
        if(one->chargeIds==std::vector<std::string>{expected.front()})first=i;
        if(one->chargeIds==std::vector<std::string>{expected.back()})last=i;
      }
      if(!first||!last||*first>=*last)continue;
      for(E missing:remaining->unreviewedEdges){
        if(proposed.count(missing))continue;
        bool found=false;
        for(size_t i=0;i<trip->legs.size();++i){
          const auto& leg=trip->legs[i];if(leg.edge!=missing)continue;
          if(i>=*first&&i<=*last){valid=false;break;}
          auto proof=proveExteriorChain(missing,leg.from,leg.to,i<*first?p.entry.code:p.exit.code,p.entry.road);
          found=true;components.push_back(proof);
          if(!proof.at("proven").get<bool>()){valid=false;break;}
          // The matcher can require an explicit exterior review even
          // when a ramp has no OSM toll flag. That flag is not an
          // authority for charging or for refusing a topology proof.
          // Add ONLY the matcher-reported unresolved edges within the
          // proven component, never blanket coverage for its branches.
          const auto component=proof.at("componentEdges").get<std::set<E>>();
          for(E e:remaining->unreviewedEdges)
            if(component.count(e)&&!covered.count(e)&&!exteriorAccessEdges.count(e))proposed.insert(e);
        }
        if(!found)valid=false;
        if(!valid)break;
      }
      for(E e:remaining->unreviewedEdges)if(!proposed.count(e))valid=false;
      if(valid&&!proposed.empty()){
        auto trial=TollCrossingMatcher::parse(appendFree(trialText,proposed));trial.validateGraph(graph);
        auto proof=trial.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
        valid=proof&&proof->complete&&proof->ticketCoverageComplete&&proof->accessCrossingsComplete&&proof->chargeIds==expected;
        for(int cls=1;valid&&cls<=4;++cls){
          auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
          valid=applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,trial,digests,true)&&q.tollPriceExact&&
            std::abs(q.tollEuros-expectedAmounts[cls-1])<1e-6&&q.edges==trip->edges&&q.nodes==trip->nodes&&
            q.meters==trip->meters&&q.seconds==trip->seconds;
        }
        if(valid)exteriorAccessEdges.insert(proposed.begin(),proposed.end());
      }
      chainAudit.push_back({{"entry",p.entry.code},{"exit",p.exit.code},{"entryEdge",p.entry.edge},{"exitEdge",p.exit.edge},
        {"remainingEdges",remaining->unreviewedEdges},{"components",components},{"proposedEdges",proposed},{"exact",valid}});
      continue;
    }
    if(actual->unreviewedEdges.size()!=1)continue;
    const auto missing=actual->unreviewedEdges.front();
    // Only the immediate exterior side of the actual directed gate.
    // Ordinary routing may choose another lane of the same station.
    // Its observed crossing identity, not the forced-lane edge ID,
    // determines the boundary. An old toll flag alone is not a charge.
    J audit={{"entry",p.entry.code},{"exit",p.exit.code},{"road",p.entry.road},{"edge",missing}};
    bool adjacent=false,eligible=false;
    const auto traversals=traversalsOf(*trip);
    auto isActualGate=[&](size_t i,const std::string& id){
      auto single=mergedMatcher.match(digests,"Portugal",{traversals.at(i)},nullptr,&graph);
      return single&&single->complete&&single->chargeIds==std::vector<std::string>{id};
    };
    for(size_t i=0;i<trip->legs.size();++i){
      const auto& leg=trip->legs[i];if(leg.edge!=missing)continue;
      auto v=graph.edge(missing);auto flags=graph.roadFlags(v.road);auto rr=refs(leg.road.ref);
      bool before=i==0&&i+1<trip->legs.size()&&isActualGate(i+1,expected.front());
      bool after=i>0&&i+1==trip->legs.size()&&isActualGate(i-1,expected.back());
      adjacent=before||after;
      bool noOtherEdges=(before&&i==0)||(after&&i+1==trip->legs.size());
      bool directedGate=before?trip->legs[i+1].from==leg.to:after&&trip->legs[i-1].to==leg.from;
      // Preserve the established short-link policy. A longer entry
      // branch requires the separate exact fork proof, not a wider
      // radius or a price-only success. The same four-class replay
      // and final filtered-candidate validation still apply.
      J forkProof={{"proven",false}};
      const bool baseEligible=adjacent&&noOtherEdges&&directedGate&&actual->ticketCoverageComplete&&
        (flags&2u)&&v.allows(Profile::drive)&&
        ((v.attributes>>24)&0x7fU)==1&&(rr.empty()||rr==Strings{p.entry.road})&&
        !unknown.count(missing)&&!events.count(missing)&&!intervals.count(missing)&&
        !covered.count(missing)&&!routeInterior.count(missing)&&v.distanceDm>0;
      if(baseEligible&&before&&v.distanceDm>1000)
        forkProof=exteriorEntryFork(missing,leg.from,leg.to,trip->legs[i+1].edge,expected.front());
      eligible=baseEligible&&(v.distanceDm<=1000||forkProof.at("proven").get<bool>());
      audit["exteriorEntryForkProof"]=forkProof;
      if(adjacent){
        audit["observedGateEdge"]=before?trip->legs[i+1].edge:trip->legs[i-1].edge;
        audit["observedGateEvent"]=before?expected.front():expected.back();
      }
      audit["from"]=leg.from;audit["to"]=leg.to;audit["ref"]=leg.road.ref;audit["name"]=leg.road.name;
      audit["flags"]=flags;audit["roadClass"]=(v.attributes>>24)&0x7fU;
      audit["lengthMeters"]=v.distanceDm/10.;audit["adjacentToExpectedGate"]=adjacent;
      audit["atExteriorRouteEndpoint"]=noOtherEdges;audit["unknownCollection"]=unknown.count(missing)>0;
    }
    if(eligible){
      auto trial=TollCrossingMatcher::parse(appendFree(mergedText,{missing}));trial.validateGraph(graph);
      auto proof=trial.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
      bool passed=proof&&proof->complete&&proof->ticketCoverageComplete&&proof->accessCrossingsComplete&&proof->chargeIds==expected;
      for(int cls=1;passed&&cls<=4;++cls){
        auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
        passed=applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,trial,digests,true)&&q.tollPriceExact&&
          std::abs(q.tollEuros-expectedAmounts[cls-1])<1e-6&&q.edges==trip->edges&&q.nodes==trip->nodes&&
          q.meters==trip->meters&&q.seconds==trip->seconds;
      }
      if(passed){exteriorAccessEdges.insert(missing);++exteriorAccessExact;audit["status"]="experimental_exact";}
      else audit["status"]="price_or_sequence_rejected";
    }else audit["status"]="exterior_geometry_review_required";
    exteriorAccessAudit.push_back(std::move(audit));
  }
  writeJson(output/"ordinary-exterior-chain-audit.json",chainAudit);
  std::cout<<"ORDINARY_EXTERIOR_CHAIN_AUDIT="<<chainAudit.dump()<<'\n';
  writeJson(output/"ordinary-exterior-access-audit.json",exteriorAccessAudit);
  if(!exteriorAccessEdges.empty())write(output/"mainland.ordinary-access-candidate.csv",appendFree(mergedText,exteriorAccessEdges));
  std::cout<<"ORDINARY_EXTERIOR_ACCESS_AUDIT="<<J({{"attempted",exteriorAccessAudit.size()},{"exact",exteriorAccessExact},{"candidateFreeEdges",exteriorAccessEdges},{"productionPromotion",false}}).dump()<<'\n';
  writeJson(output/"ordinary-route-certification.json",ordinaryAudit);
  std::cout<<"ORDINARY_ROUTE_AUDIT="<<J({{"attempted",pairs.size()},{"exact",ordinaryExact},{"differentCrossingSequence",ordinaryAlternate},{"productionPromotion",false}}).dump()<<'\n';

  // Coimbra Sul northbound fixtures start on a southbound approach.
  // Actual navigation exits at Condeixa and re-enters there. The A13-1
  // Pinhal Interior corridor is legally exempt (Lei 37/2024, art. 2(b)).
  // Propose only missing edges strictly between the two known crossings,
  // with no unknown collection, paid interval or foreign road identity.
  // This is a separate candidate and does not change regression fixtures.
  const std::string exitCondeixa="exit:brisa-published:0119",entryCondeixa="entry:brisa-published:0119";
  std::set<E> exteriorEdges;J exteriorAudit=J::array();
  const auto fixture=repo/"android/native-app/src/androidTest/assets/tolls/a1-network-cases.csv";
  auto exteriorRoad=[&](const Leg& leg){
    auto v=graph.edge(leg.edge);auto ref=leg.road.ref;
    ref.erase(std::remove_if(ref.begin(),ref.end(),[](unsigned char ch){return ch==' '||ch=='\t';}),ref.end());
    if(ref=="A13-1"||ref=="IC2")return true;
    const auto cls=(v.attributes>>24)&0x7fU;
    return ref.empty()&&(graph.roadFlags(v.road)&2u)&&(cls==1||cls==2);
  };
  auto withExterior=[&](const std::set<E>& extra){
    auto result=mergedText;for(auto e:extra)result+="coverage;"+std::to_string(e)+";;;;;\n";return result;
  };
  for(const auto& line:lines(read(fixture))){
    auto f=split(line,';');if(f.size()!=8||!starts(f[0],"a1-network-0118-")||f[6]!="incomplete")continue;
    J row={{"id",f[0]},{"productionPromotion",false}};auto cls=std::stoi(f[5]);
    auto trip=ordinaryRoute({std::stod(f[1]),std::stod(f[2])},{std::stod(f[3]),std::stod(f[4])},cls);
    if(!trip){row["status"]="unroutable";exteriorAudit.push_back(row);continue;}
    auto actual=mergedMatcher.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
    if(!actual){row["status"]="matcher_failed";exteriorAudit.push_back(row);continue;}
    row["events"]=actual->chargeIds;
    auto journeys=entryExitJourneys(actual->chargeIds);
    if(!journeys||journeys->size()!=2||(*journeys)[0].entry!="0118"||(*journeys)[0].exit!="0119"||
       (*journeys)[1].entry!="0119"||(*journeys)[0].network!=network||(*journeys)[1].network!=network){
      row["status"]="unexpected_ticket_sequence";exteriorAudit.push_back(row);continue;
    }
    std::set<E> missing(actual->unreviewedEdges.begin(),actual->unreviewedEdges.end()),proposed;
    bool inside=false,finished=false,valid=true;double gapMeters=0.;J blockers=J::array();
    for(const auto& leg:trip->legs){
      auto e=leg.edge;
      if(events.count(e)){
        for(const auto& event:events.at(e)){
          if(event.id==exitCondeixa){if(inside||finished)valid=false;inside=true;}
          else if(event.id==entryCondeixa){if(!inside)valid=false;inside=false;finished=true;}
          else if(inside)valid=false;
        }
        if(missing.count(e))valid=false;
        continue;
      }
      if(inside){
        gapMeters+=leg.distance;
        if(unknown.count(e)||intervals.count(e)||routeInterior.count(e)||!exteriorRoad(leg)){
          valid=false;blockers.push_back({{"edge",e},{"ref",leg.road.ref},{"name",leg.road.name},{"flags",graph.roadFlags(graph.edge(e).road)},{"roadClass",(graph.edge(e).attributes>>24)&0x7fU}});
        }else if(missing.count(e))proposed.insert(e);
      }else if(missing.count(e))valid=false;
    }
    row["gapMeters"]=gapMeters;row["blockers"]=blockers;row["missingEdges"]=missing;
    if(!valid||!finished||inside||gapMeters>5000.||proposed!=missing||proposed.empty()){
      row["status"]="exterior_proof_incomplete";exteriorAudit.push_back(row);continue;
    }
    auto trial=TollCrossingMatcher::parse(withExterior(proposed));trial.validateGraph(graph);
    auto q=*trip;
    auto first=fareTariffs.entryExitFare((*journeys)[0],cls),second=fareTariffs.entryExitFare((*journeys)[1],cls);
    if(!first||!second||!applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,trial,digests,true)||!q.tollPriceExact||
       std::abs(q.tollEuros-(*first+*second))>1e-6||q.edges!=trip->edges||q.nodes!=trip->nodes||q.meters!=trip->meters||q.seconds!=trip->seconds){
      row["status"]="two_journey_price_unproven";exteriorAudit.push_back(row);continue;
    }
    exteriorEdges.insert(proposed.begin(),proposed.end());row["status"]="experimental_two_journey_exact";
    row["price"]=q.tollEuros;row["newFreeEdges"]=proposed;exteriorAudit.push_back(row);
  }
  writeJson(output/"coimbra-exterior-route-audit.json",exteriorAudit);
  if(!exteriorEdges.empty())write(output/"mainland.exterior-candidate.csv",withExterior(exteriorEdges));
  // Release candidate: test the 17-edge exterior fix alone, on the
  // original shipped binding, without any experimental station events.
  // The independent matrix stage below checks all 635 route fixtures.
  const std::set<E> reviewedCoimbraEdges={542449,542450,542452,542453,542457,542458,542459,998951,998953,1715205,2322405,2322408,2322413,2322414,5806776,5813793,5813794};
  size_t isolatedExact=0;
  if(exteriorEdges==reviewedCoimbraEdges&&exteriorAudit.size()==10){
    auto baselineText=read(binding);
    auto isolatedText=appendFree(baselineText,exteriorEdges);
    auto isolated=TollCrossingMatcher::parse(isolatedText);isolated.validateGraph(graph);
    for(const auto& line:lines(read(fixture))){
      auto f=split(line,';');if(f.size()!=8||!starts(f[0],"a1-network-0118-")||f[6]!="incomplete")continue;
      auto cls=std::stoi(f[5]);auto trip=ordinaryRoute({std::stod(f[1]),std::stod(f[2])},{std::stod(f[3]),std::stod(f[4])},cls);
      if(!trip)continue;
      auto proof=isolated.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
      if(!proof||!proof->complete||!proof->ticketCoverageComplete||!proof->accessCrossingsComplete)continue;
      auto journeys=entryExitJourneys(proof->chargeIds);
      if(!journeys||journeys->size()!=2||(*journeys)[0].entry!="0118"||(*journeys)[0].exit!="0119"||(*journeys)[1].entry!="0119")continue;
      auto first=fareTariffs.entryExitFare((*journeys)[0],cls),second=fareTariffs.entryExitFare((*journeys)[1],cls);
      auto q=*trip;
      if(first&&second&&applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,isolated,digests,true)&&q.tollPriceExact&&
        std::abs(q.tollEuros-(*first+*second))<1e-6&&q.edges==trip->edges&&q.nodes==trip->nodes&&q.meters==trip->meters&&q.seconds==trip->seconds)++isolatedExact;
    }
    if(isolatedExact==10)write(output/"mainland.coimbra-release-candidate.csv",isolatedText);
  }
  // P0: omit every experimental event without a complete forced-lane
  // price proof. Re-run ordinary routes with the *filtered* binding
  // itself, not the broader experimental association.
  std::set<E> excludedEvents;J releaseEvents=J::array(),deferredEvents=J::array();
  for(const auto& event:promoted){
    auto e=event.at("graphWitness").at("edge").get<E>();
    if(routeValidatedLanes.count(e))releaseEvents.push_back(event);
    else {excludedEvents.insert(e);deferredEvents.push_back(event);}
  }
  std::string releaseText;
  for(const auto& l:lines(appendFree(mergedText,exteriorAccessEdges))){
    if(l.empty())continue;
    if(starts(l,"coverage;")||starts(l,"crossing;")||starts(l,"network;")){
      auto f=split(l,';');if(excludedEvents.count(E(std::stoul(f[1]))))continue;
    }
    releaseText+=l+"\n";
  }
  auto releaseMatcher=TollCrossingMatcher::parse(releaseText);releaseMatcher.validateGraph(graph);
  // The unresolved inbound cut must not become free or acquire a
  // fabricated event through the directed-exit exception.
  for(const auto& line:lines(releaseText)){
    if(!starts(line,"coverage;")&&!starts(line,"crossing;")&&!starts(line,"network;"))continue;
    auto f=split(line,';');
    check(!unresolvedExitBoundaries.count(E(std::stoul(f[1]))),"Directed exit proof accidentally reviewed an unresolved incoming edge");
  }
  size_t releaseExact=0;J releaseRoutes=J::array(),splitTrips=J::array();
  std::set<std::pair<E,E>> rejectedPairs;
  for(const auto& row:routeProof)if(row.at("status")=="rejected")
    rejectedPairs.emplace(row.at("entryEdge").get<E>(),row.at("exitEdge").get<E>());
  for(const auto& p:pairs){
    auto trip=ordinaryRoute(graph.point(p.entry.from),graph.point(p.exit.to),1);
    bool ok=bool(trip);J amounts=J::array();
    if(ok){
      auto proof=releaseMatcher.match(digests,"Portugal",traversalsOf(*trip),nullptr,&graph);
      const std::vector<std::string> expected={"entry:"+std::string(network)+":"+p.entry.code,"exit:"+std::string(network)+":"+p.exit.code};
      // A turn via Coimbra Norte is two tickets. A single-pair price
      // cannot serve as its oracle. Require explicit negative evidence for
      // every class, including the actual intermediate exit and re-entry.
      if(proof&&!proof->complete&&p.entry.edge==998716&&p.entry.code=="0118"&&
          (p.exit.code=="0125"||p.exit.code=="0135")&&
          rejectedPairs.count({p.entry.edge,p.exit.edge})&&
          routeValidatedLanes.count(p.entry.edge)&&routeValidatedLanes.count(p.exit.edge)&&
          !proof->unreviewedEdges.empty()&&proof->chargeIds==std::vector<std::string>{
            expected.front(),"exit:brisa-published:0117","entry:brisa-published:0117",expected.back()}){
        for(int cls=1;cls<=4;++cls){
          auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
          check(!applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,releaseMatcher,digests,true)&&
            !q.tollPriceExact&&q.edges==trip->edges&&q.nodes==trip->nodes&&q.seconds==trip->seconds&&q.meters==trip->meters,
            "Unreviewed Coimbra Norte re-entry returned a confirmed charge or changed navigation");
        }
        splitTrips.push_back({{"entryEdge",p.entry.edge},{"exitEdge",p.exit.edge},{"events",proof->chargeIds},
          {"unreviewedEdges",proof->unreviewedEdges},{"negativeClassChecks",4}});
      }
      ok=proof&&proof->complete&&proof->ticketCoverageComplete&&proof->accessCrossingsComplete&&proof->chargeIds==expected;
      for(int cls=1;ok&&cls<=4;++cls){
        auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
        ok=applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,releaseMatcher,digests,true)&&q.tollPriceExact&&
          std::abs(q.tollEuros-fareCells.at({p.entry.code,p.exit.code})[cls-1])<1e-6&&q.edges==trip->edges&&q.nodes==trip->nodes&&q.meters==trip->meters&&q.seconds==trip->seconds;
        if(ok)amounts.push_back(q.tollEuros);
      }
    }
    releaseExact+=ok;releaseRoutes.push_back({{"entry",p.entry.code},{"exit",p.exit.code},{"entryEdge",p.entry.edge},{"exitEdge",p.exit.edge},{"exact",ok},{"prices",amounts}});
  }
  writeJson(output/"release-candidate-events.json",releaseEvents);
  writeJson(output/"release-deferred-events.json",deferredEvents);
  writeJson(output/"release-candidate-routes.json",releaseRoutes);
  writeJson(output/"unconfirmed-split-tickets.json",splitTrips);
  if(releaseExact>0&&releaseExact+splitTrips.size()==pairs.size()&&routeExact+splitTrips.size()==pairs.size())
    write(output/"mainland.certified-release-candidate.csv",releaseText);
  // Fixed charge identities are separate from ticket station identities.
  // Source-proven direction and an exact retained lane witness are required.
  // A candidate overlay is not the shipped binding; do not let an uncertain
  // historical DDIE code or a nearby full-width plaza activate money.
  const auto fixedTargets=readJson(config/"portugal-fixed-facility-targets.json");
  check(fixedTargets.at("schemaVersion")==1&&fixedTargets.at("country")=="Portugal"&&
    fixedTargets.at("status")=="candidate-only","Wrong fixed facility target scope");
  J fixedProofs=J::array();size_t fixedCandidateFacilities=0,fixedCandidateLanes=0,fixedOrdinaryExact=0;
  std::string fixedOverlay=releaseText;
  auto mainlineSense=[&](const J& trace,const std::string& role,const std::string& road){
    Strings senses;
    const auto& side=trace.at(role=="entry"?"after":"before");
    for(auto n:side.at("mainlineNodes").get<std::vector<E>>()){
      auto consider=[&](E e,E from,E to){
        if(!sameCorridorMainline(e,road)||!graph.edge(e).allows(Profile::drive))return;
        double dx=graph.point(to).lon-graph.point(from).lon;
        if(std::abs(dx)>.00002)senses.insert(dx>0?"east":"west");
      };
      if(role=="entry"){
        for(E e=graph.offset(n);e<graph.offset(n+1);++e)consider(e,n,graph.edge(e).target);
      }else{
        for(auto i=reverseOffsets[n];i<reverseOffsets[size_t(n)+1];++i)consider(incoming[i].edge,incoming[i].from,n);
      }
    }
    return senses;
  };
  // Separate an open-system access from a neighboring ticket plaza
  // using directed reachability, not the old OSM paid flag. Each side
  // starts with the observed crossing edge as its incoming/outgoing
  // state, so legal turn restrictions apply even at the gate itself.
  // Stop at ALL other known or unresolved collection boundaries.
  // Official sections define the geographic side, never a new charge.
  auto proveOpenSide=[&](E gate,E from,E to,bool reverse,const J& spec,const std::string& road){
    const auto centre=point(spec.at("center")),toward=point(spec.at("towardOpen"));
    const double lonScale=std::cos(centre.lat*pi/180.);
    const double x=(toward.lon-centre.lon)*lonScale,y=toward.lat-centre.lat;
    const double axis=std::hypot(x,y);
    check(axis>0.,"Invalid open system axis");
    auto projection=[&](Point q){return ((q.lon-centre.lon)*lonScale*x+(q.lat-centre.lat)*y)/axis*111320.;};
    const double minOpen=spec.at("minOpenMeters").get<double>();
    const auto local=spec.at("localRefs").get<Strings>();
    constexpr double limit=4200.;
    constexpr size_t budget=24000;
    using Item=std::tuple<double,E,E>;
    std::priority_queue<Item,std::vector<Item>,std::greater<Item>> queue;
    std::unordered_map<E,double> best{{gate,0.}};queue.emplace(0.,gate,from);
    Strings terminals;std::set<E> terminalEdges,otherGates,unresolvedGates;
    bool truncated=false;size_t expanded=0;
    while(!queue.empty()){
      auto [cost,e,a]=queue.top();queue.pop();
      if(best.at(e)!=cost)continue;
      if(++expanded>budget){truncated=true;break;}
      const auto v=graph.edge(e);E n=reverse?a:v.target;
      if(e!=gate){
        const auto info=graph.road(v.road);const auto flags=graph.roadFlags(v.road);
        const auto cls=(v.attributes>>24)&0x7fU;
        const auto rr=refs(info.ref);
        bool localRef=intersects(rr,local);
        for(auto part:split(info.ref,';'))for(const auto& r:local)
          if(normalized(part)==normalized(r))localRef=true;
        const double side=projection(graph.point(n));
        if(cls==1&&!(flags&2u)&&rr==Strings{road}&&std::abs(side)>=minOpen){
          terminals.insert(side>0?"open":"closed");terminalEdges.insert(e);continue;
        }
        if(!(flags&2u)&&localRef){terminals.insert("local");terminalEdges.insert(e);continue;}
        if(!(flags&2u)&&cls>=3&&cls<=6&&!rr.count(road)){
          // A public road not belonging to the independently named
          // local access is a competing terminal, not a free proof.
          terminals.insert("foreign");terminalEdges.insert(e);continue;
        }
        if(cls==1&&!(flags&2u)&&!rr.empty()&&!rr.count(road)&&!localRef){
          terminals.insert("foreign");terminalEdges.insert(e);continue;
        }
      }
      auto visit=[&](E next,E source,E target){
        if(next==gate)return;
        auto edge=graph.edge(next);
        if(!edge.allows(Profile::drive)||source==target)return;
        if(reverse){
          if(source==v.target||!graph.turnAllowed(a,edge.road,v.road,source,v.target))return;
        }else if(target==a||!graph.turnAllowed(v.target,v.road,edge.road,a,target))return;
        if(cuts.count(next)||unknown.count(next)||uncertain.count(next)||events.count(next)){
          otherGates.insert(next);
          if(uncertain.count(next)&&!cuts.count(next))unresolvedGates.insert(next);
          return;
        }
        double value=cost+edge.distanceDm/10.;
        if(value>limit||metres(centre,graph.point(reverse?source:target))>limit){
          truncated=true;return;
        }
        auto it=best.find(next);
        if(it==best.end()||value<it->second){best[next]=value;queue.emplace(value,next,source);}
      };
      if(reverse){
        for(auto i=reverseOffsets[n];i<reverseOffsets[size_t(n)+1];++i)visit(incoming[i].edge,incoming[i].from,n);
      }else{
        for(E next=graph.offset(n);next<graph.offset(n+1);++next)visit(next,n,graph.edge(next).target);
      }
    }
    return J({{"terminals",terminals},{"terminalEdges",terminalEdges},{"otherCollectionEdges",otherGates},
      {"unresolvedCollectionEdges",unresolvedGates},{"truncated",truncated},{"expanded",expanded}});
  };
  for(const auto& facility:fixedTargets.at("facilities")){
    const auto id=facility.at("chargeId").get<std::string>(),road=facility.at("road").get<std::string>();
    const bool eligibleIdentity=facility.at("allowCandidate").get<bool>();
    auto prices=facility.at("prices").get<std::array<double,4>>();
    for(int cls=1;cls<=4;++cls){
      auto price=fixedTariffs.fixedCharge(id,cls);
      check(price&&std::abs(*price-prices[cls-1])<1e-6,"Fixed target price differs from published catalog: "+id);
    }
    J rows=J::array();std::map<E,J> accepted;Strings roles;
    for(const auto& lane:facility.at("lanes")){
      auto n=lane.at("node").get<Id>();auto e=lane.at("edge").get<E>();
      J row={{"osmNode",n},{"edge",e},{"status","geometry_or_identity_review_required"}};
      if(!points.count(n)||matches[n].size()!=1||!traces.count(n)){rows.push_back(row);continue;}
      const auto& v=matches[n].front();const auto& t=traces.at(n);
      row["geometry"]=v;row["trace"]=t;
      if(v.at("edge").get<E>()!=e||edgeNodes[e].size()!=1||known.count(n)||events.count(e)||intervals.count(e)||covered.count(e)){
        row["status"]="conflicting_or_changed_geometry";rows.push_back(row);continue;
      }
      const auto& way=ways.at(v.at("sourceWay").get<Id>());
      const auto& tags=way.at("tags");auto role=t.at("role").get<std::string>();
      row["sourceTags"]=tags;
      auto senses=role.empty()?Strings{}:mainlineSense(t,role,road);row["mainlineSense"]=senses;
      if(!eligibleIdentity){row["status"]="operator_lane_identity_pending";rows.push_back(row);continue;}
      if(facility.contains("openBoundary")){
        const auto& spec=facility.at("openBoundary");
        auto a=v.at("fromNode").get<E>(),b=v.at("toNode").get<E>();
        auto before=proveOpenSide(e,a,b,true,spec,road),after=proveOpenSide(e,a,b,false,spec,road);
        row["openBoundaryBefore"]=before;row["openBoundaryAfter"]=after;
        auto clean=[](const J& side,const Strings& expected){
          return side.at("terminals").get<Strings>()==expected&&!side.at("truncated").get<bool>()&&
            side.at("unresolvedCollectionEdges").empty();
        };
        auto open=[](const J& side){
          return side.at("terminals").get<Strings>()==Strings{"open"}&&!side.at("truncated").get<bool>()&&
            side.at("otherCollectionEdges").empty();
        };
        // One side must reach the independently named open section
        // without another gate, the other the named external access.
        // In particular a closed-system ramp cannot be relabeled as
        // fixed just because it connects to the same motorway.
        auto localSide=[&](const J& side,const std::string& expectedRole){
          if(clean(side,Strings{"local"}))return true;
          if(!spec.contains("localAliasProof")||!clean(side,Strings{"foreign"}))return false;
          const auto& alias=spec.at("localAliasProof");
          const bool entry=expectedRole=="entry";
          const auto lanes=alias.at(entry?"entryGateEdges":"exitGateEdges").get<std::set<E>>();
          const auto terminals=alias.at(entry?"entryTerminals":"exitTerminals").get<std::set<E>>();
          const auto peers=alias.at(entry?"localEntryPeers":"localExitPeers").get<std::set<E>>();
          auto observed=side.at("otherCollectionEdges").get<std::set<E>>();
          if(!lanes.count(e)||side.at("terminalEdges").get<std::set<E>>()!=terminals||
             observed!=peers)return false;
          if(tags.value("destination",std::string{})!=alias.at(entry?"entryDestination":"exitDestination").get<std::string>())return false;
          if(!entry&&tags.value("destination:ref",std::string{})!=alias.at("exitDestinationRef").get<std::string>())return false;
          // The paired original exit lanes independently label EN252;
          // ensure those exact source-way identities and opposing local
          // terminals still exist, even while checking an entry lane.
          for(const auto& peer:facility.at("lanes")){
            auto pe=peer.at("edge").get<E>();if(!alias.at("exitGateEdges").get<std::set<E>>().count(pe))continue;
            auto pn=peer.at("node").get<Id>();
            if(matches[pn].size()!=1||matches[pn].front().at("edge").get<E>()!=pe)return false;
            const auto& pt=ways.at(matches[pn].front().at("sourceWay").get<Id>()).at("tags");
            if(pt.value("destination:ref",std::string{})!=alias.at("exitDestinationRef").get<std::string>()||
               pt.value("destination",std::string{})!=alias.at("exitDestination").get<std::string>())return false;
          }
          for(auto te:terminals){
            auto v=graph.edge(te);auto cls=(v.attributes>>24)&0x7fU;
            if(!v.allows(Profile::drive)||cls<3||cls>6||(graph.roadFlags(v.road)&6u)||cuts.count(te)||events.count(te))return false;
          }
          row["localAliasEvidence"]="exact_paired_exterior_terminals_and_original_EN252_exit";
          return true;
        };
        if(open(before)&&localSide(after,"exit"))role="exit";
        else if(localSide(before,"entry")&&open(after))role="entry";
        else {
          row["status"]="open_closed_boundary_not_separated";rows.push_back(row);continue;
        }
        row["openBoundaryRole"]=role;
        if(tags.value("oneway",std::string{})!="yes"||
           (tags.value("highway",std::string{})!="motorway_link"&&tags.value("highway",std::string{})!="motorway"&&tags.value("highway",std::string{})!="trunk")){
          row["status"]="open_boundary_source_direction_rejected";rows.push_back(row);continue;
        }
      }else{
        auto expectedRole=lane.at("role").get<std::string>(),expectedSense=lane.at("sense").get<std::string>();
        auto destination=lane.at("destination").get<std::string>();
        const auto& side=t.at(expectedRole=="entry"?"after":"before");
        if(role!=expectedRole||senses!=Strings{expectedSense}||side.at("mainlines").get<Strings>()!=Strings{road}||
           tags.value("oneway",std::string{})!="yes"||tags.value("highway",std::string{})!="motorway_link"||
           tags.value("destination",std::string{}).find(destination)==std::string::npos){
          row["status"]="directed_access_proof_rejected";rows.push_back(row);continue;
        }
      }
      auto from=v.at("fromNode").get<E>(),to=v.at("toNode").get<E>();
      // Exercise exactly the serialized crossing boundary. A raw double
      // can be a fraction of a nanometre above its nine-decimal CSV value,
      // which correctly counts the crossing on the half-open "before"
      // interval and incorrectly rejects our test, not the matcher.
      const double offset=std::stod(number(v.at("offsetMeters").get<double>()));
      const double length=v.at("lengthMeters");
      if(from>=graph.nodeCount()||e<graph.offset(from)||e>=graph.offset(from+1)||graph.edge(e).target!=to||
        !graph.edge(e).allows(Profile::drive)||std::abs(graph.edge(e).distanceDm/10.-length)>1e-6||offset<0||offset>=length){
        row["status"]="edge_witness_rejected";rows.push_back(row);continue;
      }
      std::string rowsText="coverage;"+std::to_string(e)+";;;;;\n"+
        "crossing;"+std::to_string(e)+";"+std::to_string(from)+";"+std::to_string(to)+";"+number(offset)+";"+number(length,1)+";"+id+"\n";
      auto trial=TollCrossingMatcher::parse(fixedOverlay+rowsText);trial.validateGraph(graph);
      auto test=[&](E a,E b,double lo,double hi){return trial.match(digests,"Portugal",{{e,a,b,lo,hi,road,true}});};
      auto full=test(from,to,0.,length),before=test(from,to,0.,offset),after=test(from,to,offset+(length-offset)*.5,length);
      auto reverse=test(to,from,0.,length);
      row["crossingChecks"]={{"serializedOffsetMeters",offset},
        {"full",full&&full->complete&&full->chargeIds==std::vector<std::string>{id}},
        {"before",before&&before->chargeIds.empty()},
        {"after",after&&after->chargeIds.empty()},{"reverseRejected",!reverse}};
      if(!full||!full->complete||full->chargeIds!=std::vector<std::string>{id}||!before||!before->chargeIds.empty()||
         !after||!after->chargeIds.empty()||reverse){
        row["status"]="crossing_semantics_rejected";rows.push_back(row);continue;
      }
      row["status"]="fixed_crossing_candidate";row["bindingRows"]=rowsText;row["priceChecks"]=4;
      auto trip=ordinaryRoute(graph.point(from),graph.point(to),1);
      bool exact=bool(trip);
      if(exact)for(int cls=1;exact&&cls<=4;++cls){
        auto q=*trip;q.tollVehicleClass=cls;q.tollVehicleClasses={cls};
        auto proof=trial.match(digests,"Portugal",traversalsOf(q),nullptr,&graph);
        exact=proof&&proof->complete&&proof->chargeIds==std::vector<std::string>{id}&&
          applyTollCharges(graph,q,&fixedTariffs,&fareTariffs,trial,digests,true)&&q.tollPriceExact&&
          std::abs(q.tollEuros-prices[cls-1])<1e-6&&q.edges==trip->edges&&q.nodes==trip->nodes&&q.meters==trip->meters&&q.seconds==trip->seconds;
      }
      row["ordinaryShortRouteExact"]=exact;fixedOrdinaryExact+=exact;
      if(exact){accepted.emplace(e,row);roles.insert(role);}
      else row["status"]="ordinary_route_proof_incomplete";
      rows.push_back(std::move(row));
    }
    // Both sides of the physical access must have evidence. A failed
    // direction check is reported rather than silently dropping a lane
    // into production. Other candidate overlays remain untouched.
    bool complete=eligibleIdentity&&roles==Strings{"entry","exit"};
    if(complete){
      ++fixedCandidateFacilities;fixedCandidateLanes+=accepted.size();
      for(const auto& [_,v]:accepted)fixedOverlay+=v.at("bindingRows").get<std::string>();
    }
    fixedProofs.push_back({{"chargeId",id},{"road",road},{"identityEvidence",facility.at("identityEvidence")},
      {"candidateComplete",complete},{"acceptedLanes",accepted.size()},{"lanes",rows},{"productionPromotion",false}});
  }
  writeJson(output/"fixed-facility-directed-candidate-proof.json",fixedProofs);
  if(fixedCandidateFacilities){
    auto fixedMatcher=TollCrossingMatcher::parse(fixedOverlay);fixedMatcher.validateGraph(graph);
    write(output/"mainland.fixed-facility-candidate.csv",fixedOverlay);
  }
  std::cout<<"FIXED_FACILITY_DIRECTED_AUDIT="<<J({{"facilities",fixedTargets.at("facilities").size()},{"candidateFacilities",fixedCandidateFacilities},
    {"candidateLanes",fixedCandidateLanes},{"ordinaryShortRoutesExact",fixedOrdinaryExact},{"productionPromotion",false}}).dump()<<'\n';
  // P4: explicit denominator for every catalogue identity and graph edge.
  // This is a conservative graph-based metric, not traffic-weighted coverage.
  auto coverageMetrics=[&](const std::string& bindingText){
    std::set<E> edgeSet;Strings charges,entryIds,exitIds;
    for(const auto& l:lines(bindingText)){
      if(starts(l,"coverage;"))edgeSet.insert(E(std::stoul(split(l,';')[1])));
      else if(starts(l,"crossing;")){
        auto id=split(l,';').back();if(starts(id,"entry:"))entryIds.insert(id.substr(6));
        else if(starts(id,"exit:"))exitIds.insert(id.substr(5));else charges.insert(id);
      }
    }
    size_t paidEdges=0,reviewedPaid=0;double paidMeters=0,reviewedMeters=0;
    for(E a=0;a<graph.nodeCount();++a)for(E e=graph.offset(a);e<graph.offset(a+1);++e){
      auto v=graph.edge(e);if(!v.allows(Profile::drive)||!(graph.roadFlags(v.road)&4u))continue;
      ++paidEdges;paidMeters+=v.distanceDm/10.;if(edgeSet.count(e)){++reviewedPaid;reviewedMeters+=v.distanceDm/10.;}
    }
    size_t pairsAddressable=0,pairsPublished=0;
    for(const auto& l:lines(candidateFareText)){
      if(l.empty()||starts(l,"#")||starts(l,"network;"))continue;auto f=split(l,';');++pairsPublished;
      pairsAddressable+=entryIds.count(f[0]+":"+f[1])&&exitIds.count(f[0]+":"+f[2]);
    }
    Strings both=entryIds;both.insert(exitIds.begin(),exitIds.end());
    size_t entryRequired=0,exitRequired=0,allRoles=0;J missing=J::array();
    for(const auto& [id,station]:registry){
      bool hasEntry=entryIds.count(id),hasExit=exitIds.count(id);
      entryRequired+=station.roles.count("entry");exitRequired+=station.roles.count("exit");
      bool complete=(!station.roles.count("entry")||hasEntry)&&(!station.roles.count("exit")||hasExit);
      allRoles+=complete;
      if(!complete){
        J roads=J::array();
        for(const auto& [road,codes]:officialChainages)
          if(starts(id,std::string(network)+":")&&codes.count(id.substr(id.find(':')+1)))roads.push_back(road);
        missing.push_back({{"station",id},{"officialNames",station.names},{"officialRoads",roads},{"requiredRoles",station.roles},
          {"entryMapped",hasEntry},{"exitMapped",hasExit}});
      }
    }
    return J({{"mappedFixedIdentities",charges.size()},{"mappedStationIdentities",both.size()},{"mappedEntryIdentities",entryIds.size()},{"mappedExitIdentities",exitIds.size()},
      {"stationsWithAllPublishedRoles",allRoles},{"publishedEntryIdentities",entryRequired},{"publishedExitIdentities",exitRequired},{"missingStationRoles",missing},
      {"publishedStationIdentities",registry.size()},{"addressablePublishedFarePairs",pairsAddressable},{"publishedFarePairs",pairsPublished},
      {"coveredDirectedEdges",edgeSet.size()},{"osmFlaggedDrivableEdges",paidEdges},{"coveredOsmFlaggedEdges",reviewedPaid},{"osmFlaggedDirectedMeters",paidMeters},{"coveredOsmFlaggedDirectedMeters",reviewedMeters}});
  };
  auto baselineMetrics=coverageMetrics(read(binding)),candidateMetrics=coverageMetrics(releaseText);
  writeJson(output/"national-station-missing-roles.json",candidateMetrics.at("missingStationRoles"));
  baselineMetrics.erase("missingStationRoles");candidateMetrics.erase("missingStationRoles");
  J releaseCoverage={{"baseline",baselineMetrics},{"candidate",candidateMetrics},
    {"ordinaryExact",releaseExact},{"ordinaryAttempted",pairs.size()},{"eventsWithRouteProof",releaseEvents.size()},{"deferredEvents",deferredEvents.size()},
    {"productionPromotion",false},{"scope","Published identity and OSM-flagged directed edge coverage; not all active facilities or national route coverage"}};
  writeJson(output/"national-release-coverage.json",releaseCoverage);
  std::cout<<"NATIONAL_RELEASE_COVERAGE="<<releaseCoverage.dump()<<'\n';
  std::cout<<"COIMBRA_ISOLATED_RELEASE_AUDIT="<<J({{"exact",isolatedExact},{"expected",10},{"candidateEdges",exteriorEdges.size()},{"productionPromotion",false}}).dump()<<'\n';
  std::cout<<"COIMBRA_EXTERIOR_AUDIT="<<J({{"cases",exteriorAudit.size()},{"proposedFreeEdges",exteriorEdges.size()},{"productionPromotion",false},{"results",exteriorAudit}}).dump()<<'\n';
  std::cout<<"DIRECTED_ROUTE_AUDIT="<<J({{"attempted",routeAttempts},{"eligiblePairs",pairs.size()},{"reconciledReviewedOffsets",reconciledOffsets},{"terminalServiceSpurs",terminalServiceEdges.size()},{"officialChainageRoutes",chainageRoutes},{"flaglessMainlineEdges",flaglessMainlineEdges.size()},{"forcedLaneRoutes",forcedLaneRoutes},{"closedAccesses",closedAccesses},{"closedAccessEdges",closedAccessEdges.size()},{"newAccessEdges",routeAccessEdges.size()},{"completeExperimentalQuotes",routeExact},{"classPriceChecks",routePriceChecks},{"validatedEndpointLanes",routeValidatedLanes.size()},{"newInteriorEdges",routeInterior.size()},{"rejections",routeRejections},{"productionPromotion",false}}).dump()<<'\n';
  J summary={{"status","candidate-only"},{"implementation","native-c++"},{"graphDigests",digests},{"sourceSha256",pbfSha},{"captureSha256",captureSha},{"officialDeviceCount",all.size()},{"stationIdentities",registry.size()},{"physicalCandidates",points.size()},{"uniqueGraphWitnesses",712},{"localDirectedRoles",roles},{"localKnownRoleControls",controls},{"experimentalEvents",promoted.size()},{"experimentalStationIdentities",candidateIds.size()},{"experimentalStationIds",candidateIds},{"unknownBoundaryEdges",unknownCount},{"conflictedComponents",conflicts},{"closedPaidComponents",closed},{"newInteriorEdges",interior},{"newInteriorMeters",interiorMeters},{"missingFixedTariffs",missingFixed.size()},{"sequenceCorridors",sequences.size()},{"directedRouteAttempts",routeAttempts},{"reconciledReviewedOffsets",reconciledOffsets},{"terminalServiceSpurs",terminalServiceEdges.size()},{"officialChainageRoutes",chainageRoutes},{"flaglessMainlineEdges",flaglessMainlineEdges.size()},{"directedForcedLaneRoutes",forcedLaneRoutes},{"closedPaidAccesses",closedAccesses},{"closedPaidAccessEdges",closedAccessEdges.size()},{"directedRouteNewAccessEdges",routeAccessEdges.size()},{"directedRouteExactCandidates",routeExact},{"directedRoutePriceChecks",routePriceChecks},{"directedRouteInteriorEdges",routeInterior.size()},{"directedRouteValidatedLanes",routeValidatedLanes.size()},{"directedRouteRejections",routeRejections},{"candidateRuntimeChecks",edgeChecks},{"candidateIdentityConsistencyChecks",semanticChecks},{"officialDDIESources",sourceReport.size()},{"officialDDIESourcesDownloaded",importedSources},{"officialDDIEStructuredSources",structuredSources},{"officialDDIERows",inventory.size()},{"officialDDIESupplementalRows",extraRows},{"officialDDIEDerivedSequences",supplementalSequences.size()},{"officialDDIEDirectGroups",directOfficialGroups},{"officialDDIEPhysicalHints",physicalHints.size()},{"physicalStationGroups",physical.size()},{"sequenceWindows",windows},{"sequenceAlignmentWitnesses",sequenceProof.size()},{"sequenceNewLanes",sequenceAddedLanes},{"shippedBindingSha256",sha(binding)},{"candidateBindingSha256",sha(candidate)}};
  writeJson(output/"summary.json",summary);std::cout<<"TICKET_NATIVE_BATCH="<<summary.dump()<<'\n';
}
}

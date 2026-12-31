#include "atlas/toll_crossings.hpp"
#include "../src/portugal_surface_roads.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace atlas;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
template<class F>void rejects(F f){bool fail=false;try{f();}catch(const std::exception&){fail=true;}check(fail,"ambiguous evidence accepted");}
static void surfacePolicyTests() {
  using namespace portugal_local_policy;
  check(publicReferences("EN 120;ER 120")&&publicReferences("CM1166;EM 2-1"),"public references");
  for(auto ref:{"EN 1;","EN 1;A 1","EN 1;IP 1","EN 2/IC2","EN 2;ZA-921","EM 2--1","EN 0","IC 2"})
    check(!publicReferences(ref),"ambiguous local reference");
  check(publicReferences("IC 1;EN 5",true)&&!publicReferences("IC 1;A 2",true),"trunk identity");
  Edge road{2,500,100,3u<<24,0x60000000u,0};
  Road r;
  r.ref="EN 119";
  check(surfaceCandidate(road,r),"surface street");
  for(unsigned flag:{2u,4u,6u,8u,12u}) {
    r.flags=flag;
    check(!surfaceCandidate(road,r),"link or collection flag on a street");
    if(flag&12)check(!connectorPiece(road,r,true),"toll flag not cleared by a nearby gate");
  }
  road.attributes=2u<<24;r.flags=0;r.ref="IC 1;EN 5";
  check(trunkCandidate(road,r),"itinerary with national road");
  r.name="Ponte";check(!trunkCandidate(road,r),"bridge");
  r.name.clear();road.attributes=1u<<24;
  check(!trunkCandidate(road,r)&&!connectorPiece(road,r,true),"motorway with stale reference");
  r.ref.clear();r.flags=2;r.destination="Lisboa / A 2";
  check(!connectorPiece(road,r,false)&&connectorPiece(road,r,true),"signed approach requires a gate");
  r.destination.clear();check(!connectorPiece(road,r,true),"unsigned motorway ramp");
  road.attributes=4u<<24;r.destination="A25";
  check(!connectorPiece(road,r,false),"motorway-bound surface link");
  check(accessPattern(Evidence::surface,Evidence::entry,true)&&
        accessPattern(Evidence::exit,Evidence::surface,true),"exterior of ticket");
  check(!accessPattern(Evidence::entry,Evidence::surface,true)&&
        !accessPattern(Evidence::surface,Evidence::exit,true)&&
        !accessPattern(Evidence::surface,Evidence::entry,false)&&
        !accessPattern(Evidence::connector,Evidence::surface,true),"wrong side, incomplete or recursive");
  for(auto p:deviceExclusions)check(!outsideDevices(p,1.),"IMT veto");
  for(auto p:collectionCandidates)check(!outsideDevices(p,1.),"OSM veto");
  check(!clearApproach(collectionCandidates.front(),0.,45.,collectionCandidates.front()),
        "own plaza does not exempt a second crossing");
}

// Optional integration test against the pinned mainland and Android tables.
// No fixture identifiers or destination coordinates enter the classifier.
static void realAccessTests(const char *path,const std::string &assets) {
  using namespace portugal_local_policy;
  const auto read=[&](const std::string &name) {
    std::ifstream f(assets+"/"+name);
    if(!f)throw std::runtime_error("Missing native mainland fixture");
    return std::string(std::istreambuf_iterator<char>(f),{});
  };
  Graph graph(path);
  const auto matcher=TollCrossingMatcher::parse(read("toll-bindings/Portugal/mainland.csv"));
  matcher.validateGraph(graph);
  const auto fares=TollTariffs::parse(read("toll-fares/Portugal.csv"),"Portugal");
  const auto fixed=TollTariffs::parse(read("toll-charges/Portugal.csv"),"Portugal");
  auto trip=routeFromPosition(graph,{38.96554183959961,-8.475564002990723},
                              {38.36159896850586,-8.515812873840332},RouteOptions{},std::nullopt);
  check(trip.has_value(),"Santo Estevao to Alcacer exterior route");
  trip->tollCountry="Portugal";
  const double prices[]={5.90,10.35,13.30,14.75};
  for(int vehicle=1;vehicle<=4;++vehicle) {
    auto quote=*trip;
    quote.tollVehicleClass=vehicle;
    check(applyTollCharges(graph,quote,&fixed,&fares,matcher,graphIdentity)&&
          quote.tollCoverageVerified&&quote.tollPriceExact&&quote.tollRoads.size()==1&&
          quote.tollRoads[0].chargeId=="brisa-published:1312:0215"&&
          std::abs(quote.tollEuros-prices[vehicle-1])<.001,"four-class exterior proof");
  }
  auto strict=*trip;
  check(!applyTollCharges(graph,strict,&fixed,&fares,matcher,graphIdentity,false)&&
        strict.tollUnreviewedEdges>0,"strict policy remains independent");
  std::vector<TollEdgeTraversal> legs;
  for(const auto &leg:trip->legs)
    legs.push_back({leg.edge,leg.from,leg.to,0,graph.edge(leg.edge).distanceDm/10.,
                    leg.road.ref,(leg.road.flags&4)!=0});
  auto rejectsAccess=[&](uint32_t edge,bool flag) {
    auto seq=legs;
    auto it=std::find_if(seq.begin(),seq.end(),[&](const auto &leg){return leg.edge==edge;});
    check(it!=seq.end(),"missing reviewed approach");
    if(flag)it->tolled=true;
    else it->endMeters=0;
    auto proof=matcher.match(graphIdentity,"Portugal",seq,nullptr,&graph);
    check(proof&&!proof->complete&&!proof->unreviewedEdges.empty(),"invalid approach or clipped gate accepted");
  };
  rejectsAccess(5035114,false);
  rejectsAccess(5670047,false);
  rejectsAccess(550305,true);
  rejectsAccess(5670044,false);
}

int main(int argc,char **argv){try{
 surfacePolicyTests();
 if(argc==3)realAccessTests(argv[1],argv[2]);
 // Automatic local policy cannot turn a missing toll flag alone into proof.
 Edge local{2,559,100,6u<<24,0x20000000u,0};
 Road municipal;municipal.name="Residential street";
 check(portugal_local_policy::eligibleRoad(local,municipal,false),"named residential local candidate");
 check(!portugal_local_policy::eligibleRoad(local,municipal,true),"inside ticket network must remain unknown");
 for(unsigned flag:{1u,2u,4u,8u}){
   auto road=municipal;road.flags=flag;
   check(!portugal_local_policy::eligibleRoad(local,road,false),"link, toll and ambiguous flags excluded");
 }
 for(unsigned cls:{1u,2u,3u,4u,5u,7u,8u,9u}){
   auto edge=local;edge.attributes=cls<<24;
   check(!portugal_local_policy::eligibleRoad(edge,municipal,false),"nonresidential road not inferred free");
 }
 auto unnamed=municipal;unnamed.name.clear();
 check(!portugal_local_policy::eligibleRoad(local,unnamed,false),"unnamed road excluded");
 {
   auto back=local;back.target=1;back.geometry^=0x80000000u;
   check(portugal_local_policy::localStreetCandidate(local,unnamed,false),"two-way candidate");
   check(!portugal_local_policy::localStreetCandidate(local,unnamed,true),"open ticket");
   for(unsigned flag:{2u,4u,8u}){
     auto r=unnamed;r.flags=flag;
     check(!portugal_local_policy::localStreetCandidate(local,r,false),"unsafe street flags");
   }
   check(portugal_local_policy::reverseOf(local,back,1),"same arc reversed");
   check(!portugal_local_policy::reverseOf(local,back,3),"wrong reverse endpoint");
   back.geometry^=1;
   check(!portugal_local_policy::reverseOf(local,back,1),"parallel arc");
   back.geometry^=1;back.distanceDm++;
   check(!portugal_local_policy::reverseOf(local,back,1),"length mismatch");
   auto stub=local;stub.distanceDm=500;
   check(portugal_local_policy::shortStreet(stub,unnamed,false),"short stub candidate");
   check(!portugal_local_policy::shortStreet(stub,unnamed,true),"open ticket on stub");
   check(!portugal_local_policy::shortStreet(local,unnamed,false),"long stub");
   for(unsigned flag:{1u,2u,4u,8u}){
     auto r=unnamed;r.flags=flag;
     check(!portugal_local_policy::shortStreet(stub,r,false),"ramp or ambiguous stub");
   }
   for(unsigned cls:{1u,2u,3u,4u,7u,8u}){
     stub.attributes=cls<<24;
     check(!portugal_local_policy::shortStreet(stub,unnamed,false),"nonstreet stub");
   }
   check(!portugal_local_policy::clearOfCollections({39.,-8.},10.,100.),"reduced margin");
 }
 auto numbered=municipal;numbered.ref="A5";
 check(!portugal_local_policy::eligibleRoad(local,numbered,false),"numbered road excluded");
 auto destination=municipal;destination.destination="A5";
 check(!portugal_local_policy::eligibleRoad(local,destination,false),"destination connector excluded");
 {
   auto regional=local;regional.attributes=4u<<24;
   Road road;road.ref="EM 542-1";
   check(portugal_local_policy::eligiblePublicRoad(regional,road,false),"numbered municipal road");
   check(!portugal_local_policy::eligiblePublicRoad(regional,road,true),"open ticket on public road");
   for(const auto ref:{"EN ","EN 1;IP 1","A 1","EM 2-","IC 2","EN 1--3","CM 12345",""}) {
     road.ref=ref;
     check(!portugal_local_policy::eligiblePublicRoad(regional,road,false),"ambiguous road reference");
   }
   road.ref="";road.name="Rua das Flores";
   check(portugal_local_policy::eligiblePublicRoad(regional,road,false),"named civic street");
   road.destination="A 1";
   check(!portugal_local_policy::eligiblePublicRoad(regional,road,false),"signed access to motorway");
   road.destination.clear();
   road.ref="EN 125";
   for(unsigned flag:{2u,4u,6u,8u}) {
     road.flags=flag;
     check(!portugal_local_policy::eligiblePublicRoad(regional,road,false),"road risk flag");
   }
   road.flags=0;regional.attributes=1u<<24;
   check(!portugal_local_policy::eligiblePublicRoad(regional,road,false),"motorway with stale reference");
 }
 auto longEdge=local;longEdge.distanceDm=5001;
 check(!portugal_local_policy::eligibleRoad(longEdge,municipal,false),"long edge excluded");
 auto walking=local;walking.geometry=0x40000000u;
 check(!portugal_local_policy::eligibleRoad(walking,municipal,false),"non-driving edge excluded");
 check(portugal_local_policy::collectionCandidates.size()==735,"full retained collection census");
 check(!portugal_local_policy::clearOfCollections(portugal_local_policy::collectionCandidates.front(),55.9),
       "candidate booth blocks auto-classification irrespective of road flags");
 check(portugal_local_policy::clearOfCollections({38.72258758544922,-9.412660598754883},55.9),
       "independent candidate exclusion for residential fixture");
 TollGraphDigests graph;
 for(const auto &name:{"nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin"})graph[name]=std::string(64,'a');
 {
   std::string header="# country=Testland\n# reviewed=true\n";
   for(const auto &[file,hash]:graph)header+="# graph."+file+"="+hash+"\n";
   const std::string rows=
     "kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId\n"
     "coverage;1;;;;;\ncoverage;2;;;;;\ncoverage;3;;;;;\n"
     "crossing;1;10;20;5;10;entry:local:west\n"
     "crossing;3;30;40;0;10;exit:matrix:02\n"
     "network;1;10;20;5;10;local\n";
   const std::string alias="# throughStation.local:west=matrix:01\n";
   const std::string span="network;2;20;30;0;10;matrix\n";
   const std::vector<TollEdgeTraversal> path={{1,10,20,0,10,"",true},
     {2,20,30,0,10,"",true},{3,30,40,0,10,"",false}};
   auto through=[&](std::string prefix,std::string intervals){
     return TollCrossingMatcher::parse(header+prefix+rows+intervals).match(graph,"Testland",path);
   };
   auto ticket=through(alias,span);
   check(ticket&&ticket->ticketCoverageComplete&&ticket->chargeIds.front()=="entry:local:west"&&
      ticket->fareTicketIds==std::vector<std::string>{"entry:matrix:01","exit:matrix:02"},"directed through ticket");
   check(!through("",span)->ticketCoverageComplete,"no automatic network equivalence");
   check(!through(alias,"network;2;20;30;0.1;10;matrix\n")->ticketCoverageComplete,"uncovered decimetre");
   check(!through(alias,"network;2;20;30;0;3;third\nnetwork;2;20;30;3;10;matrix\n")->ticketCoverageComplete,"third network");
   check(!through(alias,"")->ticketCoverageComplete,"covered road without a network span");
   const std::string lane="# throughLane.1=local:west;matrix:03\n";
   auto laneProof=through(lane,span);
   check(laneProof->ticketCoverageComplete&&laneProof->fareTicketIds.front()=="entry:matrix:03",
         "use actual lane to disambiguate a local fare label");
   rejects([&]{through(lane+alias,span);});
   rejects([&]{through("# throughLane.2=local:west;matrix:03\n",span);});
   rejects([&]{through("# throughLane.1=local:other;matrix:03\n",span);});
   const std::string access="# entryFixedCharge.local.west=external:gate\n";
   const std::string included="# inclusiveEntry.1=local:west;matrix:03;4\n";
   const std::string prior="coverage;4;;;;;\ncrossing;4;5;10;3;10;external:gate\n"
                           "coverage;5;;;;;\ncrossing;5;5;10;3;10;external:gate\n";
   const auto matcher=TollCrossingMatcher::parse(header+access+included+rows+span+prior);
   auto approach=path;
   approach.insert(approach.begin(),{4,5,10,0,10,"",true});
   auto combined=matcher.match(graph,"Testland",approach);
   check(combined&&combined->complete&&combined->ticketCoverageComplete&&
         combined->accessCrossingsComplete&&combined->chargeIds.size()==3&&
         combined->billableEvents()==ticket->chargeIds&&
         combined->fareTicketIds.front()=="entry:matrix:03","fixed payment included exactly once");
   auto clipped=approach;
   clipped.front().beginMeters=4;
   auto missing=matcher.match(graph,"Testland",clipped);
   check(!missing->accessCrossingsComplete&&!missing->ticketCoverageComplete&&
         missing->includedAccess.empty(),"start beyond mandatory charge");
   auto parallel=approach;
   parallel.front().edge=5;
   check(!matcher.match(graph,"Testland",parallel)->ticketCoverageComplete,"different fixed lane");
   rejects([&]{TollCrossingMatcher::parse(header+included+rows+span+prior);});
   rejects([&]{TollCrossingMatcher::parse(header+access+included+lane+rows+span+prior);});
   TollCrossingSequence repeat;
   repeat.chargeIds={"fixed","entry","exit","fixed"};
   repeat.includedAccess.insert(0);
   check(repeat.billableEvents()==std::vector<std::string>{"entry","exit","fixed"},
         "a later repeat is still charged");
   // Same local station labels do not imply a return fare. The reviewed
   // turn must be present in order on this particular ticket.
   const std::string turnTable=header+alias+"# throughStation.local:east=matrix:02\n"
      "# returnDomain.0=local;west,east;2,6\n"
      "kind;edge;from;to;offsetMeters;edgeLengthMeters;chargeId\n"
      "coverage;1;;;;;\ncoverage;2;;;;;\ncoverage;3;;;;;\ncoverage;6;;;;;\ncoverage;7;;;;;\n"
      "crossing;1;10;20;5;10;entry:local:west\n"
      "crossing;3;30;40;0;10;exit:local:east\n"
      "network;1;10;20;5;10;local\nnetwork;2;20;25;0;10;local\n"
      "network;6;25;30;0;10;local\nnetwork;7;25;30;0;10;local\n";
   auto turnMatcher=TollCrossingMatcher::parse(turnTable);
   std::vector<TollEdgeTraversal> loop={path.front(),{2,20,25,0,10,"",true},
                                       {6,25,30,0,10,"",true},path.back()};
   const auto returned=turnMatcher.match(graph,"Testland",loop);
   check(returned&&returned->ticketCoverageComplete&&
         returned->fareTicketIds==ticket->fareTicketIds,"both return lanes mapped after turnaround");
   loop[2].edge=7;
   check(!turnMatcher.match(graph,"Testland",loop)->ticketCoverageComplete,
         "parallel ramp cannot prove the reviewed return");
   rejects([&]{TollCrossingMatcher::parse(turnTable+"# returnDomain.1=local;west;2,7\n");});
   rejects([&]{TollCrossingMatcher::parse(turnTable+"# returnDomain.1=local;north;6,2\n");});
   auto transit=rows+span+"network;3;30;40;0;4;local\n";
   transit.replace(transit.find("0;10;exit:matrix:02"),19,"4;10;exit:local:east");
   const std::string permission="# throughCorridor.1=local;matrix;2\n";
   check(!TollCrossingMatcher::parse(header+transit).match(graph,"Testland",path)->ticketCoverageComplete,
         "unreviewed transit rejected");
   check(TollCrossingMatcher::parse(header+permission+transit).match(graph,"Testland",path)->ticketCoverageComplete,
         "reviewed connector sequence accepted");
   rejects([&]{TollCrossingMatcher::parse(header+"# throughCorridor.1=local;matrix;2,2\n"+transit);});
   rejects([&]{through(alias+"# throughStation.local:east=matrix:01\n",span);});
   check(!TollCrossingMatcher::parse(header+alias+rows+span).match(graph,"Testland",
      {{1,10,20,6,10,"",true},path[1],path[2]})->ticketCoverageComplete,"start inside through ticket");
 }
 const std::vector<TollChargeBinding> bindings={{7,1,2,30,"gate:1",100},{7,1,2,70,"gate:2",100},{8,2,1,20,"gate:1",100}};
 TollCrossingMatcher matcher(graph,"Testland",{7,8},bindings,true);
 auto q=matcher.match(graph,"Testland",{{7,1,2,0,100,"T1",true}});
 check(q&&q->complete&&q->chargeIds==std::vector<std::string>({"gate:1","gate:2"}),"ordered physical crossings");
 q=matcher.match(graph,"Testland",{{7,1,2,31,100,"T1",true}});
 check(q&&q->chargeIds==std::vector<std::string>({"gate:2"}),"start after a gate cannot charge it again");
 q=matcher.match(graph,"Testland",{{7,1,2,0,30,"T1",true}});check(q&&q->chargeIds.empty(),"destination before gate");
 q=matcher.match(graph,"Testland",{{8,2,1,0,100,"T1",true}});check(q&&q->chargeIds==std::vector<std::string>({"gate:1"}),"directional binding");
 check(!matcher.match(graph,"Testland",{{7,2,1,0,100,"T1",true}}),"wrong direction rejected");
 check(!matcher.match(graph,"Otherland",{}),"cross-country proof rejected");
 auto changed=graph;changed["edges.bin"]=std::string(64,'b');check(!matcher.match(changed,"Testland",{}),"changed graph rejected");
 std::string reason;
 check(!matcher.match(changed,"Testland",{},&reason)&&reason=="graph_hash","diagnostics distinguish the actual graph identity failure");
 check(!matcher.match(graph,"Otherland",{},&reason)&&reason=="country","diagnostics distinguish country leakage");
 auto partial=matcher.match(graph,"Testland",{{9,1,2,0,100,"local approach",false},{8,2,1,0,100,"T1",true}},&reason);
 check(partial&&!partial->complete&&reason=="unreviewed_edge"&&partial->unreviewedEdges==std::vector<uint32_t>{9},"report exact blocking edges without certifying unknown free approaches");
 check(partial->chargeIds==std::vector<std::string>{"gate:1"},"diagnostics preserve physical crossings even when coverage is incomplete");
 const auto prices=TollTariffs::parse("# country=Testland\n# currency=EUR\n# year=2026\n# version=1\n# scheme=fixed-crossing\n# source=https://example.test/prices\ncharge;road;name;class1;class4\ngate:1;T1;First;1.00;0.00\ngate:2;T1;Second;2.00;0.00\n","Testland");
 check(!matcher.allowsAvoidance(7,1,0,100,false,&prices,1),"stale free graph flags cannot bypass proven collection");
 check(matcher.allowsAvoidance(7,1,71,100,true,&prices,1),"start after both gates retains a real free traversal");
 check(!matcher.allowsAvoidance(7,1,31,100,false,&prices,1),"passing only the first gate does not skip the second");
 check(matcher.allowsAvoidance(7,1,0,100,true,&prices,4),"independently published class zero is respected");
 check(!matcher.allowsAvoidance(7,1,0,100,false,&prices,99),"unsupported class is not inferred free");
 check(!matcher.allowsAvoidance(9,1,0,100,true,&prices,1),"unreviewed flagged road remains potentially chargeable");
 TollCrossingMatcher unreviewed(graph,"Testland",{7,8},bindings,false);check(!unreviewed.match(graph,"Testland",{}),"unreviewed mappings cannot quote");
 q=matcher.match(graph,"Testland",{{7,1,2,0,100,"T1",true},{8,2,1,0,100,"T1",true},{7,1,2,0,100,"T1",true},{9,2,1,0,100,"T1",true}});
 check(q&&!q->complete&&q->chargeIds.size()==5,"uncertified edge makes total incomplete, genuine repeats preserved");
 rejects([&]{TollCrossingMatcher m(graph,"Testland",{7,8},{{7,1,2,30,"one",100},{7,1,2,30,"two",100}},true);});
 rejects([&]{TollCrossingMatcher m({},"Testland",{7,8},bindings,true);});
 rejects([&]{TollCrossingMatcher m(graph,"Testland",{7,8},
   {{7,1,2,30,"entry:n:a",100},{7,1,2,70,"gate:2",100}},true,{},
   {{"entry:n:a","missing:facility"}});});
 const auto journeys=entryExitJourneys({"entry:network:one","exit:network:two","entry:network:one","exit:network:two"});
 check(journeys&&journeys->size()==2&&journeys->front().entry=="one"&&journeys->front().exit=="two","explicit repeated ticket journeys are preserved");
 const std::vector<std::vector<std::string>> incomplete={ {},{"entry:n:a"},{"exit:n:b"},
   {"entry:n:a","entry:n:b","exit:n:c"},{"entry:n:a","exit:other:b"},
   {"gate:one"},{"entry:n:a","exit:n:b","entry:n:c"},{"entry:n:a:extra","exit:n:b"}};
 for(const auto &events:incomplete)check(!entryExitJourneys(events),"incomplete, mixed or ambiguous ticket events cannot quote");
 std::cout<<"Directed toll-crossing evidence tests passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

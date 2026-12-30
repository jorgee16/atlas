#include "atlas/core.hpp"
#include "atlas/toll_crossings.hpp"
#include "ticket_corridor.hpp"
#include <fstream>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
std::string read(const char*path){std::ifstream f(path);if(!f)throw std::runtime_error("Missing proof input");std::ostringstream s;s<<f.rdbuf();return s.str();}
std::vector<std::string> fields(const std::string &line){std::vector<std::string> c;std::istringstream in(line);std::string s;while(std::getline(in,s,';'))c.push_back(s);return c;}
int main(int argc,char**argv){try{
 if(argc<9||argc>11)throw std::runtime_error("graph country road-prices fixed-prices bindings actual-digests cases ticket-prices [--strict-local] [--sample|--ticket-probe|--corridor-probe|--lane-probe] required");
 bool classifyLocal=true,sample=false,probe=false,laneProbe=false,corridorProbe=false;
 for(int i=9;i<argc;++i) {
   const std::string flag=argv[i];
   if(flag=="--strict-local")classifyLocal=false;
   else if(flag=="--sample")sample=true;
   else if(flag=="--lane-probe")laneProbe=true;
   else if(flag=="--corridor-probe")corridorProbe=true;
   else if(flag=="--ticket-probe")probe=true;
   else throw std::runtime_error("Unknown audit flag");
 }
 atlas::Graph graph(argv[1]);auto road=atlas::TollTariffs::parse(read(argv[3]),argv[2]);auto fixed=atlas::TollTariffs::parse(read(argv[4]),argv[2]);
 auto fares=atlas::TollTariffs::parse(read(argv[8]),argv[2]);
 auto matcher=atlas::TollCrossingMatcher::parse(read(argv[5]));matcher.validateGraph(graph);
 atlas::TollGraphDigests actual;std::istringstream hashes(read(argv[6]));std::string line;
 while(std::getline(hashes,line)){auto c=fields(line);if(c.size()!=2)throw std::runtime_error("Bad actual digest row");actual[c[0]]=c[1];}
 std::optional<atlas::audit::TicketCorridor> corridors;
 if(corridorProbe)corridors.emplace(graph,read(argv[5]));
 std::istringstream cases(read(argv[7]));std::getline(cases,line);bool comma=false;std::cout<<'[';
 while(std::getline(cases,line)){
   // Exercise the same half-open interval used by JNI, independently of
   // which parallel lane the router selected for a longer trip.
   if(laneProbe){
     const auto c=fields(line);
     if(c.size()!=5)throw std::runtime_error("Invalid lane probe");
     const auto id=std::stoul(c[0]),from=std::stoul(c[1]),to=std::stoul(c[2]);
     const double at=std::stod(c[3]);
     if(from>=graph.nodeCount()||to>=graph.nodeCount()||
        id<graph.offset(from)||id>=graph.offset(from+1))
       throw std::runtime_error("Wrong lane origin");
     const auto edge=graph.edge(id);
     const double length=edge.distanceDm/10.;
     if(edge.target!=to||!edge.allows(atlas::Profile::drive)||!(at>=0 && at<length))
       throw std::runtime_error("Wrong lane direction or offset");
     const auto check=[&](double start,double end,bool crosses){
       if(start>=end)return;
       atlas::TollEdgeTraversal leg{uint32_t(id),uint32_t(from),uint32_t(to),start,end,"",false};
       const auto result=matcher.match(actual,argv[2],{leg});
       std::vector<std::string> expected;
       if(crosses)expected.push_back(c[4]);
       if(!result||!result->complete||result->chargeIds!=expected)
         throw std::runtime_error("Unexpected station event on edge "+c[0]);
     };
     check(0,length,true);
     check(0,at,false);
     check(at,length,true);
     check(std::nextafter(at,length),length,false);
     if(comma)std::cout<<',';
     comma=true;
     std::cout<<id;
     continue;
   }
   // The default route and the independent single-ticket search are reported separately.
   if(probe||corridorProbe){
     auto c=fields(line);
     if(c.size()!=3&&!(corridorProbe&&c.size()==4))throw std::runtime_error("Invalid ticket probe");
     std::optional<atlas::Route> trip;
     if(corridorProbe)trip=corridors->trace(c[1],c[2],c.size()==4?c[3]:"");
     else {
       auto start=std::stoul(c[1]),goal=std::stoul(c[2]);
       if(start>=graph.nodeCount()||goal>=graph.nodeCount())throw std::runtime_error("Invalid graph node");
       trip=atlas::route(graph,start,goal);
     }
     if(comma)std::cout<<',';
     comma=true;
     std::cout<<"{\"id\":"<<atlas::jsonString(c[0]);
     if(!trip){std::cout<<",\"unroutable\":true}";continue;}
     std::vector<atlas::TollEdgeTraversal> legs;
     for(const auto &leg:trip->legs){
       auto length=graph.edge(leg.edge).distanceDm/10.;
       legs.push_back({leg.edge,leg.from,leg.to,std::clamp(length-leg.distance,0.,length),
                       length,leg.road.ref,(leg.road.flags&4)!=0});
     }
     auto proof=matcher.match(actual,argv[2],legs,nullptr,&graph);
     if(!proof)throw std::runtime_error("Invalid directed graph proof");
     // Use the production pricing path. A connected pair alone is not a quote.
     std::cout<<",\"classCents\":[";
     for(int vehicle=1;vehicle<=4;++vehicle){
       if(vehicle>1)std::cout<<',';
       auto priced=*trip;
       priced.tollCountry=argv[2];
       priced.tollVehicleClass=vehicle;
       if(atlas::applyTollCharges(graph,priced,&fixed,&fares,matcher,actual)&&
          priced.tollPriceComplete&&priced.tollPriceExact&&priced.tollFractionDigits==2)
         std::cout<<std::llround(priced.tollEuros*100);
       else std::cout<<"null";
     }
     std::cout<<']';
     std::cout<<",\"events\":[";
     for(size_t i=0;i<proof->chargeIds.size();++i){
       if(i)std::cout<<',';
       std::cout<<atlas::jsonString(proof->chargeIds[i]);
     }
     std::cout<<"],\"gaps\":[";
     std::size_t missing=0;
     for(const auto &leg:legs){
       if(missing==proof->unreviewedEdges.size()||leg.edge!=proof->unreviewedEdges[missing])continue;
       if(missing++)std::cout<<',';
       std::cout<<'['<<leg.edge<<','<<atlas::jsonString(leg.road)<<']';
     }
     if(missing!=proof->unreviewedEdges.size())throw std::runtime_error("Gap outside route");
     std::cout<<"],\"gapEvidence\":[";
     for(size_t i=0;i<proof->unreviewedEdges.size();++i){
       auto edge=proof->unreviewedEdges[i];
       auto v=graph.edge(edge);
       if(i)std::cout<<',';
       std::cout<<"{\"edge\":"<<edge<<",\"to\":"<<v.target
                <<",\"lengthDm\":"<<v.distanceDm<<",\"roadClass\":"<<((v.attributes>>24)&0x7fU)
                <<",\"flags\":"<<unsigned(graph.roadFlags(v.road))<<'}';
     }
     std::cout<<"],\"edges\":[";
     for(size_t i=0;i<legs.size();++i){
       if(i)std::cout<<',';
       std::cout<<'['<<legs[i].edge<<','<<graph.edge(legs[i].edge).distanceDm<<']';
     }
     std::cout<<"],\"accessComplete\":"<<(proof->accessCrossingsComplete?"true":"false")<<'}';
     continue;
   }
   auto c=fields(line);if(c.size()!=8)throw std::runtime_error("Bad real-route proof case");
   atlas::RouteOptions op;op.tariffs=&road;op.tariffCountry=argv[2];op.vehicleClass=std::stoi(c[5]);
   auto route=atlas::routeFromPosition(graph,{std::stod(c[1]),std::stod(c[2])},{std::stod(c[3]),std::stod(c[4])},op,std::nullopt);
   if(!route) {
     if(!sample)throw std::runtime_error("No real route for proof case "+c[0]);
     if(comma)std::cout<<',';
     comma=true;
     std::cout<<"{\"id\":"<<atlas::jsonString(c[0])<<",\"unroutable\":true}";
     continue;
   }
   atlas::calibrateDriveEta(*route,graph);const auto before=atlas::routeJson(*route);
   const bool applied=atlas::applyTollCharges(graph,*route,&fixed,&fares,matcher,actual,classifyLocal);
   if(comma)std::cout<<',';
   comma=true;
   std::cout<<"{\"id\":"<<atlas::jsonString(c[0])<<",\"expectedPricing\":"<<atlas::jsonString(c[6])<<",\"expectedAmount\":"<<c[7]
     <<",\"applied\":"<<(applied?"true":"false")<<",\"before\":"<<before<<",\"after\":"<<atlas::routeJson(*route)<<'}';
 }
 std::cout<<"]\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

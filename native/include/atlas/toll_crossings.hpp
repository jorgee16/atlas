#pragma once
#include "atlas/core.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace atlas {
// Price-free, directed, graph-bound evidence. Geometry and tariffs have separate lifetimes.
class Graph;
struct Route;
class TollTariffs;
using TollGraphDigests=std::map<std::string,std::string>;
struct TollChargeBinding {
  uint32_t edge=0,from=0,to=0;
  double offsetMeters=0;
  std::string chargeId;
  double edgeLengthMeters=0;
};
struct TollEdgeTraversal {
  uint32_t edge=0,from=0,to=0;
  double beginMeters=0,endMeters=0;
  std::string road;
  bool tolled=false;
};
struct TollNetworkBinding {
  uint32_t edge=0,from=0,to=0;
  double beginMeters=0,endMeters=0;
  std::string network;
};
struct TollCrossingSequence {
  std::vector<std::string> chargeIds;
  // Physical IDs remain intact for access checks. Only the fare lookup may
  // use a published station alias after a continuous network transition.
  std::vector<std::string> fareTicketIds;
  // Indices into chargeIds, never an exemption for all occurrences of an ID.
  std::unordered_set<std::size_t> includedAccess;
  std::vector<std::string> billableEvents() const;
  std::vector<uint32_t> unreviewedEdges;
  std::vector<uint32_t> automaticLocalEdges;
  std::unordered_set<std::string> networks, transitNetworks;
  bool complete=false;
  bool ticketCoverageComplete=true;
  bool accessCrossingsComplete=true;
};
/** Only reviewed, complete mappings can certify crossings. The caller supplies
 * SHA-256 values computed from the loaded graph, not a region name/version.
 * This component does not infer a plaza from a road name, distance or GPS. */
class TollCrossingMatcher {
public:
  TollCrossingMatcher(TollGraphDigests boundGraph,std::string country,
      std::unordered_set<uint32_t> coveredEdges,std::vector<TollChargeBinding> bindings,
      bool reviewed,std::vector<TollNetworkBinding> networks = {},
      std::unordered_map<std::string,std::string> accessRequirements = {});
  static TollCrossingMatcher parse(std::string_view csv);
  void validateGraph(const Graph &graph) const;
  std::optional<TollCrossingSequence> match(const TollGraphDigests &loadedGraph,
      const std::string &country,const std::vector<TollEdgeTraversal> &traversals,
      std::string *reason=nullptr,const Graph *localGraph=nullptr) const;
  bool allowsAvoidance(uint32_t edge,uint32_t from,double begin,double end,
      bool graphToll,const TollTariffs *fixed,int vehicleClass) const;
private:
  TollGraphDigests graph_;
  std::string country_;
  std::unordered_set<uint32_t> coveredEdges_;
  std::unordered_map<uint32_t,std::vector<TollChargeBinding>> bindings_;
  std::unordered_map<uint32_t,std::vector<TollNetworkBinding>> networks_;
  std::unordered_map<std::string,std::string> accessRequirements_;
  std::unordered_map<std::string,std::string> throughStations_;
  std::unordered_map<uint32_t,std::string> throughLanes_;
  struct InclusiveEntry { uint32_t fixedEdge; std::string published; };
  std::unordered_map<uint32_t,InclusiveEntry> inclusiveEntries_;
  struct ReturnDomain {
    std::unordered_set<std::string> stations;
    std::vector<uint32_t> turnaround;
  };
  std::vector<ReturnDomain> returnDomains_;
  struct ThroughCorridor {
    std::string outer, inner;
    std::vector<uint32_t> edges;
  };
  std::vector<ThroughCorridor> throughCorridors_;
  bool reviewed_=false;
};
bool applyFixedTollCharges(const Graph &graph,Route &route,const TollTariffs &prices,
    const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph);
// Events are entry:<network>:<station> / exit:<network>:<station>.
// No price is inferred for a route that starts or ends inside a ticket system.
std::optional<std::vector<TollJourney>> entryExitJourneys(const std::vector<std::string> &events);
bool applyEntryExitTollCharges(const Graph &graph,Route &route,const TollTariffs &prices,
    const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph);
// Invalidates financial state only; route points, legs and guidance are retained.
void invalidateTollQuote(Route &route,const std::string &reason,bool dropGraphEvidence=false);
bool applyTollCharges(const Graph &graph,Route &route,const TollTariffs *fixed,
    const TollTariffs *fares,const TollCrossingMatcher &matcher,const TollGraphDigests &actualGraph,bool classifyLocal=true);
} // namespace atlas

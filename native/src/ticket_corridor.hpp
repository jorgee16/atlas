#pragma once
#include "atlas/core.hpp"
#include <algorithm>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace atlas::audit {
// Host-only counterfactual: is there a legal, uninterrupted ticket between
// these two sets of physical lanes? Never substitute this path for navigation.
// Only graph connectivity, driving time and reviewed spans drive the search.
// The caller independently replays the result through the actual matcher.
class TicketCorridor {
  const Graph &graph;
  using Id = uint32_t;
  struct Step { uint64_t cost; Id previous; };
  std::unordered_map<Id, Id> from;
  std::unordered_set<Id> spans, entries, exits, gates;
  std::unordered_map<Id, Step> best;
  std::string source;

  static std::vector<Id> lanes(const std::string &text) {
    std::istringstream input(text);
    std::string token;
    std::vector<Id> list;
    while (std::getline(input, token, ',')) {
      if (token.empty() || token.find_first_not_of("0123456789") != std::string::npos ||
          std::stoull(token) > UINT32_MAX)
        throw std::invalid_argument("Invalid corridor lane");
      list.push_back(Id(std::stoul(token)));
    }
    if (list.empty()) throw std::invalid_argument("Missing corridor lanes");
    return list;
  }

  void search(const std::string &first) {
    best.clear();
    using Item = std::pair<uint64_t, Id>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
    for (auto id : lanes(first)) {
      if (!entries.count(id)) throw std::invalid_argument("Expected entry lane");
      auto e = graph.edge(id);
      if (!e.allows(Profile::drive)) continue;
      best[id] = {e.durationCs, id};
      queue.emplace(e.durationCs, id);
    }
    // Incoming edge is part of the state so turn restrictions remain in force.
    while (!queue.empty()) {
      auto [cost, id] = queue.top();
      queue.pop();
      if (cost != best.at(id).cost || exits.count(id)) continue;
      auto in = graph.edge(id);
      auto node = in.target;
      for (Id j = graph.offset(node); j < graph.offset(node + 1); ++j) {
        if (gates.count(j) ? !exits.count(j) : !spans.count(j)) continue;
        auto out = graph.edge(j);
        if (!out.allows(Profile::drive) || out.target == from.at(id) ||
            !graph.turnAllowed(node, in.road, out.road, from.at(id), out.target))
          continue;
        const auto next = cost + out.durationCs;
        if (best.count(j) && best.at(j).cost <= next) continue;
        best[j] = {next, id};
        queue.emplace(next, j);
      }
    }
    source = first;
  }

public:
  TicketCorridor(const Graph &g, const std::string &csv) : graph(g) {
    std::istringstream stream(csv);
    std::string line;
    while (std::getline(stream, line)) {
      std::istringstream row(line);
      std::string kind, edge, start, end, lo, hi, event;
      std::getline(row, kind, ';');
      if (kind != "network" && kind != "crossing") continue;
      if (!std::getline(row, edge, ';') || !std::getline(row, start, ';') ||
          !std::getline(row, end, ';') || !std::getline(row, lo, ';') ||
          !std::getline(row, hi, ';') || !std::getline(row, event))
        throw std::invalid_argument("Malformed binding");
      Id id = std::stoul(edge), u = std::stoul(start);
      if (u >= graph.nodeCount() || id < graph.offset(u) || id >= graph.offset(u+1)
          || graph.edge(id).target != std::stoul(end))
        throw std::invalid_argument("Binding does not follow graph");
      from[id] = u;
      if (kind == "network") spans.insert(id);
      else {
        gates.insert(id);
        if (event.rfind("entry:", 0) == 0) entries.insert(id);
        if (event.rfind("exit:", 0) == 0) exits.insert(id);
      }
    }
  }

  std::optional<Route> trace(const std::string &first, const std::string &last, const std::string &access) {
    if (source != first) search(first);
    std::optional<Id> end;
    for (auto id : lanes(last)) {
      if (!exits.count(id)) throw std::invalid_argument("Expected exit lane");
      if (best.count(id) && (!end || best.at(id).cost < best.at(*end).cost)) end = id;
    }
    if (!end) return {};
    Route trip;
    for (Id i = *end;; i = best.at(i).previous) {
      trip.edges.push_back(i);
      if (best.at(i).previous == i) break;
    }
    std::reverse(trip.edges.begin(), trip.edges.end());
    // If the tariff includes a mandatory external crossing, route normally
    // from that gate to the ticket entrance. Check the join as well.
    if (!access.empty()) {
      const auto starts = lanes(access);
      if (starts.size() != 1 || !gates.count(starts.front()))
        throw std::invalid_argument("Invalid fixed access");
      RouteOptions options;
      options.initialEdge = starts.front();
      const auto prefix = route(graph, from.at(starts.front()), from.at(trip.edges.front()), options);
      if (!prefix || prefix->legs.empty() || prefix->legs.front().edge != starts.front()) return {};
      const auto &lastLeg = prefix->legs.back();
      const auto lastEdge = graph.edge(lastLeg.edge), entry = graph.edge(trip.edges.front());
      if (lastLeg.from == entry.target || lastLeg.to != from.at(trip.edges.front()) ||
          !graph.turnAllowed(lastLeg.to, lastEdge.road, entry.road, lastLeg.from, entry.target))
        return {};
      for (const auto &leg : prefix->legs) from.emplace(leg.edge, leg.from);
      trip.edges.insert(trip.edges.begin(), prefix->edges.begin(), prefix->edges.end());
    }
    std::unordered_set<Id> visited{from.at(trip.edges.front())};
    for (auto id : trip.edges) {
      auto e = graph.edge(id);
      if (!visited.insert(e.target).second) return {};
      const auto length = e.distanceDm / 10.;
      auto road = graph.road(e.road, (e.geometry & 0x80000000u) != 0);
      trip.legs.push_back({id, from.at(id), e.target, 0, 0, length,
                           e.durationCs / 100., trip.meters, road});
      trip.meters += length;
      if (road.flags & 4) trip.tolledMeters += length;
    }
    return trip;
  }
};
} // namespace atlas::audit

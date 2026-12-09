"""Topology of a toll network after cutting its physical collection boundaries.

All drivable edges participate, including service roads and reverse lanes.
Ignoring turn restrictions is deliberately conservative: a possible bypass
merges components and prevents certification rather than hiding a leak.
This module proposes coverage; it never prices an unidentified boundary.
"""
from array import array
from collections import defaultdict


class Components:
    def __init__(self, count):
        self.parent = array("i", [-1]) * count

    def root(self, a):
        while self.parent[a] >= 0:
            b = self.parent[a]
            if self.parent[b] >= 0:
                self.parent[a] = self.parent[b]
            a = b
        return a

    def union(self, a, b):
        a, b = self.root(a), self.root(b)
        if a == b:
            return
        if self.parent[a] > self.parent[b]:
            a, b = b, a
        self.parent[a] += self.parent[b]
        self.parent[b] = a


OUTSIDE = "outside"


def classify(node_count, edges, boundaries, unknown, anchors=()):
    """edges() yields (edge, from, to); boundaries map edge -> ordered event IDs.

    Known entry/exit crossings impose state on either side of the directed
    cut. Unidentified cuts taint both adjacent components. A paid component
    is eligible only with consistent anchors, entry and exit, and no unknown
    boundary. We never infer that OUTSIDE is free of other charging schemes.
    """
    cuts = set(boundaries) | set(unknown)
    dsu = Components(node_count)
    ends = {}
    for edge, a, b in edges():
        if edge in cuts:
            ends[edge] = (a, b)
        else:
            dsu.union(a, b)
    if set(boundaries) - ends.keys():
        raise ValueError("Reviewed crossing absent from drivable graph")
    labels, ins, outs = defaultdict(set), defaultdict(set), defaultdict(set)
    tainted = defaultdict(set)
    def mark(node, state):
        labels[dsu.root(node)].add(state)
    for node, state in anchors:
        mark(node, state)
    for edge, events in boundaries.items():
        a, b = ends[edge]
        # Fixed charges are also cuts; their relationship with a closed
        # ticket network is not assumed. Mixed/multiple events stay explicit.
        ticket = []
        for event in events:
            parts = event.split(":")
            if len(parts) == 3 and parts[0] in ("entry", "exit"):
                ticket.append(parts)
        if len(ticket) != 1 or len(events) != 1:
            tainted[dsu.root(a)].add(edge)
            tainted[dsu.root(b)].add(edge)
            continue
        role, network, _ = ticket[0]
        if role == "entry":
            mark(a, OUTSIDE); mark(b, network)
            ins[dsu.root(b)].add(edge)
        else:
            mark(a, network); mark(b, OUTSIDE)
            outs[dsu.root(a)].add(edge)
    for edge in unknown:
        if edge in ends:
            for n in ends[edge]:
                tainted[dsu.root(n)].add(edge)
    closed = {root: next(iter(states)) for root, states in labels.items()
              if len(states) == 1 and OUTSIDE not in states
              and ins[root] and outs[root] and not tainted[root]}
    return dsu, labels, closed, tainted, ends


def proposed_role(dsu, labels, a, b, network):
    """Only a role hypothesis; a station's monetary identity is independent."""
    left, right = labels.get(dsu.root(a), set()), labels.get(dsu.root(b), set())
    if left == {OUTSIDE} and right == {network}:
        return "entry"
    if left == {network} and right == {OUTSIDE}:
        return "exit"
    return None

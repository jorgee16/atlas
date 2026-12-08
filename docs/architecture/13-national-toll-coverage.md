# National toll coverage, not route-specific whitelists

The graph-bound residential policy and national identity audit are independent
of tariffs, navigation geometry and the exact fixed/entry-exit matcher. The
policy only runs on the seven pinned Portugal mainland graph hashes; it fails
closed on a changed graph, unreviewed high-risk roads, missing collection or
network evidence. Residential/living-street classification is a deliberately
limited operational policy, not proof that OSM is infallible.

An uncovered edge can be automatically classified as a local non-collection
edge only if the graph records a named residential/living-street class, no
reference, destination, roundabout/link/toll/electronic flag, drive permission,
length at most 500 m, no open ticket network, clearance from all 735 retained
OSM collection candidates, and no nearby potentially charged major road or
ramp. The lazy spatial exclusion covers full major-road polylines, not just
nodes. Explicit reviewed mappings have priority. Do not treat other road
classes, unknown toll flags, proximity to a tariff or a missing candidate as
proof of a charge or exemption.

Sources: retained, graph-bound OSM source census (2026-10-26 snapshot) and
the Portuguese toll tariff/concession scope:
- https://www.imt-ip.pt/rodoviario/infraestruturas-rodoviarias/rede-rodoviaria/taxas-de-portagem/
- https://www.imt-ip.pt/rodoviario/infraestruturas-rodoviarias/rede-rodoviaria/inspecoes-e-vistorias/
- https://servicos.infraestruturasdeportugal.pt/pt-pt/portagens-ips
- https://diariodarepublica.pt/dr/detalhe/decreto-lei/38-2025-912256340

The census includes inactive, duplicate-direction and unresolved collection
candidates; it does not enumerate legally active facilities with certainty.
A newly published graph/source requires a regenerated, reviewed policy.
Madeira/Azores are not silently included in this mainland rule.

National acceptance is separate from local coverage. The audit enumerates
every reviewed OSM node, unmapped candidate, published fixed charge and
directed station identity, plus pairs with both endpoints mapped. Name
matches are proposals only. The existing independent fare fixtures must
remain green; seeded geographic real-graph samples compare the strict and
automatic policy, validate published breakdown amounts, measure remaining
blockers, and require identical geometry/ETA. The sample is not an
independent national journey quote oracle or a national coverage percentage.

For closing issue #2, every active charging facility and entry/exit boundary
needs an independently reviewed directed binding or documented exclusion
(inactive, duplicate, legally exempt, etc.). Unreviewed paid corridors and
bridges must remain incomplete. The identity queue is an explicit worklist,
not a claim that all 735 candidates require payment or that tariff name
matching establishes a physical crossing. Do not close the issue merely on
passing the existing matrix or the randomized sample.

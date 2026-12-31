# National toll coverage and mainland road evidence

The C++ classifier checks all seven pinned mainland graph hashes. Explicit
reviewed bindings take priority. For a gap outside an open toll ticket, the
classifier checks direction, road class, access, references, topology and
clearance along the road geometry. It rejects unreviewed toll and electronic
collection flags. A change to the graph disables the automatic policy.

For ordinary streets, the evidence can include reverse geometry, adjoining
identified streets and a closed roundabout. Referenced trunks require a
matching continuation or reverse geometry. An identified two-way road
beside a motorway must remain separate from its junctions and clear of
flagged roads and collection points. The risk index covers full polylines
and accounts for incoming and outgoing motorway connections.

A short connector needs two independent surface anchors and a continuous
legal path of up to 750 m. A signed ramp directly adjoining an observed
entry or exit can instead use the exterior of a complete ticket and a
surface anchor, up to 1,200 m. The reviewed gate offset must lie within
10 m of an OSM collection candidate. Both rules require complete traversals,
at most 32 intervening edges, no loops and no chained inferences. Unresolved
gaps keep the total unconfirmed.

The exclusion checks use 735 retained OSM points and 179 distinct device
coordinates from the 1,229-row IMT DDIE inventory. These include historical
devices. They can block an inference and cannot establish a tariff. To
reproduce the supplemental header from the topology artifact of GitHub
Actions run 50139510863, use the following command.

```sh
python3 tools/generate-pt-device-exclusions.py station-recovery/official-ddie-inventory.json | cmp - native/src/portugal_device_exclusions.hpp
```

On mainland v10 with the Android tables, seeds 20261208 and 20261228
produced 72 verified free and 7 exact paid trips out of 240, up from
16 and 6 respectively in validation run 69. A further 120 trips from
seed 20261231 went from 8 to 23 verified free, with no exact paid trips
in either version. All previously confirmed totals were preserved.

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

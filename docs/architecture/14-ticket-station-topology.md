# Entry/exit association: one station registry, directed graph cuts

The existing C++ entry/exit fare lookup and monetary tables are unchanged.
The new batch tools move the association problem to geographic preparation.

1. Enumerate every station identity from the published fare matrix, not a
   hand-picked list of routes. Parse the retained IMT Brisa DDIE document and
   the public Brisal DDIE document, preserving device IDs, codes, roles,
   group coordinates, missing coordinates and source hashes. The coordinate
   projection is a hypothesis calibrated on previously mapped stations, not
   an asserted coordinate system or exact lane position. Other operators'
   missing coordinates remain explicitly unlocated.
2. Capture original directed OSM ways that contain physical collection nodes.
   Match the actual distributed graph using the existing continuous geometry
   witness and half-open offset rule. A closest-road guess is not accepted.
3. Cut the complete driving graph at all known collection boundaries and
   unresolved candidate edges. Entry and exit events constrain components
   on their two sides. A bypass into the exterior produces conflicting
   labels. An unidentified boundary taints the adjacent components.
   Interior edges of a consistently labelled, closed component with both
   reviewed entry and exit can be proposed in bulk.
4. Produce a station-level candidate worklist (including ambiguous official
   group coordinates), a candidate binding CSV and topology proof. Validate
   the entire existing fare matrix against that candidate in an isolated CI
   workspace. No unreviewed station identity becomes a production event.

This is an offline association compiler, not a change to navigation or
runtime tariff logic. It does not declare every exterior component free,
infer a station from distance alone, or manufacture a fare for a missing
entry/exit. Current OSM changes, non-directed source roads, historic missing
GPS, shared settlement boundaries, unknown cuts and conflicting components
remain review items. The candidate must be reviewed and reproduced before
promotion; the existing production asset is not rewritten by this tool.

The first focused run should report how many station identities have official
device groups, physical graph candidates and role hypotheses, how many
closed paid components are found, and how many new interior edges can be
proposed. The worklist is the next review input, not a national coverage
claim. The issue stays open until active boundary identities and exclusions
are resolved and the new confirmed fares are independently tested.

## Native preprocessing

The host-only `atlas_ticket_topology` executable runs the national directed geometry scan and union-find component analysis in optimized C++17, reusing the existing mmap Graph reader. Python remains the PDF/PBF importer, evidence serializer and small station-identity review orchestrator. Explicit candidate input/output files preserve reproducibility. The Python topology routine remains a test oracle for small fixtures, not a production graph scan. No Android runtime or shipped binding changes. Run the focused workflow to validate the native implementation and record its actual execution time.

## Station-first association

Global closure is no longer a prerequisite to identify station roles. The C++ local search uses one reverse adjacency index and follows directed approaches in both directions, stopping at other collection edges and the first public carriageway. Only an unambiguous transition between an ordinary road and a paid motorway yields a ramp entry/exit role. Mainline plazas remain separate review cases. Official code, road, role and group coordinates are then compared with the OSM station name; collisions and unnamed points remain explicit candidates. The stronger named matches produce experimental directed event and partial network rows, while the shipped mapping remains untouched. Topology closes the network only after this stage. A unique physical geometry witness cuts its own edge rather than arbitrary neighboring lanes; unmatched candidates retain the conservative proximity exclusion. Existing reviewed roles are calibration controls; any contradiction blocks the batch. The full existing fare matrix is still mandatory on the candidate output. Candidate status is not independent proof of a new tariff.

## Pinned native station-group compiler

The host-only C++ batch now reads the retained original OSM ways, official
DDIE tables extracted by native Poppler, published tariff catalog, existing
crossings, and seven exact graph files. It verifies source and graph SHA-256
digests, reproduces the 739/712/371/25 pinned census, geometry, role and control
counts, then resolves station identities without running the old Python
association compiler.

A unique official code in the appropriate corridor and direction is still
only a hypothesis. Exact collection names or exact exit-destination/ref
tokens provide additional identity evidence. Neighboring opposite-role
lanes of the same official code and motorway can share that evidence only
within 150 m, with compatible exterior references; a named contradictory
lane cannot inherit the identity. No chained spatial cluster and no
nearest-station rule. Directed motorway distances between adjacent official
chainage groups are exported separately in both directions as corroboration,
not as independent authorization of a price. The fixed-facility queue
retains missing stable internal IDs and exact-name/corridor hints; fixed
charges still require distinct operator and lane-direction evidence.

The candidate CSV is an isolated CI output. Neither the shipped binding nor
the published prices are modified. The existing matrix is still run against
the candidate. The workflow reuses the successful run 48382750876 artifact
16326975760 (archive SHA-256 80cdcb8e2586dd1c165adfe7fb6fd5b448938eedc9a248fb8facae6880300c6e),
with member hashes checked by the compiler. This eliminates repeated
Geofabrik and IMT requests during iteration; the original capture must be
archived durably before artifact expiry. A fresh PBF capture is still the
old intake path, not part of this pinned native compiler. Python remains
in the existing graph-fetch and independent test harness only for this CI.

## Corridor sequence alignment

The 2026 IMT published section lengths are retained in
`portugal-ticket-corridor-sequences.json`, with explicit station-code
crosswalk hypotheses. Fourteen separate ordered sections are processed.
The compiler now clusters all uniquely located directed lanes, including
those without official projected coordinates. Clustering is complete-link,
with independent entrance and exit roles and compatible exterior refs.
Historical coordinate collisions, contradictory named facilities, already
known fixed facilities and multiple possible clusters remain ambiguous.

For each corridor, pairs of uniquely identified anchors bracket candidate
stations. Dijkstra on directed motorway carriageways measures distances
from both anchors in both directions. Dynamic programming aligns physical
and official sequences with explicit unmatched penalties; it disallows
incompatible identities and reversed order. Each proposed match must
survive an alternative alignment with that pair forbidden, with a cost
margin of at least one. Uncertain crosswalk sections (A1 north endpoint
and A8 north) remain diagnostic-only. The algorithm does not infer a
fixed-charge plaza or terminal-mainline role. The new proposals remain
experimental and use the same lane and existing-binding safety gates.
No production rows or prices are changed. This does not imply the
published distances are exact collection offsets or that all concessions
are now documented. Source: IMT 2026 toll tables.

## All IMT concession equipment lists

The manifest lists all sixteen links on the IMT DDIE index. Brisa and Brisal reuse pinned validated copies; other PDFs are acquired independently, retained with SHA-256, extracted by native Poppler and cached. Every source reports availability, row counts, raw versus structured rows and observed count changes. Unavailable or unrecognized documents are not treated as empty concessions.

C++ adapters preserve Ascendi Norte/Grande Lisboa named station IDs and chainage, AEDL station codes/decimal coordinates and direction strings, anonymous Oeste chainage/items, and historical directional devices. Duplicate AEDL IDs are retained by row occurrence. Inconsistent A42 source labels are retained, not silently mapped to A32. Missing direction/GPS is not fabricated. Oeste item numbers are not tariff codes; its anonymous chainages are separately exported for a verified crosswalk. Generic or page-split formats retain raw rows and report partial parsing.

Explicit station codes are joined only to published ticket identities. The compiler derives corridor sequences from unambiguous official chainages, splitting coincident PV/Nó cases. Direct official station names can seed unique entry/exit groups even without GPS. Other electronic devices contribute physical location hints only; a historical DDIE does not imply a currently charged road. No production bindings are modified.

## Audited national evidence snapshot

Run 48425777774 / artifact 16344905919 provides all sixteen PDFs and
1,229 source records. The audited manifest pins each original PDF SHA-256
and its actual row count, including Brisa 781 and Brisal 73. The workflow
recovers this snapshot and re-extracts the tables using native Poppler;
changed or missing evidence fails the audit, rather than silently
reducing national coverage.

Algarve's longitude column and Beira Interior's latitude column occur on
separate PDF pages. The dedicated C++ adapters require the audited
continuation heading and equal row counts, and join in table order.
Norte Litoral decimal coordinates and Lusoponte's DMS variations are
parsed explicitly. Historical devices without GPS remain valid extracted
records with missing coordinates, not fabricated coordinates or tariff
identities. The electronic source inventory does not establish whether
a charge is still in force.

A candidate-specific runtime audit now checks every experimental event
against the exact graph and the production TollCrossingMatcher, including
full crossing, the intervals before and after the crossing, a reversed
edge, and an isolated event that cannot constitute a complete ticket
journey. The independent opposite-role and identity-anchor references
must also be internally consistent. This is evidence for edge behavior,
not proof of the operator identity or full route tariff. The 635-case
regression matrix remains an additional gate. No production promotions.

## Directed complete-route evidence

Global weak components are deliberately still required for global
interior certification; a single ambiguous or missing boundary can
connect most of the national graph. The separate directed corridor
experiment instead enumerates actual Atlas routes between candidate
and reviewed collection lanes with an explicit directed fare. It
requires the exact entry and exit edges, rejects unknown and intermediate
collection events, and allows new full-edge network intervals only on
paid main carriageways bearing the same unambiguous motorway reference.
Existing reviewed intervals must agree; previously covered free edges,
untolled or unnamed ramps are not reclassified. A trip which cannot be
certified reports its first blocker and up to twenty directed edges.

For each eligible path the production matcher is used on the complete
route for all four vehicle classes and compared with the literal
published fare cells. Navigation edges, nodes, distance and ETA must
remain unchanged. Results are experimental; neither the production
binding nor the existing regression candidate is changed. The separately
generated directed candidate, if any, requires independent facility
identity and corridor coverage review before promotion. The bounded
sample (96 route attempts, 24 per motorway, 4 per endpoint lane) is not
an exhaustive national fare matrix.

## Exact directed lane paths and local paid approach closure

The first directed-route experiment passed two A1 routes (0115→0116
and reverse) but rejected 42 of 75 attempts solely because unconstrained
A* chose a different lane. The host-only proof now searches with the
incoming edge as state and explicit first/last edges. Every transition
checks the graph's turn restrictions and driving direction; immediate
reversal is rejected. This does not change the app router. The resulting
path is materialized using the actual graph edges and geometry and
passed to the production crossing and price engine. The constrained
search prefers proven corridor edges; a separate exact-lane unrestricted
search is diagnostic only and cannot bypass coverage checks.

Local approach proof uses both incoming and outgoing adjacency, stopping
at same-reference paid motorway carriageways and correctly oriented
ticket events of the same station. Only motorway links of the matching
or empty reference may be traversed. Unknown collection cuts, foreign
station boundaries, open local connections, conflicting reviewed
intervals and extent/budget limits invalidate closure. Directed reachability
is checked independently by the lane path. New intervals are emitted
only for the selected proven paths, never the entire weak component.
The explicit event sequence must match exactly, and all four published
fare classes and unchanged route metrics must pass. The merged directed
candidate also runs the 635 original fixtures. The original shipped
binding is not changed. This remains a candidate experiment, not an
independent operator identity proof.

## Reconcile reviewed crossing offsets and corroborate missing motorway flags

The previous CI's ten A1 unknown boundary blockers are already reviewed
directed crossing rows. Their recomputed offsets differ by 0.029–0.149 m,
exceeding the old 0.02 m comparison. On the exact pinned graph and source
capture, reconcile differences up to 0.20 m only when the reviewed node,
event ID, directed endpoints, unique geometric crossing, edge and length
agree. Retain the original certified offset; never introduce a new
identity or accept an ambiguous second crossing. Export the differences.

The remaining A2/A3 routes were largely rejected due to flagless motorway
mainlines and two local service branches. A service branch may be ignored
as an exit only if all its weakly connected drive edges are unreviewed
class-7 roads with zero flags and empty references, no collection
boundary, no other attachment, within 500 m and 128 nodes. Do not certify
these edges themselves. The access proof otherwise remains unchanged.

For missing motorway flags, first attempt the existing strict route
proof. A second constrained search may use an unflagged same-reference
main carriageway only when both endpoint approaches are independently
closed and both exact station codes have consistent official entry and
exit chainages from the pinned Brisa DDIE PDF. The actual complete
directed path must agree with the official chainage difference within
max(1.5 km, 3%), include a paid mainline anchor, and pass all the existing
collection-event, previously reviewed coverage, direction, turn and
four-class price checks. An unrestricted diagnostic fallback cannot
contribute these intervals. These conditions are corroborating evidence
for candidate intervals, not a proof of current tariff identities or a
blanket override of toll flags. The catalogue shipped in the APK remains
untouched; the merged experimental candidate must pass the existing
635-case matrix.

### Fixed-charge closure (A1/A2/A5/A12)
The C++ batch reads `portugal-fixed-facility-targets.json` and checks exact retained physical nodes, directed graph edges, source-way tags and published four-class prices. The municipal Sassoeiros Norte traffic study (Table 6) provides the Carcavelos I/II and Estoril directional distinction, not current prices. The IMT 2026 tariff sections and operator notices corroborate the A5 evidence. Grijó Nó, Coina I and Pinhal Novo I remain explicit hypotheses until the open-system access is distinguished from the ticket-system plaza. The resulting overlay is separate from the certified ticket release candidate and must not be shipped automatically.

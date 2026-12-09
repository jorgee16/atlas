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

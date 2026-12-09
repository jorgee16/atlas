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

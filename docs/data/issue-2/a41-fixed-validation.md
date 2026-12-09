# A41 Grande Porto: reviewed fixed crossings

This extends the mainland bindings on top of PR #9. It applies to Ascendi Grande
Porto facilities 03–09 on the reviewed A41 carriageways. It adds 14 directed
crossings and 270 reviewed edges, while preserving all seven graph inputs and
the monetary catalogs. This is a fixed-charge extension and does not change
route calculation or GPS behavior.

The [Ascendi tariff](https://ascendi.pt/portagens-eletronicas/) was checked against
the bundled price for every facility and class 1–4. The
[IMT DDIE list](https://www.imt-ip.pt/wp-content/uploads/IMTT/Portugues/InfraestruturasRodoviarias/SistemadeIdentificacaoEletronicaVeiculos/Documents/Listagem_DDIEs_Concessao_Grande_Porto_ASCENDI.pdf)
gives the direction and chainage. Its coordinate fields are empty. The
[association artifact](https://github.com/jorgee16/atlas/actions/runs/48149693428/artifacts/16209068829)
independently correlates the DDIE spacing with continuous directed OSM ways.
The reviewed source, directional witnesses and graph compiler output are
pinned in the repository. The OSM fee tags do not supply prices.

Real-graph cases cover each directed crossing and both complete mainline
traversals (~21.7–21.8 km), in all four classes. The traversals encounter all
seven charges in order and total **€1.25** for class 1, **€2.25** for class 2
and **€0.00** for classes 3 and 4, as published for these Grande Porto
sections. On the same two class-1 traversals the former price was estimated
at €1.45 eastbound and €1.39 westbound. Two access variations that route
through unreviewed edges remain incomplete. The tests additionally check
that geometry, edge list, distance, ETA and instructions remain identical.

| Fixture scope | Confirmed paid | Verified free | Estimate | Unavailable |
| --- | ---: | ---: | ---: | ---: |
| Original 560 | 522 | 18 | 11 | 9 |
| The 66 A41 cases before this extension | 0 | 0 | 34 | 32 |
| The same 66 A41 cases after this extension | 32 | 32 | 2 | 0 |
| New combined matrix | 554 | 50 | 13 | 9 |

The identity audit advances from 21 to 28 mapped fixed tariff entries out of
34 in the bundled reference. The remaining six codes are Grijó Nó (A1),
Coina I (A2), Carcavelos II, Oeiras II and Estoril (A5), and Pinhal Novo I
(A12). The ticket-station and directed-pair audit is separate and remains
incomplete: 21 mapped station identities out of 168 in the reference. These
are catalog counts and the cases above are selected test routes. Neither is
a Portugal-wide journey coverage percentage. The other A41 concession
(Douro Litoral), unreviewed ramps, or routes that pass outside the reviewed
mainline are outside this extension. Issue #2 stays open.

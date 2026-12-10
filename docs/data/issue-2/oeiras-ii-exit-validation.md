# A5 Oeiras II westbound exit

[Brisa identifies the tolled exit](https://www.brisaconcessao.pt/noticias/detalhe-de-noticia/id/320/saida-para-oeiras-ii-da-a5-cortada-este-fim-de-semana)
in the Lisbon–Oeiras direction, toward Cacém and Porto Salvo, and
describes the Via Verde lanes. The retained collection census has
two points on the selected source ways, 258179637 (manual) and
9588718278 (Via Verde). Both directed paths split from and rejoin the
same ramp. The [August 2026 Brisa table](https://www.brisaconcessao.pt/Portals/0/Documentos/TabelaEcadaTaxas_23iva_25082026_v7.pdf)
lists code 0505 on page 13, €0.40 for class 1 and €0.75 for classes
2–4. This agrees with the existing bundled tariff.

The compiled proof adds 11 directed routing edges and two possible ways
to cross the same plaza. Each journey through the complete 515 m exit
to Cacém charges the plaza once. The individual manual-lane cases exercise
the same tariff in all four classes. A journey beginning beyond the plaza
verifies zero. The Via Verde crossing is located independently in the
compiled geometry. The tested full routing query selects the manual lane.

The change applies to the reviewed Oeiras II exit ramp and the short Cacém
branch. Further local connections and any unreviewed trip component still
use the usual incomplete-price rules. The mainland road graph and
routing are unchanged.

Real MapLibre/Android capture from CI 47660518096, commit e45b411.
The old single-pixel assertion at (540,1290) was white despite the visible arrow.
recenter-frame.png is the unchanged 115px cursor View crop, top-left (483,1233).
The pre-capture expected centre in this crop is (57,57). cursor.png is the
actual debug-exported cursor asset from the same run. No synthetic repainting.

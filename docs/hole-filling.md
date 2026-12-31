# Filling small holes

`fill_small_holes(max_boundary_edges)` closes small boundary loops. It does not force an open surface to be watertight.

## Which loops are filled

Loops are the closed boundary walks described in `docs/design.md`. They are judged separately in each connected component (faces joined by shared edges), so every separate piece keeps its own outer boundary.

1. The boundary edges of a component are grouped where they meet at a vertex. Non-manifold edges join a group too, so an outer boundary that they interrupt is still recognized, although the boundary walk finds no loop there.
2. The largest group is the one with the longest bounding-box diagonal; a tie goes to the longer perimeter. Edge counts are not used: a finely sampled hole can have more edges than the coarse boundary around it. In a flat piece the boundary around everything always has the longest diagonal, however jagged a hole is.
3. The largest group is the outer boundary when closing it would take more than a quarter of the area of the rest of the component. The rest is the surface plus the other openings closed. Otherwise the piece is closed apart from its holes, and all of its loops are holes, the largest included.

The area of an opening is that of a cone from the centroid of its edges. The enclosed vector area would be simpler, but it cancels out where a boundary curls around the piece, such as a tube wall with a slit, and would make an open piece look closed.

| Piece | Opening / rest | Result |
| --- | --- | --- |
| flat patch | 1 | kept open |
| hemisphere | 0.5 | kept open |
| tetrahedron without one face | 0.33 | kept open |
| sphere open 60 degrees around its axis | 0.25 | limit |
| cube without one side | 0.2 | filled |
| octahedron without one face | 0.14 | filled |

Shape alone cannot tell a deep open cup from a box with a side missing. A cup deeper than one and a half times its radius counts as closed and is capped when its rim is within the threshold. Set the threshold below the rim length to keep such a piece open.

If the largest group is broken by a non-manifold edge, any other loop over the same area limit stays open too, because it cannot be told which of them is the outer boundary. Smaller holes are filled as usual.

`fill_outer_boundaries` (CLI `--fill-all-boundaries`, off by default, not offered in the viewer) turns this classification off and treats every loop as a hole. A flat piece then gets a second layer of faces on top of the first.

A loop is also skipped when it is longer than the threshold, or when it touches non-manifold geometry. A vertex counts as non-manifold when it is an endpoint of a non-manifold edge, when it is repeated on the loop, when its boundary degree is not two, or when the faces around it form more than one umbrella. Skipped loops are returned with a reason:

- `exceeds max_boundary_edges`
- `boundary too long to triangulate`
- `touches non-manifold edge`
- `touches non-manifold vertex`
- `degenerate boundary`
- `cannot triangulate boundary`
- `boundary is the outer boundary of an open surface`
- `large opening beside a broken outer boundary`
- `could not insert patch`

## `largest_boundary_preserved`

The report field `largest_boundary_preserved` (CLI output and JSON) means the largest loop is still present in the mesh after repair. Despite the name, it does not necessarily mean the loop was deliberately preserved as the outer boundary: it is also true when the largest loop was skipped for exceeding `max_boundary_edges`, or skipped for another reason such as touching non-manifold geometry. It is false when the mesh had no boundary loops at all, and when the largest loop itself was filled. Here largest means the most edges. Read it as "largest boundary remaining"; the name is kept for compatibility. `outer_boundaries_kept` counts the loops that were left open as outer boundaries. The `skipped` list gives the actual reason each unfilled loop was left alone.

## Limits

`max_boundary_edges` is at most 512. The CLI, the viewer, and the WebAssembly entry point all reject larger values, and the triangulation itself refuses loops longer than 512 edges, so no caller can make the O(n^3) dynamic program run on an unbounded n. A loop longer than 512 edges is skipped as `boundary too long to triangulate`, even when the requested threshold is larger.

## Triangulation

The boundary walk keeps each existing face on the left, so the walk is opposite the winding a new patch needs. The vertex cycle is reversed, then triangulated by dynamic programming in the style of Liepa 2003.

The program is O(n^3) in the number of boundary edges, and it refuses loops longer than 512 edges (see Limits above). The weight of a candidate triangle is its area, multiplied by a term that grows with the dihedral angle against neighboring faces. Those neighbors are the existing face across a boundary edge, or the triangle already chosen on a solved sub-polygon. Triangles with no area, or whose normal faces the opposite side of the polygon, are rejected.

If that search does not produce n - 2 triangles, the hole is filled with a fan from the first polygon vertex. The fan applies the same checks as the dynamic program: a fan triangle with no area, or whose normal faces the opposite side of the polygon, is rejected, and if the fan cannot produce n - 2 usable triangles the loop is skipped as `cannot triangulate boundary` instead of writing a zero-area face. If the fan fails too, the loop usually folds over itself when seen along its average normal: a hole wrapped over a thin, noisy edge such as the cutting edge of an incisor is the typical case. Such a loop has no patch whose triangles all face that one direction, though it is easy to close in 3D. It gets a second attempt without the average normal, in Liepa's original order: the smallest worst dihedral angle against neighboring faces first, then the smallest area. That patch is used only when it is clean: no triangle folds back over a neighbor (normals more than 135 degrees apart, the same limit as for rim spikes), no two patch triangles pass through each other, and no patch triangle passes through a face of the mesh. Otherwise the loop is skipped as `cannot triangulate boundary`. A loop with no area, such as a closed slit, is still skipped. Holes that the first program could fill are not affected.

New faces are inserted into the half-edge mesh so each former boundary edge becomes a manifold pair. A hole that cannot be inserted is left unchanged and reported as described above.

## Rim spikes

Scanner noise often leaves a triangle on a hole rim that is folded back over the surface: one corner is a rim vertex with no other face, and the triangle hangs off the surface by its opposite edge. A patch built against such a spike folds along it.

A hole that is filled loses these spikes first. A rim face is removed only when all of these hold:

- One of its corners has no other face, and it hangs off the surface by the opposite edge.
- It folds sharply back over the face across that edge: their normals differ by more than 135 degrees, which leaves less than 45 degrees between the faces. A flat continuation is 0 degrees and a face lying on top of its neighbor is 180. The limit sits above the sharpest edges of ordinary solids (cube 90, regular tetrahedron 109.5, equilateral prism 120).
- Both normals can be trusted. A triangle whose height is under 1/1000 of its longest edge is kept, because rounding alone can flip its normal.
- The face it hangs from has another face attached, so a separate component never loses its last faces.

Flat faces stay, including needle-thin slivers. So does a fan of slivers that each lie nearly flat against the next one; the patch is built around them. Each removal shortens the loop by one edge, down to three, and drops the tip vertex. Other unused vertices are kept.

Removal belongs to the hole. If the hole is then skipped, or its patch cannot be inserted, its spikes stay in the mesh, and `rim_spike_faces_removed` counts only faces that were really deleted. Outer boundaries, three-edge loops and loops over the threshold are never touched.

As a second guard, a patch triangle may not use an edge the mesh already has as a diagonal, since `add_triangle()` would reject it.

Removing a full ring of faces around every hole was tried as an alternative and made results worse on a real intraoral scan: holes grew past the threshold, neighboring holes merged, a small island was cut off, and new non-manifold vertices caused more holes to be skipped.

## Rim flaps

A scan can also leave a small flap at a hole: one to three faces, joined by edges, that stand up from the surface or fold back over it. A patch has to meet the flap, so it creases or becomes a spike however it is shaped, and a flat lid against a flap that leans back can pass through the mesh. A flap is a group of up to three faces where:

- at least one face lies on the hole, after rim spikes are taken off,
- every edge from the group to a face outside it bends by more than 90 degrees, so the group stands up or folds back on every side,
- no face in the group or beside it is a sliver (see below), touches a non-manifold edge, or has a corner on another boundary loop,
- taking the group off leaves one simple loop.

Each hole loses at most 12 faces this way. The hole is patched twice, with and without its flaps, and the flaps go only when the patch without them passes the clean check (no fold over 135 degrees, nothing crossed) and its sharpest bend is at least 10 degrees lower. Otherwise the hole keeps them. A single face with a free corner that folds back more than 135 degrees is still a rim spike, as above; one that stands between 90 and 135 degrees can now go as a flap of one face. A hole that cannot be triangulated keeps its flaps and goes on to the thin-strip step.

The report counts `rim_flaps_removed` and `rim_flap_faces_removed`, apart from `rim_spike_faces_removed`. The flaps' own corners are dropped when no other face uses them.

## Folded rims

Around some holes the old surface itself folds back over a wider area: a layer of the scan lies nearly flat on the surface beside the hole, or creases sharply along it. That is no small flap; it runs on into the surface, and any patch meets it at the same sharp fold. Here the faces along the fold go with the hole:

1. Old faces within two rings of the rim are checked. A face folds back when its normal and that of an edge neighbor in those rings are more than 150 degrees apart (slivers under 5% height left out).
2. Starting from folded faces on the rim itself, folded faces joined by edges make the first set; that set grown by one to five layers of faces, still within the two rings, are the next ones. A set over 64 faces is not tried.
3. Taking a set off with the hole can leave a boundary that passes one vertex twice (the set meets the rest only at a corner there) or more than one loop (old faces left inside the set as an island). Then the old faces at those vertices go too, and again, until one simple loop is left or the set has more than 64 faces.
4. The set is used when that loop touches no other loop and stays within the hole size limit; the larger hole is patched as usual.

The trimmed patch replaces the one chosen before (lid, smooth, membrane or without flaps) only when it passes the clean check and its sharpest bend is at least 10 degrees lower than the lid's and lower than the patch chosen so far. Otherwise nothing is taken off. Faces at a fold of 150 degrees or less are never taken off this way.

The report counts `rim_folds_removed` (holes trimmed) and `rim_fold_faces_removed`. In `hole_diagnosis`, `fold_faces`, `folded_bend` and `fold_note` (`none found`, `used`, `not 10 degrees better`, `not clean`, `cannot triangulate`, `pinched` or `island` (step 3 found nothing more to take off), `pinched, too many faces` or `island, too many faces` (step 3 passed 64 faces), `touches another loop`, `no simple loop` (the boundary breaks off some other way), `loop over the limit`, `too many faces`, `not tried`) say what was tried, and `result` is `trimmed` when it was used.

## Slivers

A face whose height is under 5% of its longest edge is a sliver: too thin to see, and its normal can point anywhere, so it can look folded back by 170 degrees while the surface looks smooth. When a smooth patch is judged, bends against an old sliver on the rim are not counted, and the check that nothing is crossed passes over rim slivers and the faces next to them: a sliver folded over its neighbor puts a rim corner a hair inside that neighbor, so every patch from that corner overlaps it by the sliver's width. Patch triangles are always counted. The viewer's Bend at rim and Bend inside leave out old slivers the same way.

## Diagnosis

The report lists, under `hole_diagnosis`, one entry per hole that a patch was planned for. It only describes what the pass saw and changes nothing:

- `edges`, `center` (mean of the rim vertices), `faces_added` and `vertices_added` of the planned patch;
- `result`: `smooth`, `membrane`, `lid` (the flat lid was kept), `opened` (flaps were taken off), `trimmed` (faces along a fold were taken off, see Folded rims) or `cannot triangulate`;
- `lid_bend`, `smooth_bend`, `membrane_bend`: sharpest bends in degrees, -1 when not measured, with `smooth_note` and `membrane_note` saying why a smooth patch was not used (`not smoother`, `folds over 135`, `crosses mesh`, `no new vertices`) or `used`;
- around the rim: `rim_slivers` (old rim faces under 5% height), `fold_edges` and `max_fold` (edges between two old faces within two rings of the rim that bend more than 90 degrees, and the sharpest bend there), and `pieces`, the face counts of the pieces at the hole when those faces are cut apart along such edges, smallest first, at most five. A small piece is a flap; a piece of four or more faces is not taken off.
- `flaps_found`, `opened_bend` and `flap_note` (`none found`, `used`, `not 10 degrees better`, `not clean without them`, `cannot triangulate without them`, `not tried`).

The viewer shows the same as text under "Hole diagnosis", most patch faces first like the Filled patches list, with a Copy button. The text holds only these numbers and words.

## Thin strips at the outer edge

The edge of a scan can be ragged: a thin strip of faces curls up and over a small hole just inside the edge. The hole then folds over itself and neither attempt above can patch it. When only that strip separates the hole from the outer boundary, the strip is removed and the hole becomes part of the outer boundary. Nothing is added; the scan just ends a little earlier there.

This runs only for a hole skipped as `cannot triangulate boundary`, after all patches are in. The strip is found by counting steps along mesh edges. A corner belongs to the strip when its steps to the hole plus its steps to the outer boundary are at most the strip width. Widths 1, 2 and 3 are tried in that order and the first that works is used, so the narrowest strip goes. The strip is the faces whose corners all belong, reached from the hole, and it must touch the outer boundary. It may hold at most four faces per hole edge, and at least 16.

The strip is removed only if afterwards the mesh has exactly one boundary loop fewer, the same number of pieces, no more non-manifold edges and no more boundary loops that touch non-manifold geometry. Otherwise nothing changes and the hole is skipped as before. Corners left without a face are dropped. A wider strip, a hole far from the edge, and every hole that was filled are not affected.

The report counts these as `edge_strips_removed` and `edge_strip_faces_removed`, and lists each strip in `edge_strips` with the hole's edge count, the faces removed, and the `min` and `max` corners of the removed faces in file units. Such a hole is neither filled nor skipped, so `holes_filled + holes_skipped + edge_strips_removed` equals `boundary_loops_found`. The viewer lists the strips under "Edge strips removed" with a Show button that outlines where each one was.

## Following the surface

A patch made only of rim vertices is a flat lid. On a curved surface, such as a cusp or the side of a tooth, the lid meets the old faces at a crease, and a rim vertex that sticks out pulls long triangles across the hole that fold inside the patch. After triangulation, every hole of more than three edges gets a second, smooth patch, built in the steps of Liepa 2003:

1. Refine. A triangle is split at its centroid when the centroid is more than 1/sqrt(2) of the local edge length away from each corner. The local edge length of a rim vertex is the mean length of its old edges; a new vertex takes the mean of the triangle it splits. After each round of splits, inner edges are flipped where the two angles opposite them add up to more than 180 degrees. Rim sides never change.
2. Fair. The new vertices are moved so that the umbrella operator (the mean of a vertex's neighbors minus the vertex) applied twice is as small as possible over the patch. Rim vertices take part with their whole neighborhood, old faces and patch together, which carries the slope of the surface into the patch. They and every old vertex stay where they are.
3. Clean up. Inner edges are flipped where that lowers the worst bend of the two triangles and their neighbors, then the patch is faired again, three times.

Bend means the angle between the normals of two faces that share an edge: 0 is flat, 180 is folded back. The smooth patch replaces the lid only when its sharpest bend, against the old faces or inside (old slivers left out, see Slivers below), is lower than the lid's, at most 135 degrees, and no patch triangle passes through another or through a face of the mesh. If fairing in step 2 fails those checks, the patch is tried once more with the plain umbrella operator on the new vertices only, which puts each at the mean of its neighbors and cannot overshoot. If both fail, the lid is kept. So a hole that was filled is still filled, and a flat hole keeps exactly the faces it had: its lid does not bend, and nothing can bend less. The lid itself is not checked for crossings, as before; only a rim flap can make it give way (below).

The report counts the new vertices in `vertices_added`. They come after the old vertices in the output, whose indices and positions do not change, and the patch faces are still the last faces and marked as added. A rim vertex that sticks out of the surface keeps its place, so the patch can only round off the bend around it, not remove it. A hole of three edges keeps its single triangle.

At most 8192 new vertices are added to one hole.

## Repeated runs

A second call normally adds nothing: outer boundaries are recognized by shape, not by how many loops are left. The exception is a piece right at the area limit, because a curved patch can have more area than the cone its opening was measured by.

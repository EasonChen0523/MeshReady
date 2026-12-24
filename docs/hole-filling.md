# Filling small holes

`fill_small_holes(max_boundary_edges)` closes small boundary loops. It does not force an open surface to be watertight.

## Which loops are filled

Loops are the closed boundary walks described in `docs/design.md`. They are ordered by discovery.

The largest loop has the greatest edge count. An equal count is broken by the longer perimeter. If the perimeter also ties, the earlier loop is the largest.

When the mesh has two or more loops, that largest loop is left unfilled. It is the outer boundary of an open surface. A mesh with one loop is treated as a closed surface with a hole: the loop is filled when its edge count is at most `max_boundary_edges`, unless the loop turns out to be the outer boundary of an already triangulated open surface (see below).

A loop is also skipped when it is longer than the threshold, or when it touches non-manifold geometry. A vertex counts as non-manifold when it is an endpoint of a non-manifold edge, when it is repeated on the loop, when its boundary degree is not two, or when the faces around it form more than one umbrella. Skipped loops are returned with a reason:

- `largest boundary preserved`
- `exceeds max_boundary_edges`
- `boundary too long to triangulate`
- `touches non-manifold edge`
- `touches non-manifold vertex`
- `degenerate boundary`
- `cannot triangulate boundary`
- `boundary is the outer boundary of an open surface`
- `could not insert patch`

## `largest_boundary_preserved`

The report field `largest_boundary_preserved` (CLI output and JSON) means the largest loop is still present in the mesh after repair. Despite the name, it does not necessarily mean the loop was deliberately preserved as the outer boundary: it is also true when the largest loop was skipped for exceeding `max_boundary_edges`, or skipped for another reason such as touching non-manifold geometry. It is false when the mesh had no boundary loops at all, and when the largest loop itself was filled (a lone in-threshold loop). Read it as "largest boundary remaining"; the name is kept for compatibility. The `skipped` list gives the actual reason each unfilled loop was left alone.

## Limits

`max_boundary_edges` is at most 512. The CLI, the viewer, and the WebAssembly entry point all reject larger values, and the triangulation itself refuses loops longer than 512 edges, so no caller can make the O(n^3) dynamic program run on an unbounded n. A loop longer than 512 edges is skipped as `boundary too long to triangulate`, even when the requested threshold is larger.

## A lone loop is not always a hole

A triangulated open surface (a grid patch, for example) also has exactly one boundary loop, and filling it would cover triangles that are already there. Before triangulating a lone loop, the fill checks whether any fan diagonal of the loop already exists as a mesh edge; if one does, the loop is skipped as `boundary is the outer boundary of an open surface`. If the patch still cannot be inserted, a lone loop is reported the same way instead of as `degenerate boundary`, which said nothing about what actually happened. A loop with fewer than three edges is still `degenerate boundary`, and a loop whose triangulation produces no usable triangle (a collinear loop, for example) is `cannot triangulate boundary`.

## Triangulation

The boundary walk keeps each existing face on the left, so the walk is opposite the winding a new patch needs. The vertex cycle is reversed, then triangulated by dynamic programming in the style of Liepa 2003.

The program is O(n^3) in the number of boundary edges, and it refuses loops longer than 512 edges (see Limits above). The weight of a candidate triangle is its area, multiplied by a term that grows with the dihedral angle against neighboring faces. Those neighbors are the existing face across a boundary edge, or the triangle already chosen on a solved sub-polygon. Triangles with no area, or whose normal faces the opposite side of the polygon, are rejected.

If that search does not produce n - 2 triangles, the hole is filled with a fan from the first polygon vertex. The fan applies the same checks as the dynamic program: a fan triangle with no area, or whose normal faces the opposite side of the polygon, is rejected, and if the fan cannot produce n - 2 usable triangles the loop is skipped as `cannot triangulate boundary` instead of writing a zero-area face. New faces are inserted into the half-edge mesh so each former boundary edge becomes a manifold pair. A hole that cannot be inserted is left unchanged and reported as described above.

## Rim spikes

Scanner noise often leaves a triangle on a hole rim that is folded back over the surface: one corner is a rim vertex with no other face, and the triangle hangs off the surface by its opposite edge. A patch built against such a spike folds along it.

When the mesh has two or more boundary loops, a hole that is filled loses these spikes first. A rim face is removed only when all of these hold:

- One of its corners has no other face, and it hangs off the surface by the opposite edge.
- It folds sharply back over the face across that edge: their normals differ by more than 135 degrees, which leaves less than 45 degrees between the faces. A flat continuation is 0 degrees and a face lying on top of its neighbor is 180. The limit sits above the sharpest edges of ordinary solids (cube 90, regular tetrahedron 109.5, equilateral prism 120).
- Both normals can be trusted. A triangle whose height is under 1/1000 of its longest edge is kept, because rounding alone can flip its normal.
- The face it hangs from has another face attached, so a separate component never loses its last faces.

Flat faces stay, including needle-thin slivers. So does a fan of slivers that each lie nearly flat against the next one; the patch is built around them. Each removal shortens the loop by one edge, down to three, and drops the tip vertex. Other unused vertices are kept.

Removal belongs to the hole. If the hole is then skipped, or its patch cannot be inserted, its spikes stay in the mesh, and `rim_spike_faces_removed` counts only faces that were really deleted. The largest loop, a lone loop, a three-edge loop and loops over the threshold are never touched.

As a second guard, with two or more loops a patch triangle may not use an edge the mesh already has as a diagonal, since `add_triangle()` would reject it.

Removing a full ring of faces around every hole was tried as an alternative and made results worse on a real intraoral scan: holes grew past the threshold, neighboring holes merged, a small island was cut off, and new non-manifold vertices caused more holes to be skipped.

## Not in this pass

Liepa 2003 also splits the new triangles until their edges are comparable to the surrounding mesh, then fairs only the new interior vertices. Those steps are not implemented. No interior vertex is added, and no existing vertex is moved. `vertices_added` stays 0.

## Repeated runs

A second call adds nothing when the mesh is already closed, or when every remaining loop is longer than the threshold. That is the intended use: set `max_boundary_edges` below the outer boundary (128 is a starting point for the small holes of an intraoral scan).

If every loop is within the threshold and more than one loop exists, the first call keeps the largest. A later call then sees a single in-threshold loop and fills it. The threshold, not a second pass, is what keeps an open surface open.

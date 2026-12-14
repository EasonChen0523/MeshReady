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
- `patch folds back onto the surface`
- `could not insert patch`

## `largest_boundary_preserved`

The report field `largest_boundary_preserved` (CLI output and JSON) means the largest loop is still present in the mesh after repair. Despite the name, it does not necessarily mean the loop was deliberately preserved as the outer boundary: it is also true when the largest loop was skipped for exceeding `max_boundary_edges`, or skipped for another reason such as touching non-manifold geometry. It is false when the mesh had no boundary loops at all, and when the largest loop itself was filled (a lone in-threshold loop). Read it as "largest boundary remaining"; the name is kept for compatibility. The `skipped` list gives the actual reason each unfilled loop was left alone.

## Limits

`max_boundary_edges` is at most 512. The CLI, the viewer, and the WebAssembly entry point all reject larger values, and the triangulation itself refuses loops longer than 512 edges, so no caller can make the O(n^3) dynamic program run on an unbounded n. A loop longer than 512 edges is skipped as `boundary too long to triangulate`, even when the requested threshold is larger.

## A lone loop is not always a hole

A triangulated open surface (a grid patch, for example) also has exactly one boundary loop, and filling it would cover triangles that are already there. Before triangulating a lone loop, the fill checks whether any fan diagonal of the loop already exists as a mesh edge; if one does, the loop is skipped as `boundary is the outer boundary of an open surface`. If the patch still cannot be inserted, a lone loop is reported the same way instead of as `degenerate boundary`, which said nothing about what actually happened. The diagonal check misses an open surface whose boundary vertices are not joined by interior edges, such as a flat fan around a center vertex or a single triangle. Capping such a loop would lay the patch back over the surface it borders and report a zero-volume, two-sided "closed shell". So after triangulating any loop, each boundary edge's new triangle is compared with the existing face across that edge: if more than half of the measured edges meet at a dihedral angle above 150 degrees, the patch folds back and the loop is skipped. A genuine hole continues the surface (an angle near 0 degrees), and capping the open top of a box meets its walls at about 90 degrees, so both are still filled. A lone loop skipped this way is reported as `boundary is the outer boundary of an open surface`; with several loops the reason is `patch folds back onto the surface`. A hole on a knife-thin fold, where the cap would genuinely lie almost back onto its neighbors, is also skipped by this rule. A loop with fewer than three edges is still `degenerate boundary`, and a loop whose triangulation produces no usable triangle (a collinear loop, for example) is `cannot triangulate boundary`.

## Triangulation

The boundary walk keeps each existing face on the left, so the walk is opposite the winding a new patch needs. The vertex cycle is reversed, then triangulated by dynamic programming in the style of Liepa 2003.

The program is O(n^3) in the number of boundary edges, and it refuses loops longer than 512 edges (see Limits above). The weight of a candidate triangle is its area, multiplied by a term that grows with the dihedral angle against neighboring faces. Those neighbors are the existing face across a boundary edge, or the triangle already chosen on a solved sub-polygon. Triangles with no area, or whose normal faces the opposite side of the polygon, are rejected.

If that search does not produce n - 2 triangles, the hole is filled with a fan from the first polygon vertex. The fan applies the same checks as the dynamic program: a fan triangle with no area, or whose normal faces the opposite side of the polygon, is rejected, and if the fan cannot produce n - 2 usable triangles the loop is skipped as `cannot triangulate boundary` instead of writing a zero-area face. New faces are inserted into the half-edge mesh so each former boundary edge becomes a manifold pair. A hole that cannot be inserted is left unchanged and reported as described above.

## Not in this pass

Liepa 2003 also splits the new triangles until their edges are comparable to the surrounding mesh, then fairs only the new interior vertices. Those steps are not implemented. No interior vertex is added, and no existing vertex is moved. `vertices_added` stays 0.

## Repeated runs

A second call adds nothing when the mesh is already closed, or when every remaining loop is longer than the threshold. That is the intended use: set `max_boundary_edges` below the outer boundary (32 is a starting point for small holes).

If every loop is within the threshold and more than one loop exists, the first call keeps the largest. A later call then sees a single in-threshold loop and fills it. The threshold, not a second pass, is what keeps an open surface open.

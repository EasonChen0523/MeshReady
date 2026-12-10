# Filling small holes

`fill_small_holes(max_boundary_edges)` closes small boundary loops. It does not force an open surface to be watertight.

## Which loops are filled

Loops are the closed boundary walks described in `docs/design.md`. They are ordered by discovery.

The largest loop has the greatest edge count. An equal count is broken by the longer perimeter. If the perimeter also ties, the earlier loop is the largest.

When the mesh has two or more loops, that largest loop is left unfilled. It is the outer boundary of an open surface. A mesh with one loop is treated as a closed surface with a hole: the loop is filled when its edge count is at most `max_boundary_edges`.

A loop is also skipped when it is longer than the threshold, or when it touches non-manifold geometry. A vertex counts as non-manifold when it is an endpoint of a non-manifold edge, when it is repeated on the loop, when its boundary degree is not two, or when the faces around it form more than one umbrella. Skipped loops are returned with a reason:

- `largest boundary preserved`
- `exceeds max_boundary_edges`
- `touches non-manifold edge`
- `touches non-manifold vertex`
- `degenerate boundary`

## Triangulation

The boundary walk keeps each existing face on the left, so the walk is opposite the winding a new patch needs. The vertex cycle is reversed, then triangulated by dynamic programming in the style of Liepa 2003.

The program is O(n^3) in the number of boundary edges. The weight of a candidate triangle is its area, multiplied by a term that grows with the dihedral angle against neighboring faces. Those neighbors are the existing face across a boundary edge, or the triangle already chosen on a solved sub-polygon. Triangles with no area, or whose normal faces the opposite side of the polygon, are rejected.

If that search does not produce n - 2 triangles, the hole is filled with a fan from the first polygon vertex. New faces are inserted into the half-edge mesh so each former boundary edge becomes a manifold pair. A hole that cannot be inserted is left unchanged and reported as degenerate.

## Not in this pass

Liepa 2003 also splits the new triangles until their edges are comparable to the surrounding mesh, then fairs only the new interior vertices. Those steps are not implemented. No interior vertex is added, and no existing vertex is moved. `vertices_added` stays 0.

## Repeated runs

A second call adds nothing when the mesh is already closed, or when every remaining loop is longer than the threshold. That is the intended use: set `max_boundary_edges` below the outer boundary (32 is a starting point for small holes).

If every loop is within the threshold and more than one loop exists, the first call keeps the largest. A later call then sees a single in-threshold loop and fills it. The threshold, not a second pass, is what keeps an open surface open.

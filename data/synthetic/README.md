# Synthetic meshes

These files are hand-written triangle meshes for tests and examples. They are not scans.

- `tetrahedron.stl` is a closed tetrahedron (ASCII STL).
- `two_triangles.ply` is two disconnected triangles (ASCII PLY).
- `nonmanifold_fan.stl` is three triangles that share one edge (ASCII STL).
- `duplicate_points.ply` is a square split along a duplicated seam (ASCII PLY).
- `coincident_tetrahedra.ply` is two tetrahedra at the same place, each with its own vertices (ASCII PLY).
- `rim_spike.ply` is a flat grid with one hole that has a folded sliver triangle on its rim (ASCII PLY).
- `three_rim_spikes.ply` is a flat grid with a one-triangle hole that has a folded triangle on each side, so repair removes more faces than it adds (ASCII PLY).
- `ring_coarse_rim.ply` is a flat ring whose hole has 32 edges and whose outer rim has 8 (ASCII PLY).
- `curled_edge_strip.ply` is a flat grid with a slit one row in from the outer edge; the strip between them curls up over the slit, so the slit cannot be patched and repair removes the strip instead (ASCII PLY).
- `open_island.ply` is a flat grid beside a separate two-triangle square (ASCII PLY).

Do not add real patient data, real scans, or third-party datasets here. The tests also build meshes in code; those meshes are synthetic as well.

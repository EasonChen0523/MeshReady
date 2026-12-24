# Synthetic meshes

These files are hand-written triangle meshes for tests and examples. They are not scans.

- `tetrahedron.stl` is a closed tetrahedron (ASCII STL).
- `two_triangles.ply` is two disconnected triangles (ASCII PLY).
- `nonmanifold_fan.stl` is three triangles that share one edge (ASCII STL).
- `duplicate_points.ply` is a square split along a duplicated seam (ASCII PLY).
- `rim_spike.ply` is a flat grid with one hole that has a folded sliver triangle on its rim (ASCII PLY).
- `three_rim_spikes.ply` is a flat grid with a one-triangle hole that has a folded triangle on each side, so repair removes more faces than it adds (ASCII PLY).
- `open_island.ply` is a flat grid beside a separate two-triangle square (ASCII PLY).

Do not add real patient data, real scans, or third-party datasets here. The tests also build meshes in code; those meshes are synthetic as well.

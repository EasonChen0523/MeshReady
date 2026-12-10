# Design

MeshReady repairs triangle meshes from STL and PLY files. This document describes what is implemented, how the topology queries are defined, and what the remaining repair stubs are meant to become.

## What this version does

Implemented:

- a triangle half-edge mesh built from an indexed triangle soup
- exact-position vertex welding, used for STL
- STL ASCII and binary read/write
- PLY ASCII and binary little-endian read/write (`x`, `y`, `z`, and face `vertex_indices`)
- vertex, face, and edge counts
- boundary-loop count, connected-component count, and non-manifold edge count
- a CLI that loads a mesh, prints those statistics, and writes it out
- a hand-written JSON stats report
- an optional PLY per-face `added` property, written by `--mark-added`

Hole filling is implemented. See `docs/hole-filling.md`.

Not implemented yet (the functions exist and return without changing the mesh):

- `remove_small_components(min_faces, keep_largest)`
- `fix_non_manifold()`

There is no third-party mesh library. The half-edge structure, the file parsers, and the repair code use only the C++17 standard library.

`wasm/meshready_wasm.cpp` is an optional Emscripten binding, compiled only when `MESHREADY_WASM` is on. It calls `load_mesh_bytes`, `fill_small_holes`, and `write_mesh_bytes` and always writes binary little-endian PLY with the per-face `added` property. The core sources do not include Emscripten headers. Built `.wasm` files are not committed.

## Half-edge mesh

Each triangle is a cycle of three half-edges. A half-edge stores its origin vertex, face, next and previous half-edge around the face, opposite twin, and undirected edge.

An undirected edge is classified from the half-edges that use it:

| Incident triangles | Direction | Class |
| --- | --- | --- |
| 1 | one direction | boundary (`twin` is unset) |
| 2 | opposite directions | manifold (twins point at each other) |
| 2 | the same direction | non-manifold (twins stay unset) |
| 3 or more | any | non-manifold (twins stay unset) |

Non-manifold edges are stored and returned by `non_manifold_edges()`. Building the mesh does not crash when an edge has more than two faces.

Faces with a repeated vertex index are skipped and counted by `skipped_degenerate_face_count()`. Coordinates must be finite.

### Welding

`from_soup(..., weld_exact_positions=true)` merges vertices whose coordinates compare equal, including `+0` and `-0`. There is no distance epsilon. `load_mesh` welds STL and does not weld PLY.

Binary STL stores coordinates as float32. Those values are promoted to double, which preserves every float32 number, so equal float32 corners still weld. ASCII text is parsed into double and welded with the same exact comparison.

### Boundary loops

A boundary loop is a closed walk along boundary half-edges. The next half-edge is found by rotating around the destination vertex, crossing manifold twins, until the next boundary half-edge. The walk stops if it would have to cross a non-manifold edge. A chain that does not return to its start is not counted as a loop.

Because of that rule, a fan of three triangles on one shared edge has six boundary edges and zero boundary loops: each outer chain runs into the non-manifold edge and cannot close.

### Connected components

A component is a maximal set of faces that can reach each other across shared edges. Non-manifold edges still connect the faces that use them. Two triangles that meet only at a vertex are two components. Vertices with no face are not components.

## File formats

STL ASCII is recognized when the file starts with `solid` (any case) and does not look like a binary STL. Binary STL is the 80-byte header, a little-endian triangle count, and 50-byte triangle records. Normals in the file are ignored. The writer emits a zero normal.

PLY reading follows the header. Vertex properties other than `x`, `y`, and `z` are skipped. Face vertex indices are the `vertex_indices` or `vertex_index` list, or the only list property on the face. Faces that are not triangles are rejected. `binary_big_endian` is rejected. Unknown elements are rejected so the binary layout cannot be misread.

The ASCII PLY writer stores coordinates as `double` so a text round-trip keeps the full value. The binary PLY writer stores coordinates as little-endian `float`.

`--mark-added` adds a per-face `property uchar added` to PLY output. The value is 0 for a face that was already loaded and 1 for a face appended by repair. Hole filling only appends, so the flags line up with the new faces. The property is omitted unless the flag is set, and STL output never includes it (`--mark-added` with an `.stl` path is an error). On read, an integer face scalar named `added` is stored in `TriangleSoup::face_added`. A float or list with that name is skipped, the same as any other extra face field. The half-edge mesh does not keep the flags; `to_soup()` leaves `face_added` empty.

## Repair policy

Hole filling is for open surfaces. Intraoral scans are one example: the scan is not a closed solid, and the outer silhouette is a real boundary. The algorithm is in `docs/hole-filling.md`.

- Fill a boundary loop only when its edge count is at most `max_boundary_edges`.
- When two or more loops exist, keep the largest (edge count, then perimeter) unfilled.
- A lone loop within the threshold is filled. That closes one small hole in an otherwise closed mesh.
- Skip loops that touch a non-manifold edge or vertex.
- Do not add faces merely to force every open surface to be watertight.

The triangulation is a minimum-area, dihedral-weighted dynamic program in the style of Liepa 2003, with a fan when that program cannot cover the polygon. Refinement and fairing of new interior vertices are not implemented.

The other two passes are still stubs. Their intended behavior:

Component removal drops scanner-noise specks:

- If `keep_largest` is false, delete each component with fewer than `min_faces` faces.
- If `keep_largest` is true, keep the component with the most faces (ties go to the lowest face index) and delete the others.

Non-manifold repair splits vertices along edges that are not manifold pairs, so each remaining edge has at most two incident faces, without aborting on the input.

## Data

Checked-in meshes and meshes built by the tests are synthetic. The repository does not contain patient data, clinical scans, or third-party datasets.

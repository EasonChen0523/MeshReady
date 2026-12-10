# MeshReady

MeshReady is a command-line tool for repairing triangle meshes stored as STL or PLY. It is a general-purpose mesh repair utility. Dental intraoral scans are one example of the meshes it is meant to handle.

## MVP

The repair pipeline is:

- fill small holes
- remove noise (small connected components)
- fix non-manifold edges
- write a repair report

This version loads a mesh, can fill small holes, prints topology statistics for the mesh it writes, and writes that mesh. `remove_small_components` and `fix_non_manifold` are still stubs and do not modify the mesh. The optional JSON report records the statistics. Hole filling is `off` unless `--fill-holes` is set; the other two repairs are marked as stubs.

## Open surfaces

Some inputs, including intraoral scans, are open surfaces. Hole filling is intentionally conservative:

- only loops of at most `--fill-holes` edges are filled
- when the mesh has more than one boundary, the largest loop is kept (most edges, then the longer perimeter)
- a single loop within the threshold is filled, which closes a small hole in an otherwise closed surface
- loops that touch non-manifold vertices or edges are skipped
- the mesh is not forced watertight just because an outer boundary is the longest loop

`docs/hole-filling.md` describes the triangulation. A useful threshold for small holes is 32 boundary edges. Keep it below the outer boundary length of an open surface so a later run does not close that boundary.

## Design

All mesh code is hand-written: the half-edge data structure, STL and PLY reading and writing, and the repair algorithms. MeshReady depends only on the C++17 standard library. There is no third-party mesh library.

`docs/design.md` describes the half-edge model, how statistics are defined, and the repair behavior. `docs/hole-filling.md` describes small-hole filling.

## Build

Requirements: CMake 3.16 or newer, and a C++17 compiler.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cd build && ctest --output-on-failure
```

Warnings are errors (`-Wall -Wextra -Werror` on GCC and Clang, `/W4 /WX` on MSVC).

## Usage

```bash
meshready input.stl -o output.stl
meshready input.ply -o output.ply --ascii
meshready input.stl -o output.stl --report report.json
meshready input.stl -o output.stl --fill-holes 32 --report report.json
```

`--fill-holes` is off by default. `32` fills holes of up to 32 boundary edges and leaves longer boundaries unchanged.

Supported formats:

- STL, ASCII and binary
- PLY, ASCII and binary little-endian, with vertex `x`/`y`/`z` and face `vertex_indices`

Binary is the default output. `--ascii` writes the text variant. The format family follows the file extension (`.stl` or `.ply`).

STL has no vertex indices. On load, corners that share an exact position are welded so triangles become one connected mesh. PLY indices are kept as they are stored, including seams where two vertices share a position on purpose.

## Data

The repository contains only tiny synthetic meshes, under `data/synthetic/` and generated in the tests. Do not add real patient data, real scans, or third-party datasets with a non-commercial license or a license that forbids derivatives.

## License

MeshReady is released under the MIT license. See `LICENSE`.

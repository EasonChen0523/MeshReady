# MeshReady

MeshReady is a command-line tool for repairing triangle meshes stored as STL or PLY. It is a general-purpose mesh repair utility. Dental intraoral scans are one example of the meshes it is meant to handle.

## MVP

The repair pipeline is:

- fill small holes
- remove noise (small connected components)
- fix non-manifold edges
- write a repair report

This version loads a mesh, prints topology statistics, and writes the mesh back out. `fill_small_holes`, `remove_small_components`, and `fix_non_manifold` are present as stubs and do not modify the mesh yet. The optional JSON report records the statistics and marks those repairs as stubs.

## Open surfaces

Some inputs, including intraoral scans, are open surfaces. Hole filling is intentionally conservative:

- only small holes are filled
- the largest boundary loop is kept
- the mesh is never forced to be watertight

## Design

All mesh code is hand-written: the half-edge data structure, STL and PLY reading and writing, and the repair algorithms. MeshReady depends only on the C++17 standard library. There is no third-party mesh library.

`docs/design.md` describes the half-edge model, how statistics are defined, and the intended repair behavior.

## Build

Requirements: CMake 3.16 or newer, and a C++17 compiler.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cd build && ctest --output-on-failure
```

Warnings are enabled (`-Wall -Wextra` on GCC and Clang, `/W4` on MSVC).

## Usage

```bash
meshready input.stl -o output.stl
meshready input.ply -o output.ply --ascii
meshready input.stl -o output.stl --report report.json
```

Supported formats:

- STL, ASCII and binary
- PLY, ASCII and binary little-endian, with vertex `x`/`y`/`z` and face `vertex_indices`

Binary is the default output. `--ascii` writes the text variant. The format family follows the file extension (`.stl` or `.ply`).

STL has no vertex indices. On load, corners that share an exact position are welded so triangles become one connected mesh. PLY indices are kept as they are stored, including seams where two vertices share a position on purpose.

## Data

The repository contains only tiny synthetic meshes, under `data/synthetic/` and generated in the tests. Do not add real patient data, real scans, or third-party datasets with a non-commercial license or a license that forbids derivatives.

## License

MeshReady is released under the MIT license. See `LICENSE`.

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
meshready before.ply -o after.ply --fill-holes 32 --mark-added --ascii --report report.json
```

`--fill-holes` is off by default. `32` fills holes of up to 32 boundary edges and leaves longer boundaries unchanged.

`--mark-added` writes a per-face `uchar` property named `added` on PLY output. `0` is a face that was already in the input. `1` is a face appended by this run (hole filling appends faces). The property is omitted unless the flag is set, so default PLY output stays the same. STL has no per-face properties; `--mark-added` with an `.stl` output is an error and does not write the file.

Supported formats:

- STL, ASCII and binary
- PLY, ASCII and binary little-endian, with vertex `x`/`y`/`z` and face `vertex_indices`. With `--mark-added`, faces also have `property uchar added`.

Binary is the default output. `--ascii` writes the text variant. The format family follows the file extension (`.stl` or `.ply`).

STL has no vertex indices. On load, corners that share an exact position are welded so triangles become one connected mesh. PLY indices are kept as they are stored, including seams where two vertices share a position on purpose.

## Viewer

`viewer/` is a static page that shows a mesh before and after repair, with the cameras linked. It uses [three.js](https://github.com/mrdoob/three.js) 0.187.0 (MIT) for rendering and orbit controls, loaded from a pinned CDN URL in `viewer/index.html`. Mesh parsing is hand-written. The C++ tool does not link this library.

Mesh files and the optional JSON report are read in the browser. They are not uploaded.

Serve the folder over HTTP (ES modules do not load from a `file://` URL):

```bash
cd viewer
python3 -m http.server
```

Open the URL the server prints. Load demo shows a synthetic grid patch with two holes, the same patch after `--fill-holes 8 --mark-added`, and its JSON report. You can also drop or pick an STL or PLY file on each view, and drop a `--report` JSON file on the report panel.

Boundary edges are edges used by one triangle. Added faces are the ones whose PLY `added` value is non-zero, drawn in a separate color. STL cannot carry that property. Wireframe, flat shading, and fit-to-view are toggles. The page is meant for desktop Chrome and Firefox.

`.github/workflows/pages.yml` deploys `viewer/` on pushes to `main`. In the repository settings, set Pages → Build and deployment → Source to GitHub Actions before that workflow can publish.

![MeshReady viewer with the synthetic before and after meshes](viewer/demo/screenshot.png)

## Data

The repository contains only tiny synthetic meshes, under `data/synthetic/` and generated in the tests. Do not add real patient data, real scans, or third-party datasets with a non-commercial license or a license that forbids derivatives.

## License

MeshReady is released under the MIT license. See `LICENSE`.

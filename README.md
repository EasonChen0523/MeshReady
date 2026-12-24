# MeshReady

MeshReady is a command-line tool for repairing triangle meshes stored as STL or PLY. It is a general-purpose mesh repair utility. Dental intraoral scans are one example of the meshes it is meant to handle.

## MVP

The repair pipeline runs in this order:

- diagnose duplicate points (always, read-only)
- weld duplicate points (optional)
- remove noise (small connected components)
- fix non-manifold edges
- fill small holes
- write a repair report

This version loads a mesh, can weld duplicate points, remove small components, fix non-manifold edges, and fill small holes, prints topology statistics for the mesh it writes, and writes that mesh. The optional JSON report records the statistics (including `boundary_edges` and `closed_shell`), a `checklist` section with the same counts and duplicate-point diagnosis before and after repair, a `diagnosis` section describing the input mesh as loaded, and, for each repair pass, whether it was `off` or `applied` with its result counts. Welding is `off` unless `--weld-duplicates` is set, component removal is `off` unless `--remove-small-components` is set, non-manifold repair is `off` unless `--fix-non-manifold` is set, and hole filling is `off` unless `--fill-holes` is set. The WebAssembly viewer differs from the CLI defaults: it always fills holes and always writes the `added` property, with optional weld-duplicate-points, remove-floating and fix-non-manifold checkboxes, and its output is always binary PLY with float32 coordinates (see "In-browser repair build").

Output is written atomically: the mesh and the report are each written to a temporary file in the same directory and renamed over the destination, so a failure leaves the previous file untouched. The output and report paths must differ from the input path (and from each other), and both parent directories must exist; the tool refuses to run otherwise, before reading or repairing anything.

## Open surfaces

Some inputs, including intraoral scans, are open surfaces. Hole filling is intentionally conservative:

- only loops of at most `--fill-holes` edges are filled
- each separate piece (faces joined by shared edges) keeps its outer boundary, whatever its edge count
- a piece that is closed apart from its holes has no outer boundary, so all of its holes can be filled. A piece counts as closed when its largest opening is at most a quarter of the area of the rest of the piece
- `--fill-all-boundaries` turns this off and fills outer boundaries too, up to the same edge limit
- loops that touch non-manifold vertices or edges are skipped

The report field `outer_boundaries_kept` counts the loops left open as outer boundaries. `largest_boundary_preserved` means the largest loop is still present in the mesh after repair, not necessarily that it was deliberately preserved: it is also true when the largest loop was skipped for exceeding the `--fill-holes` threshold, and false when there were no boundary loops (or when the largest loop itself was filled).

`docs/hole-filling.md` describes the triangulation. A useful threshold for the small holes of an intraoral scan is 128 boundary edges (the viewer default); in one intraoral scan tested, interior holes were 14 to 81 edges long, so 32 skipped most of them. The maximum accepted value is 512 boundary edges.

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

CI (`.github/workflows/build.yml`) builds and tests in Release, runs the same test suite under AddressSanitizer and UndefinedBehaviorSanitizer, and builds the WebAssembly module and runs its smoke test and the viewer's. The actions named in the workflows are pinned by commit SHA. The suite includes seeded property tests over degenerate, non-finite, truncated and corrupted input; `fuzz/README.md` describes them and lists the known problems they found. libFuzzer targets for the STL/PLY parsers and the whole repair pipeline are available behind `-DMESHREADY_FUZZ=ON` (Clang only; see `fuzz/README.md`); they are not built by default and CI does not run them yet. Coverage reporting is deferred for now.

## Usage

```bash
meshready input.stl -o output.stl
meshready input.ply -o output.ply --ascii
meshready input.stl -o output.stl --report report.json
meshready input.stl -o output.stl --fill-holes 32 --report report.json
meshready input.ply -o output.ply --weld-duplicates --report report.json
meshready input.ply -o output.ply --remove-small-components 2 --report report.json
meshready before.ply -o after.ply --fill-holes 32 --mark-added --ascii --report report.json
meshready input.ply -o output.ply --double
meshready --version
```

Duplicate points are always diagnosed, whether or not they are welded: the CLI prints `duplicate_points_exact_groups` / `duplicate_points_exact_vertices` (positions shared by two or more vertices, and the redundant vertices beyond the first at each) and the `near` equivalents for vertices within epsilon of a distinct position, and the JSON report records them under `diagnosis.duplicate_points` with the epsilon used. Diagnosis describes the mesh as loaded and never modifies it. STL import already welds exact positions, so STL input normally reports zero exact duplicates while near-duplicates are still reported; PLY indices are kept as stored, so PLY seams and duplicated scan points show up in the diagnosis.

`--weld-duplicates [epsilon]` merges vertices that share a position or lie within `epsilon` mesh units of each other, before the other repairs, and drops faces the weld collapses. It then drops repeated faces (same three vertices, same facing), reported as `duplicate_faces_removed`, so two copies of one surface become one instead of leaving every edge non-manifold. Two faces on the same vertices with opposite facing are both kept and counted as `opposite_face_pairs_kept`: they are the two sides of a thin sheet or the wall between two touching solids, and the tool cannot tell which side to keep. The epsilon defaults to `0.0001` (0.1 micrometres if the mesh is in millimetres, as intraoral scans normally are: far below scan accuracy, above float32 quantization at scan coordinates); `0` merges exact duplicates only, and a larger value such as `0.001` also closes small scanner-stitching gaps. Each cluster keeps its lowest-index vertex position. Welding is off by default because duplicated vertices are sometimes intentional: a PLY seam keeps two vertices at one position for UV or normal splits, and welding destroys that split. Only weld when the duplicates are scan noise.

The epsilon is in the units of the file, and the default assumes millimetres. The tool compares it with the median edge length (`median_edge_length`, zero-length edges left out) and records the result as `duplicate_points_epsilon_check` on stdout and `epsilon_check` in the report:

- `ok`: at most a tenth of the median edge length
- `large`: above a tenth. The tool warns and continues
- `too_large`: above half. `--weld-duplicates` stops with an error and writes nothing, because it would merge ordinary neighbors; a grid with 0.05 mm spacing stored in metres used to collapse to a single vertex. Pass a smaller epsilon, or `0` for exact duplicates only. Without `--weld-duplicates` this is only a warning that the near-duplicate counts are not meaningful

A mesh without edges (a point cloud) is always `ok`.

`--fill-holes` is off by default. `128` fills holes of up to 128 boundary edges and leaves longer boundaries unchanged. Rim faces folded sharply back over their neighbor (more than 135 degrees between normals) are removed from the holes that get filled, and reported as `rim_spike_faces_removed`; flat slivers stay; see `docs/hole-filling.md`.

`--remove-small-components <n>` removes every connected component with fewer than `n` faces. `1` or less removes nothing. With `--keep-largest` it keeps only the largest component instead (ties go to the lowest face index) and the `<n>` value is ignored. Removal runs before hole filling.

`--fix-non-manifold` splits vertices along non-manifold edges and at pinched vertices. Use PLY output with it. STL stores no shared vertices, and loading an STL joins equal positions, so the split copies become one vertex again and the non-manifold edges come back. With `.stl` output the tool still writes the file, because holes that the split made fillable stay filled, but it prints a warning and reports `non_manifold_edges_on_reload`, counted by loading the file it wrote. `non_manifold_edges` describes the mesh before writing.

`--mark-added` writes a per-face `uchar` property named `added` on PLY output. `0` is a face that was already in the input and survived component removal. `1` is a face appended by this run (hole filling appends faces). The property is omitted unless the flag is set, so default PLY output stays the same. STL has no per-face properties; `--mark-added` with an `.stl` output is an error and does not write the file.

Supported formats:

- STL, ASCII and binary
- PLY, ASCII and binary little-endian, with vertex `x`/`y`/`z` and face `vertex_indices`. With `--mark-added`, faces also have `property uchar added`.

Binary is the default output. `--ascii` writes the text variant. The format family follows the file extension (`.stl` or `.ply`).

**Binary output stores coordinates as float32** (binary STL always, binary PLY by default), while coordinates are held internally as double and ASCII output keeps full double precision. Writing a double-precision PLY input (vertex `x`/`y`/`z` declared `double`) to binary float32 output therefore downcasts every coordinate from double to float32; the tool prints a warning on stderr when that happens. To keep full precision, use `--double` for binary PLY output (it writes `double` vertex coordinates instead of float32), or `--ascii` for either format. `--double` is binary-PLY only: combining it with `--ascii` or with an `.stl` output is an error. Reading a binary PLY whose `x`/`y`/`z` properties are `double` is supported, and `--double` round-trips it without loss.

A flag value that starts with `-` is treated as a missing value, so a path that starts with a dash must be written with a leading `./` (for example `./-input.stl`).

STL has no vertex indices. On load, corners that share an exact position are welded so triangles become one connected mesh. PLY indices are kept as they are stored, including seams where two vertices share a position on purpose; `--weld-duplicates` merges those only when asked.

## Viewer

`viewer/` is a static page that shows a mesh before and after repair, with the cameras linked. It uses [three.js](https://github.com/mrdoob/three.js) 0.187.0 (MIT) for rendering and orbit controls, vendored under `viewer/vendor/` (unmodified except one import path in `OrbitControls.js`) so the page loads no JavaScript from a third party; `viewer/index.html` also sets a Content-Security-Policy that only allows this page's own files. Mesh parsing is hand-written. The C++ tool does not link this library.

Mesh files and the optional JSON report are read in the browser. They are not uploaded.

Serve the folder over HTTP (ES modules do not load from a `file://` URL):

```bash
cd viewer
python3 -m http.server
```

Open the URL the server prints. Load demo shows a synthetic grid patch with two holes, the same patch after `--fill-holes 8 --mark-added`, and its JSON report. You can also drop or pick an STL or PLY file on each view, and drop a `--report` JSON file on the report panel.

Problem edges are colored in both views, with a legend in the toolbar: boundary/open edges (used by one triangle) are red, and non-manifold edges (shared by three or more triangles, or two triangles in the same direction) are pink/magenta, both depth-tested with vertex markers. Drawn segments are capped at 200,000 per kind (`kMaxProblemEdgeSegments` in C++, `MAX_PROBLEM_EDGE_SEGMENTS` in `viewer/js/parse.js`); the counts in the pane summaries and the report stay exact, and a truncated drawing is noted in the summary. Added faces are the ones whose PLY `added` value is non-zero, drawn in a separate color. STL cannot carry that property. Wireframe, flat shading, and fit-to-view are toggles. The page is meant for desktop Chrome and Firefox.

Repair runs on the Before mesh. Set the max hole boundary (default 128), optionally tick Weld duplicate points (merge vertices within the Weld epsilon, 0.0001 units unless you change it, before the other repairs; off by default because PLY seams duplicate vertices on purpose), Remove floating (keep only the largest component) and/or Fix non-manifold (split vertices along non-manifold edges before filling), and click Repair. The report panel shows a before/after health-check table (vertices, faces, boundary loops and edges, non-manifold edges, exact/near duplicate points, components, each with a pass/warn status) and a **Closed shell: yes/no** line. Closed shell means the output has faces, no boundary loops and no non-manifold edges; an open intraoral scan is expected to report "no", because the largest true boundary is preserved on purpose and is not by itself a defect, so remaining boundary rows read "open, expected" rather than as failures. The duplicate-point diagnosis of the input is always shown too. Unlike the CLI, where every repair pass is off unless its flag is set, the viewer always fills holes and always marks added faces; see "In-browser repair build" for the exact differences. The result is shown in After with added faces highlighted, the report panel is filled, and the elapsed time is shown in milliseconds. Download repaired PLY and Download report.json save those two files. The work runs in a Web Worker, and Cancel repair stops it by terminating the worker and starting fresh on the next repair. Choose mesh on Before, After, and the report panel still loads files you already have. If `viewer/wasm/meshready.js` is missing, the page says so and the manual viewer still works.

`.github/workflows/pages.yml` builds that module and deploys `viewer/` on pushes to `main`. In the repository settings, set Pages → Build and deployment → Source to GitHub Actions before that workflow can publish.

## In-browser repair build

The WebAssembly module is not committed. CI uses Emscripten 7.0.4. Locally, install that SDK and activate it (`source emsdk_env.sh`), then:

```bash
./scripts/build_wasm.sh
node scripts/wasm_smoke.mjs
cd viewer && python3 -m http.server
```

`scripts/build_wasm.sh` configures a Release build with `emcmake` and copies `meshready.js` and `meshready.wasm` into `viewer/wasm/`. The smoke script repairs the synthetic demo patch and a one-triangle STL in Node.

The binding is `wasm/meshready_wasm.cpp`. It calls the core library: load the bytes, repair, and write the result plus the same JSON report as `--report`. Its behavior differs from the CLI defaults in fixed ways:

- Hole filling always runs (the CLI's `--fill-holes` is off unless set), using the viewer's max-hole-boundary value.
- The per-face `added` property is always written (the CLI writes it only with `--mark-added`).
- Weld duplicate points is optional: when ticked, vertices within the Weld epsilon field (default 0.0001 units) merge before the other passes (the CLI's `--weld-duplicates <epsilon>`), and an epsilon too large for the mesh is an error; when unticked, no welding runs and the report says `"off"` for it. The duplicate-point diagnosis always runs, with the epsilon from that field, and is recorded either way.
- Remove floating is optional: when ticked, only the largest component is kept before filling (the CLI equivalent is `--remove-small-components <n> --keep-largest`); when unticked, no component removal runs and the report says `"off"` for it.
- Fix non-manifold is optional: when ticked, vertices are split along non-manifold edges before filling (the CLI's `--fix-non-manifold`); when unticked, the report says `"off"` for it.
- Output is always binary little-endian PLY with float32 coordinates. There is no ASCII or `--double` option in the browser, so repairing a double-precision PLY input in the viewer downcasts coordinates to float32; use the CLI with `--double` or `--ascii` to keep full precision.

When several checkboxes are ticked, the passes run in the CLI's order: weld duplicate points, remove floating, fix non-manifold, then fill holes.

Repair is single-threaded. The worker keeps the page responsive while it runs. A synthetic grid of 116,281 vertices and 231,198 triangles, stored as binary STL with one small interior hole, repaired in about half a second in Node and in well under a second in a desktop browser, including drawing the result. Loading a file into Before parses it in a separate worker, so the page stays responsive, and building the on-screen buffers can pause the view briefly when the result arrives. Files over 100 MB ask for confirmation before loading, and in-browser repair refuses them outright with a clear error (use the command-line tool for those). The module can grow its memory up to 2 GB. Hole filling is cubic in the boundary length, so keep the max near 128 unless a hole is actually that long. The maximum accepted value is 512, and loops longer than that are skipped. A threshold large enough to cover a long outer boundary is much slower, and it can also close that boundary on a later run. The module needs a normal HTTP server; opening `index.html` as a `file://` URL does not load it.

![MeshReady viewer with the synthetic before and after meshes](viewer/demo/screenshot.png)

## Data

The repository contains only tiny synthetic meshes, under `data/synthetic/` and generated in the tests. Do not add real patient data, real scans, or third-party datasets with a non-commercial license or a license that forbids derivatives.

## License

MeshReady is released under the MIT license. See `LICENSE`.

# MeshReady

MeshReady is a command-line tool for repairing triangle meshes stored as STL or PLY. It is a general-purpose mesh repair utility. Dental intraoral scans are one example of the meshes it is meant to handle.

## Quick start

### Command line

You need CMake 3.16 or newer and a C++17 compiler. There are no other dependencies.

```bash
git clone https://github.com/EasonChen0523/MeshReady.git
cd MeshReady
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/meshready viewer/demo/before.ply -o repaired.ply --fill-holes 128 --report report.json
```

(Visual Studio generators put the program in `build/Release/` and need `cmake --build build --config Release`.)

The input is a small synthetic patch with two holes. The output includes these lines:

```text
faces: 60
boundary_loops: 1
closed_shell: no
holes_filled: 2
faces_added: 3
outer_boundaries_kept: 1
```

`closed_shell: no` is correct here: the patch is an open surface, and its outer edge is left open on purpose.

Every repair is off unless you ask for it. To inspect a mesh, run the tool without repair flags; it prints the counts and writes an unrepaired copy. For a scan in millimetres, a full run looks like this:

```bash
./build/meshready scan.stl -o repaired.ply \
  --weld-duplicates --remove-small-components 100 --fix-non-manifold \
  --fill-holes 128 --mark-added --report report.json
```

The `100` is only an example: it deletes every separate piece with fewer than 100 faces. Read [Known limitations](#known-limitations) before using these flags on real data, and prefer `.ply` output.

### Browser viewer (WebAssembly)

Hosted: <https://easonchen0523.github.io/MeshReady/>. Files are read and repaired in the browser and are not uploaded.

To run it locally, install and activate [Emscripten](https://emscripten.org/docs/getting_started/downloads.html) 7.0.4 (`source emsdk_env.sh`), then:

```bash
./scripts/build_wasm.sh
cd viewer && python3 -m http.server
```

Open <http://localhost:8000/>, then:

1. Click **Try the demo** (or choose an STL or PLY file; see the [file-loading problem](#opening-a-file-in-the-viewer-can-fail) first).
2. Read the counts under **Diagnosis**.
3. Click **Repair**. Holes of up to 128 boundary edges are filled; the other repairs are under **Advanced options**.
4. Drag the slider to compare before and after, then use **Download repaired PLY** and **Download report.json**.

The demo goes from 57 to 60 faces and from 3 boundary loops to 1, the same as the command line.

## Before and after

These are the synthetic meshes used by the test suite, not scans. Run any row with `./build/meshready <input> -o out.ply <flags>`. The named test checks the main result of each row; the remaining counts were read from the tool's output for the same file.

| Input | Flags | Before | After | Checked by |
| --- | --- | --- | --- | --- |
| `viewer/demo/before.ply`: patch with two holes | `--fill-holes 8` | 57 faces, 3 loops, 29 boundary edges | 60 faces, 1 loop, 22 boundary edges | `scripts/wasm_smoke.mjs` |
| `data/synthetic/rim_spike.ply`: hole with a folded triangle on its rim | `--fill-holes 128` | 65 faces, 2 loops | 70 faces, 1 loop (1 spike removed, 6 faces added) | `scripts/wasm_smoke.mjs` |
| `data/synthetic/ring_coarse_rim.ply`: 32-edge hole inside an 8-edge rim | `--fill-holes 128` | 40 faces, 2 loops | 70 faces, 1 loop (the 8-edge rim stays open) | `cli_fill_hole_longer_than_rim` |
| `data/synthetic/duplicate_points.ply`: square split along a seam | `--weld-duplicates` | 6 vertices, 2 components | 4 vertices, 1 component | `cli_weld_duplicates_seam` |
| `data/synthetic/coincident_tetrahedra.ply`: the same solid stored twice | `--weld-duplicates --fix-non-manifold` | 8 vertices, 8 faces, 2 components | 4 vertices, 4 faces, 1 component | `cli_weld_coincident_tetrahedra` |
| `data/synthetic/nonmanifold_fan.stl`: three triangles on one edge | `--fix-non-manifold` | 5 vertices, 1 non-manifold edge, 1 component | 9 vertices, 0 non-manifold edges, 3 components | `cli_fix_non_manifold_reload` |
| `data/synthetic/open_island.ply`: two separate open pieces | `--fill-holes 128` | 20 faces, 2 loops | unchanged: both loops are outer boundaries | `cli_fill_keeps_open_pieces` |

The fan row shows what `--fix-non-manifold` does and does not do. It splits the shared edge so that each edge has at most two faces, which here leaves three loose triangles. It does not decide which faces belong together.

![MeshReady viewer comparing the synthetic demo patch before and after repair](viewer/demo/screenshot.png)

## Known limitations

### The rim of a deep cup can be capped

Hole filling decides from shape alone whether an opening is a hole or the intended edge of an open surface. If closing the largest opening would take at most a quarter of the area of the rest of the piece, the piece counts as closed and that opening is filled. A straight-sided cup with a flat bottom crosses that line at a depth of about 1.5 times its radius, so a deep open part can get a lid it should not have.

Cups with a radius of 1 and a 24-edge rim, run with `--fill-holes 128`:

| Depth | Result |
| --- | --- |
| 1.0 | rim kept open |
| 1.4 | rim kept open |
| 1.6 | rim capped with 22 faces |
| 2.0 | rim capped with 22 faces |

These cups were made for this table and are not in the test suite. The suite checks the same rule on open spheres, on both sides of the limit (`test_lone_loop_is_judged_by_its_opening`).

The tool gives no warning when this happens, and it reports `closed_shell: yes`. The viewer behaves the same way at its default of 128. To avoid it, set the limit below the number of edges in the rim: `--fill-holes 23` leaves the cups above open. Holes with as many edges as the rim or more then stay open too. Use `--mark-added` to see which faces were added.

### STL output undoes the non-manifold repair

STL stores no shared vertices, so loading an STL joins points at equal positions. That rejoins the vertices `--fix-non-manifold` split. For `nonmanifold_fan.stl`:

| Output | Non-manifold edges after repair | After loading the written file |
| --- | --- | --- |
| `.ply` | 0 | 0 |
| `.stl` | 0 | 1 |

With `.stl` output the tool prints a warning and reports `non_manifold_edges_on_reload`. **Write PLY to keep the fix**, and note that converting that PLY to STL later loses it again. Other programs that join equal positions, and `--weld-duplicates` on a later run, undo it as well.

### The weld epsilon has no unit

STL and PLY files do not say which unit they use. The default `--weld-duplicates` epsilon of `0.0001` is in file units and assumes millimetres, where it means 0.1 micrometres. In a file in metres it means 0.1 mm.

The tool compares epsilon with the median edge length, which catches the worst case but does not detect the unit:

| Median edge | Epsilon check | `--weld-duplicates` |
| --- | --- | --- |
| 0.05 mm, stored in millimetres (`0.05`) | `ok` | runs, merges nothing |
| 0.05 mm, stored in metres (`0.00005`) | `too_large` | refuses and writes nothing |
| 2 mm, stored in metres (`0.002`) | `ok` | runs, and **merges points up to 0.1 mm apart** |

The first two rows are checked by `test_duplicates`; the third was measured for this table. For a file that is not in millimetres, pass an epsilon converted to its unit (`1e-7` for metres), or `0` to merge exact duplicates only. Welding also chains: points that are each within epsilon of the next all merge, even if the first and last are further apart.

### Opening a file in the viewer can fail

In Chromium, a file opened in the viewer can stay on "Parsing…" or show "Parsing stopped", and **Repair** may then run on the mesh that was loaded before it. The page can send the file to its parsing worker before that worker is ready, and the message is lost. Before you press **Repair**, check that the status line says "Loaded" with your file name. If it does not, use the command line. The command line is not affected.

### Other limits

- A hole patch is refined and faired so that it follows the surface around it, but only when that lowers its sharpest bend and the result passes the patch checks; otherwise it stays a flat lid of rim vertices (see `docs/hole-filling.md`). A rim vertex that sticks far out of the surface still leaves a sharp bend, because rim vertices never move. Small flaps of one to three faces that stand up or fold back at a hole are taken off when the patch then bends clearly less; the same goes for faces along a fold of more than 150 degrees within two rings of the rim, at most 64 per hole. These are the ways besides rim spikes and thin edge strips in which hole filling removes old faces.
- Loops of more than 512 edges, and loops that touch non-manifold geometry, are never filled.
- `closed_shell: yes` means no boundary loops and no non-manifold edges. The tool does not check for self-intersections or overlapping solids: the two coincident tetrahedra above report `yes` before repair.
- Binary output stores float32 coordinates unless `--double` is set for PLY.
- In-browser repair refuses files over 100 MB.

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

`--fill-holes` is off by default. `128` fills holes of up to 128 boundary edges and leaves longer boundaries unchanged. Rim faces folded sharply back over their neighbor (more than 135 degrees between normals) are removed from the holes that get filled, and reported as `rim_spike_faces_removed`; flat slivers stay. Small flaps of one to three faces that bend more than 90 degrees from the surface on every side are removed when the patch then bends at least 10 degrees less, reported as `rim_flaps_removed` and `rim_flap_faces_removed`; faces along a rim that folds back more than 150 degrees go the same way, reported as `rim_folds_removed` and `rim_fold_faces_removed`. `hole_diagnosis` lists, for each hole, which patch was used, its bends and the old faces around the rim (the viewer's Hole diagnosis has a Copy button for it). A hole that still cannot be triangulated, and is cut off from the outer edge only by a thin strip of at most three rows of faces, is opened into the outer edge by removing that strip; this is reported as `edge_strips_removed`, `edge_strip_faces_removed` and `edge_strips` (where each strip was). See `docs/hole-filling.md`.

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

`viewer/` is a static page that shows a mesh before and after repair in one area, with a slider between them and the cameras linked. It uses [three.js](https://github.com/mrdoob/three.js) 0.187.0 (MIT) for rendering and orbit controls, vendored under `viewer/vendor/` (unmodified except one import path in `OrbitControls.js`) so the page loads no JavaScript from a third party; `viewer/index.html` also sets a Content-Security-Policy that only allows this page's own files. Mesh parsing is hand-written. The C++ tool does not link this library.

Mesh files and the optional JSON report are read in the browser. They are not uploaded.

Serve the folder over HTTP (ES modules do not load from a `file://` URL):

```bash
cd viewer
python3 -m http.server
```

Open the URL the server prints. Try the demo loads a synthetic grid patch with two holes (`viewer/demo/before.ply`). `viewer/demo/after.ply` and `viewer/demo/report.json` are the command-line result for the same patch with `--fill-holes 8 --mark-added --ascii`. You can also drop or choose your own STL or PLY file. To compare files you already have, load an "after" mesh and a `--report` JSON file under Advanced options.

Problem edges are colored in both views, with a legend beside the mesh: boundary/open edges (used by one triangle) are red, and non-manifold edges (shared by three or more triangles, or two triangles in the same direction) are pink/magenta, both depth-tested with vertex markers. Drawn segments are capped at 200,000 per kind (`kMaxProblemEdgeSegments` in C++, `MAX_PROBLEM_EDGE_SEGMENTS` in `viewer/js/parse.js`); the counts in the pane summaries and the report stay exact, and a truncated drawing is noted in the summary. Added faces are the ones whose PLY `added` value is non-zero, drawn in a separate color. STL cannot carry that property. Wireframe, flat shading, and fit-to-view are toggles. The page is meant for desktop Chrome and Firefox.

Repair runs on the Before mesh. Set the max hole boundary (default 128), optionally tick Weld duplicate points (merge vertices within the Weld epsilon, 0.0001 units unless you change it, before the other repairs; off by default because PLY seams duplicate vertices on purpose), Remove floating (keep only the largest component) and/or Fix non-manifold (split vertices along non-manifold edges before filling), and click Repair. The report panel shows a before/after health-check table (vertices, faces, boundary loops and edges, non-manifold edges, exact/near duplicate points, components, each with a pass/warn status) and a **Closed shell: yes/no** line. Closed shell means the output has faces, no boundary loops and no non-manifold edges; an open intraoral scan is expected to report "no", because the largest true boundary is preserved on purpose and is not by itself a defect, so remaining boundary rows read "open, expected" rather than as failures. The duplicate-point diagnosis of the input is always shown too. Unlike the CLI, where every repair pass is off unless its flag is set, the viewer always fills holes and always marks added faces; see "In-browser repair build" for the exact differences. The result is shown in After with added faces highlighted, the report panel is filled, and the elapsed time is shown in milliseconds. Download repaired PLY and Download report.json save those two files. The work runs in a Web Worker, and Cancel repair stops it by terminating the worker and starting fresh on the next repair. If `viewer/wasm/meshready.js` is missing, the page says so and the manual viewer still works.

Floating pieces (every separate component except the largest, the one Remove floating keeps) are drawn teal, with fixed-size dots at their corners so a sub-millimetre fragment stays visible from any distance. Step 2 lists each piece with its face count, rim edges, bounding-box size and centre in the file's units; Show zooms both views to it and outlines it in blue (Fit clears the outline). A floating piece's open rim is its outer boundary, so the Holes card leaves it out, as the repair does. After repair, step 4 lists the filled patches (added faces grouped per hole, amber with dots) the same way, with each patch's sharpest bend against the old faces around it (Bend at rim) and between its own faces (Bend inside), in degrees from 0 (flat) to 180 (folded back), and under them the holes left open: each loop that is not its piece's outer boundary, with its edge count, the reason from the repair report, size and centre, and a Show button. A hole's red edge points are hidden when another part of the mesh is in front of them, so Show is the reliable way to find one. Faces that use one vertex twice (degenerate) are dropped when the file is read, as the C++ loader does: step 2 counts them on a Degenerate card and leaves them out of the other counts, and step 4 shows them as Degenerate removed, with Faces before being the file's count. Step 2 counts exact duplicate points only; near duplicates within the weld epsilon appear after Repair.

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

## Data

The repository contains only tiny synthetic meshes, under `data/synthetic/` and generated in the tests. Do not add real patient data, real scans, or third-party datasets with a non-commercial license or a license that forbids derivatives.

## License

MeshReady is released under the MIT license. See `LICENSE`.

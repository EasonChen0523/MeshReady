# Design

MeshReady repairs triangle meshes from STL and PLY files. This document describes what is implemented, how the topology queries are defined, and what the remaining repair stub is meant to become.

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

Duplicate-point diagnosis and welding, hole filling, component removal, and non-manifold repair are implemented. See `docs/hole-filling.md`.

There is no third-party mesh library. The half-edge structure, the file parsers, and the repair code use only the C++17 standard library.

`wasm/meshready_wasm.cpp` is an optional Emscripten binding, compiled only when `MESHREADY_WASM` is on. It calls the same core library as the CLI (`load_mesh_bytes`, the repair passes, `write_mesh_bytes`) and returns the same JSON report, but its defaults differ from the CLI's in fixed ways:

| Behavior | CLI | WASM viewer |
| --- | --- | --- |
| Hole filling | off unless `--fill-holes <n>` | always runs, with the viewer's max hole boundary |
| Filling outer boundaries | only with `--fill-all-boundaries` | never |
| `added` face property | only with `--mark-added` (PLY only) | always written |
| Duplicate-point diagnosis | always, read-only, in stdout and the report | always, in the report |
| Duplicate-point welding | off unless `--weld-duplicates [epsilon]` | optional Weld duplicate points checkbox, with a Weld epsilon field (default 1e-4) |
| Component removal | off unless `--remove-small-components <n>` | optional Remove floating checkbox (keep only the largest component) |
| Non-manifold repair | off unless `--fix-non-manifold` | optional Fix non-manifold checkbox |
| Output format | `.stl`/`.ply`, binary or `--ascii`, `--double` for binary PLY | always binary little-endian PLY, float32 coordinates |

So a viewer repair is equivalent to the CLI pipeline with `--fill-holes` and `--mark-added` always on, `--weld-duplicates`, `--remove-small-components <n> --keep-largest` and `--fix-non-manifold` following their checkboxes, and binary PLY output; the passes run in the same weld, remove, fix, fill order, and the JSON report says `"off"` for a checkbox pass that is unticked. There is no ASCII or `--double` output in the browser, so a double-precision PLY input repaired in the viewer is downcast to float32. The core sources do not include Emscripten headers. Built `.wasm` files are not committed.

The viewer keeps large files off the main thread: `viewer/js/parse-worker.js` parses STL/PLY and computes boundary edges in a worker, and `viewer/js/repair-worker.js` runs the WebAssembly repair in another one. Both sides enforce the same 100 MB input limit (`MAX_MESH_BYTES` in `viewer/js/parse.js`, `kMaxInputBytes` in `wasm/meshready_wasm.cpp`): a file over the limit asks for confirmation before loading and is refused by in-browser repair. Cancelling a repair terminates the repair worker and a fresh one is created on the next run, because a running `repairMesh()` call cannot process a cancel message. three.js 0.187.0 is vendored under `viewer/vendor/` and `viewer/index.html` sets a same-origin Content-Security-Policy, so the viewer loads no JavaScript from a third party; the Pages workflow needs no extra step because the vendored files are committed with the rest of `viewer/`.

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

Binary STL is recognized by size first: an 80-byte header, a little-endian triangle count, and exactly that many 50-byte triangle records. A binary header that happens to contain ASCII keywords such as `solid` or `facet` still parses as binary when the size matches. STL ASCII is the fallback for text files starting with `solid` (any case). Truncated records and trailing bytes after the declared triangles are errors. Normals in the file are ignored. The writer emits a zero normal.

PLY reading follows the header. Vertex properties other than `x`, `y`, and `z` are skipped, and a duplicated `x`, `y`, or `z` property is an error. Face vertex indices are the `vertex_indices` or `vertex_index` list, or the only list property on the face. Faces that are not triangles are rejected. `binary_big_endian` is rejected. Elements other than `vertex` and `face` are skipped when their properties are fixed-size scalars, so files with an `edge` element still load; an unknown element with a list property is rejected, since its body cannot be skipped reliably. A body that is shorter than the header counts, or has trailing bytes or tokens after them, is an error.

Coordinates are `double` internally. The ASCII PLY writer stores them as `double` text so a round-trip keeps the full value. Binary output stores float32 coordinates by default: binary STL always, and binary PLY unless `--double` is given, which writes binary PLY with `double` (`float64`) vertex coordinates (`MeshFormat::PlyBinaryLittleEndianDouble`). `--double` is binary-PLY only; combining it with `--ascii` or an `.stl` output is an error. A PLY input whose `x`/`y`/`z` properties are all `double` (ASCII or binary) is a double-precision input (`LoadedMesh::double_precision_input`); writing it to binary float32 output downcasts every coordinate, so the CLI warns on stderr and suggests `--double` (PLY) or `--ascii`. Writing a soup with a non-finite coordinate or a face with a repeated vertex index is rejected in every format.

`--mark-added` adds a per-face `property uchar added` to PLY output. The value is 0 for a face that was already loaded and survived component removal, and 1 for a face appended by repair. The CLI and the WASM entry point both get the flags from `added_face_flags()`, which marks the last `faces_added` faces of the filled mesh. A face count taken before filling is not usable for this, because rim spike removal deletes faces at the start of that pass. The property is omitted unless the flag is set, and STL output never includes it (`--mark-added` with an `.stl` path is an error). On read, an integer face scalar named `added` is stored in `TriangleSoup::face_added`. A float or list with that name is skipped, the same as any other extra face field. The half-edge mesh does not keep the flags; `to_soup()` leaves `face_added` empty.

## Repair policy

Hole filling is for open surfaces. Intraoral scans are one example: the scan is not a closed solid, and the outer silhouette is a real boundary. The algorithm is in `docs/hole-filling.md`.

- Fill a boundary loop only when its edge count is at most `max_boundary_edges`.
- Keep the outer boundary of every connected component unfilled, unless `--fill-all-boundaries` is given.
- A component whose largest opening is at most a quarter of the area of the rest is closed apart from its holes; all of its loops are holes.
- Skip loops that touch a non-manifold edge or vertex.
- Do not add faces merely to force every open surface to be watertight.

The report field `largest_boundary_preserved` means the largest loop is still present in the mesh after repair, not necessarily that it was deliberately preserved: it is also true when the largest loop was skipped for exceeding `max_boundary_edges` (or another skip reason), and false when there were no boundary loops or when the largest loop itself was filled. The name is kept for compatibility; see `docs/hole-filling.md`.

The triangulation is a minimum-area, dihedral-weighted dynamic program in the style of Liepa 2003, with a fan when that program cannot cover the polygon, and a second, clean-checked attempt without the polygon's average normal when the loop folds over itself (see `docs/hole-filling.md`). The patch is then refined and faired (Liepa's density test, umbrella operator applied twice) when that lowers its sharpest bend and passes the same clean check.

Repairs run in this order: `weld_duplicate_points`, then `remove_small_components`, then `fix_non_manifold`, then `fill_small_holes` — merge duplicated points first so later passes see the welded topology, clear noise next, repair topology, fill holes last. The CLI flags are `--weld-duplicates [epsilon]`, `--remove-small-components <min_faces>` (with an optional `--keep-largest` modifier), `--fix-non-manifold`, and `--fill-holes <max_boundary_edges>`.

Duplicate-point diagnosis (`diagnose_duplicate_points`) always runs on the mesh as loaded and is read-only: it counts exact-duplicate groups and redundant vertices, plus near-duplicate groups and the additional vertices an epsilon weld would merge, using a spatial hash grid. Copies of one position are collapsed before the grid search, and points in the same subcell (diagonal below epsilon) are joined without comparing them, so neither many copies of one point nor many distinct points within one epsilon make it quadratic. STL import already welds exact positions, so STL input normally diagnoses zero exact duplicates; PLY seams show up. Welding (`weld_duplicate_points`) is opt-in because PLY seams duplicate vertices intentionally for UV or normal splits. Clusters are transitive (chaining): a chain of within-epsilon steps merges into one cluster whose representative keeps the lowest-index vertex position, so a large epsilon can collapse a thin feature through a chain. Faces collapsed to a repeated corner are dropped. The default epsilon is 1e-4 mesh units (0.1 micrometres in millimetres).

The file does not say which unit it uses, so epsilon is checked against the median length of the nonzero face edges (`check_duplicate_epsilon`). Above 0.1 of the median the result is `large` and the tools warn; above 0.5 it is `too_large` and `weld_duplicate_points` throws, because chains of ordinary neighbors would merge. The median ignores a minority of slivers and stray long edges. The diagnosis still runs with any epsilon and carries the check result.

After welding, faces with the same three vertices are compared by facing (cyclic vertex order):

- **Same facing**: a repeat. The first face stays, the rest are dropped and counted in `duplicate_faces_removed`. Without this, welding two coincident tetrahedra leaves 6 edges with four faces each, and `fix_non_manifold` then splits the result into 8 loose triangles.
- **Opposite facing**: not a repeat. One face of each facing stays, counted in `opposite_face_pairs_kept`. Such a pair is the two sides of a thin sheet or the wall between two touching solids. Keeping one side would choose a facing arbitrarily, and deleting both would delete the sheet. The wall of two touching solids therefore still has non-manifold edges after welding, and `fix_non_manifold` separates it from both solids as loose triangles.

This also drops repeats that were in the input before welding, so an STL (whose points are joined on load) and a PLY of the same surface give the same result. Without `--weld-duplicates` no face is dropped.

The CLI validates its outputs before loading or repairing anything: the output and report paths must differ from the input path and from each other, and their parent directories must exist. The mesh and the report are written atomically — each to a temporary file in the same directory, renamed over the destination after a successful flush — so a failed run never leaves a truncated file. `add_triangle()` finds its edges through an `unordered_map` from undirected edge key to edge index (the same key `from_soup()` uses) instead of scanning all edges, and the full invariant check runs once at the end of `fill_small_holes()` rather than after every added triangle.

Component removal drops scanner-noise specks:

- If `keep_largest` is false, delete each component with fewer than `min_faces` faces. `min_faces <= 1` deletes nothing.
- If `keep_largest` is true, keep the component with the most faces (ties go to the lowest face index) and delete the others; `min_faces` is ignored.
- Deleting every component leaves an empty mesh, which is not an error, and an empty mesh is returned unchanged.
- The mesh is rebuilt from the kept faces with `from_soup()`, so kept faces keep their relative order and vertices used only by removed faces are dropped.

Non-manifold repair splits vertices along non-manifold edges (and pinched vertices): for each vertex, its incident faces are partitioned into umbrellas linked only by manifold edges incident to that vertex, and each umbrella gets its own copy of the vertex at the same coordinates. The mesh is rebuilt with `from_soup(..., weld=false)`; no faces are deleted, the face count is unchanged, and the pass is repeated (at most 5 times) while it makes progress. The split lasts only in PLY output. STL has no vertex indices, and loading welds equal positions, which undoes it; when vertices were split and the output is STL, the CLI warns, loads the written file, and reports the count as `non_manifold_edges_on_reload` (stdout and JSON). The viewer always writes PLY, so it is not affected. In the WASM viewer this pass runs only when the Fix non-manifold checkbox is ticked (see the CLI/WASM differences above).

## CI, sanitizers, and fuzzing

`.github/workflows/build.yml` has three jobs: a Release build with the full `ctest` suite, a sanitizers job that builds with `-fsanitize=address,undefined` and runs the same suite under ASan+UBSan, and a WASM job that builds the module with Emscripten and runs `scripts/wasm_smoke.mjs` (which includes malformed and truncated input cases) and `scripts/viewer_smoke.mjs`. Undefined behavior fails the sanitizers job (`-fno-sanitize-recover=all`). `.github/workflows/pages.yml` deploys the viewer. Every action named in the two workflows is pinned by commit SHA with a version comment, so a moved tag cannot silently change that step; the `workflow_actions_pinned` test checks this. The pin does not reach inside an action: `upload-pages-artifact` v3 itself uses `actions/upload-artifact` by its `v4` tag.

A libFuzzer target for the parsers lives in `fuzz/load_mesh_fuzzer.cpp`: the first input byte selects `.ply` or `.stl` and the rest goes to `load_mesh_bytes()`. It is built only with `-DMESHREADY_FUZZ=ON` (Clang; the core library is instrumented with `-fsanitize=fuzzer-no-link,address`), seeded from `data/synthetic/`; see `fuzz/README.md`. `fuzz/repair_fuzzer.cpp` does the same for the whole pipeline: it loads, repairs, writes and reloads, and aborts when a property in `tests/pipeline_properties.hpp` does not hold. The seeded tests in `tests/test_fuzz.cpp` check the same properties in every `ctest` run without Clang. Problems they found that are not fixed yet have reproducers in `tests/test_known_issues.cpp`. Running libFuzzer in CI and coverage reporting are both deferred: the sanitizers job covers the existing tests on every push, and the fuzzers are available for local runs until a CI budget and corpus storage are decided.

## Data

Checked-in meshes and meshes built by the tests are synthetic. The repository does not contain patient data, clinical scans, or third-party datasets.

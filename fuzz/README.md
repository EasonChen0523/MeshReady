# Fuzzing MeshReady

The rule: no input may crash or hang the tool. A file is either rejected with an
error message, or repaired into output that keeps the properties in
`tests/pipeline_properties.hpp` (counts add up, repairs do what the report says,
and every output format reads back as the same mesh).

## Seeded property tests

These run with `ctest` in every build, including the sanitizers job in CI.

| Test | Input |
| --- | --- |
| `fuzz_topology` | random non-manifold, repeated, flipped and missing faces |
| `fuzz_zero_area` | the same with coincident and collinear corners |
| `fuzz_extreme` | coordinates up to the largest double, down to subnormal, and far from the origin |
| `fuzz_non_finite` | NaN and infinity, which must be rejected |
| `fuzz_truncated` | every prefix of small files in all five formats |
| `fuzz_corrupt` | valid files with flipped, removed, repeated and replaced bytes |
| `fuzz_hostile` | hand-written files: empty, impossible counts, bad indices |
| `cli_hostile_files` | the hostile files through the command-line tool |

A run is deterministic for a seed. To search further, change the seed:

```bash
./build/test_fuzz corrupt --seed 7 --cases 100000 --out /tmp
```

A case that breaks a property is shrunk and saved as `<group>_failure<N>.*`, with
the matching `meshready` command in the `.txt` file. Every case is also saved as
`<group>_last.*` before it runs, so the input survives a crash or a timeout.
Under `ctest` these files are in `fuzz_cases/` in the build directory.

## Known issues

These are not fixed yet. `tests/test_known_issues.cpp` holds a minimal
reproducer for each. Its test passes while the problem exists and fails once it
is fixed; then turn it into an ordinary test and remove the exclusions marked
`KNOWN ISSUE` in the fuzz tests.

| Name | Problem |
| --- | --- |
| `far_outlier` | One coordinate far from the rest (such as `1e30`) makes the duplicate-point search compare every pair of points. 100,000 points take over 30 seconds instead of a fraction of one, and the time grows with the square of the count. |
| `many_loops` | `boundary_loops()` clears an array of all vertices for each loop. 300,000 separate triangles take about 16 seconds, and the time grows with the square of the count. |
| `float32_overflow` | A double beyond the float32 range is written as `inf` in binary PLY and STL. The tool exits with 0, but cannot read the file back. |
| `subnormal_ascii` | The ASCII readers reject numbers such as `1e-310`, which the ASCII writers produce. |
| `truncated_ascii_stl` | An ASCII STL cut between two facets loads as a smaller mesh without a warning, although `endsolid` is missing. |

## libFuzzer targets

- `load_mesh_fuzzer.cpp` covers `load_mesh_bytes()`, the entry point that parses
  untrusted STL/PLY bytes. The first input byte picks the format family (even =
  `.ply`, odd = `.stl`); the rest is the file contents.
- `repair_fuzzer.cpp` covers the whole pipeline. The first two bytes pick the
  format family and the repair options.

Rejected inputs throw and are caught; crashes, sanitizer reports, hangs and
broken properties are bugs. The targets are not built by default and require
Clang with its compiler-rt libraries (`libclang-rt-18-dev` on Ubuntu 24.04):

```bash
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMESHREADY_FUZZ=ON
cmake --build build-fuzz --target meshready_fuzz_load_mesh meshready_fuzz_repair
mkdir -p build-fuzz/load build-fuzz/repair build-fuzz/seeds
./build-fuzz/meshready_fuzz_load_mesh build-fuzz/load data/synthetic \
    -max_total_time=60
./build/test_fuzz seeds --out build-fuzz/seeds
./build-fuzz/meshready_fuzz_repair build-fuzz/repair build-fuzz/seeds \
    -max_total_time=60 -timeout=10
```

The seeds come from the normal build, because only the fuzz targets link in this
configuration. The core library is compiled with
`-fsanitize=fuzzer-no-link,address`, so coverage and AddressSanitizer checks
reach inside the parsers and the repair passes, not just the harness.

CI does not run libFuzzer yet, and coverage reporting is deferred; see "CI,
sanitizers, and fuzzing" in `docs/design.md`.

# Fuzzing the mesh parsers

`load_mesh_fuzzer.cpp` is a libFuzzer target over `load_mesh_bytes()`, the
entry point that parses untrusted STL/PLY bytes. The first input byte picks
the format family (even = `.ply`, odd = `.stl`); the rest is the file
contents. Rejected inputs throw and are caught; crashes, sanitizer reports,
and hangs are bugs.

It is not built by default. It requires Clang:

```bash
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_BUILD_TYPE=Debug -DMESHREADY_FUZZ=ON
cmake --build build-fuzz --target meshready_fuzz_load_mesh
mkdir -p fuzz-corpus
./build-fuzz/meshready_fuzz_load_mesh fuzz-corpus data/synthetic \
    -max_total_time=60
```

`data/synthetic/` seeds the corpus with the checked-in synthetic meshes.
The core library is compiled with `-fsanitize=fuzzer-no-link,address` in
this configuration, so coverage and AddressSanitizer checks reach inside
the parsers, not just the harness.

CI does not run the fuzzer yet, and coverage reporting is deferred; see
"CI, sanitizers, and fuzzing" in `docs/design.md`. The sanitizers CI job
runs the regular test suite under ASan+UBSan on every push.

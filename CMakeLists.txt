cmake_minimum_required(VERSION 3.16)
project(MeshReady VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

function(meshready_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
  endif()
endfunction()

add_library(meshready_core STATIC
  src/halfedge_mesh.cpp
  src/io.cpp
  src/stl_io.cpp
  src/ply_io.cpp
  src/repair.cpp
  src/report.cpp
)
target_include_directories(meshready_core
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
meshready_warnings(meshready_core)

add_executable(meshready apps/meshready.cpp)
target_link_libraries(meshready PRIVATE meshready_core)
target_compile_definitions(meshready PRIVATE "MESHREADY_VERSION=\"${PROJECT_VERSION}\"")
meshready_warnings(meshready)

enable_testing()

function(meshready_test name source)
  add_executable(${name} ${source})
  target_link_libraries(${name} PRIVATE meshready_core)
  target_compile_definitions(${name} PRIVATE "MESHREADY_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")
  meshready_warnings(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

meshready_test(test_topology tests/test_topology.cpp)
meshready_test(test_io tests/test_io.cpp)
meshready_test(test_holes tests/test_holes.cpp)
meshready_test(test_duplicates tests/test_duplicates.cpp)
# Takes well under a second; comparing the points pairwise takes minutes.
meshready_test(test_duplicates_dense tests/test_duplicates_dense.cpp)
set_tests_properties(test_duplicates_dense PROPERTIES TIMEOUT 30)
# For repair_internal.hpp: the patch rollback cannot be reached from outside.
target_include_directories(test_holes PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Run the CLI and require exit code 0 and all of the expected output: LINES
# are whole stdout lines, TEXT are substrings. See tests/cli_expect.cmake.
function(meshready_cli_test name)
  cmake_parse_arguments(PARSE_ARGV 1 TEST "" "" "ARGS;LINES;TEXT")
  foreach(list ARGS LINES TEXT)
    string(REPLACE ";" "|" TEST_${list} "${TEST_${list}}")
  endforeach()
  add_test(
    NAME ${name}
    COMMAND ${CMAKE_COMMAND}
            -DPROG=$<TARGET_FILE:meshready>
            "-DARGS=${TEST_ARGS}"
            "-DLINES=${TEST_LINES}"
            "-DTEXT=${TEST_TEXT}"
            -P ${CMAKE_SOURCE_DIR}/tests/cli_expect.cmake)
endfunction()

# The checker itself must fail when only some expectations hold, when a line
# only matches as a prefix, and when the exit code is not zero (this STL run
# prints its stats and then rejects --mark-added). Each test passes only when
# the checker reports that specific reason.
set(tetrahedron_args
    ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
    -o ${CMAKE_CURRENT_BINARY_DIR}/checker.stl)
meshready_cli_test(checker_rejects_partial_match
  ARGS ${tetrahedron_args} LINES "faces: 4" "faces: 5")
set_tests_properties(checker_rejects_partial_match PROPERTIES
  PASS_REGULAR_EXPRESSION "missing output line 'faces: 5'")
meshready_cli_test(checker_rejects_prefix_match
  ARGS ${tetrahedron_args} LINES "output_format: stl")
set_tests_properties(checker_rejects_prefix_match PROPERTIES
  PASS_REGULAR_EXPRESSION "missing output line 'output_format: stl'")
meshready_cli_test(checker_rejects_nonzero_exit
  ARGS ${tetrahedron_args} --mark-added LINES "faces: 4")
set_tests_properties(checker_rejects_nonzero_exit PROPERTIES
  PASS_REGULAR_EXPRESSION "exit code 1, expected 0")

meshready_cli_test(cli_tetrahedron
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_out.stl
       --report ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_report.json
  LINES "vertices: 4")

meshready_cli_test(cli_two_triangles
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_out.ply
       --report ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_report.json
  LINES "components: 2")

meshready_cli_test(cli_nonmanifold_fan
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/nonmanifold_fan.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/fan_out.stl
  LINES "non_manifold_edges: 1")

meshready_cli_test(cli_ascii_flag
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_ascii.stl
       --ascii
  LINES "output_format: stl_ascii")

meshready_cli_test(cli_fill_holes_closed
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_filled.stl
       --fill-holes 32
       --report ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_fill_report.json
  LINES "holes_filled: 0")

# Every separate piece keeps its outer boundary unless asked otherwise.
meshready_cli_test(cli_fill_keeps_open_pieces
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/open_island.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/open_island_kept.ply
       --fill-holes 128
  LINES "holes_filled: 0" "outer_boundaries_kept: 2")

meshready_cli_test(cli_fill_all_boundaries
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/open_island.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/open_island_closed.ply
       --fill-holes 128 --fill-all-boundaries
  LINES "holes_filled: 2" "outer_boundaries_kept: 0" "closed_shell: yes")

meshready_cli_test(cli_fill_hole_longer_than_rim
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/ring_coarse_rim.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/ring_filled.ply
       --fill-holes 128
  LINES "holes_filled: 1" "faces_added: 30"
        "skipped_boundary: 8 boundary is the outer boundary of an open surface")

meshready_cli_test(cli_help_fill_holes
  ARGS --help
  TEXT "--fill-holes")

meshready_cli_test(cli_help_mark_added
  ARGS --help
  TEXT "--mark-added")

meshready_cli_test(cli_mark_added_demo
  ARGS ${CMAKE_SOURCE_DIR}/viewer/demo/before.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/demo_marked.ply
       --fill-holes 8
       --mark-added
       --ascii
       --report ${CMAKE_CURRENT_BINARY_DIR}/demo_marked_report.json
  LINES "mark_added: 3")

# Rim spike removal deletes faces before filling adds any. The flags must
# still mark exactly the added faces, and the run must not fail when more
# faces were removed than added.
foreach(fixture rim_spike three_rim_spikes open_island ring_coarse_rim)
  add_test(
    NAME cli_mark_added_${fixture}
    COMMAND ${CMAKE_COMMAND}
            -DPROG=$<TARGET_FILE:meshready>
            -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/${fixture}.ply
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/mark_added_${fixture}.ply
            -P ${CMAKE_SOURCE_DIR}/tests/mark_added_flags.cmake)
endforeach()

add_test(
  NAME cli_mark_added_stl_rejected
  COMMAND ${CMAKE_COMMAND}
          -DPROG=$<TARGET_FILE:meshready>
          -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/mark_added_rejected.stl
          -P ${CMAKE_SOURCE_DIR}/tests/mark_added_requires_ply.cmake)

meshready_cli_test(cli_remove_small_components_two_triangles
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed.ply
       --remove-small-components 2
       --report ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed_report.json
  LINES "faces: 0")

meshready_cli_test(cli_remove_small_components_keeps_tetrahedron
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_kept.stl
       --remove-small-components 2
  LINES "faces: 4")

meshready_cli_test(cli_remove_small_components_mark_added
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed_marked.ply
       --remove-small-components 2
       --fill-holes 8
       --mark-added
       --ascii
  LINES "mark_added: 0")

meshready_cli_test(cli_fix_non_manifold_fan
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/nonmanifold_fan.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/fan_fixed.stl
       --fix-non-manifold
       --report ${CMAKE_CURRENT_BINARY_DIR}/fan_fixed_report.json
  LINES "non_manifold_edges: 0" "faces: 3")

add_test(
  NAME workflow_actions_pinned
  COMMAND ${CMAKE_COMMAND}
          -DROOT=${CMAKE_SOURCE_DIR}
          -P ${CMAKE_SOURCE_DIR}/tests/workflow_actions_pinned.cmake)

add_test(
  NAME cli_fix_non_manifold_reload
  COMMAND ${CMAKE_COMMAND}
          -DPROG=$<TARGET_FILE:meshready>
          -DDATA=${CMAKE_SOURCE_DIR}/data/synthetic
          -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
          -P ${CMAKE_SOURCE_DIR}/tests/fix_non_manifold_reload.cmake)

meshready_cli_test(cli_fix_non_manifold_tetrahedron
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_fixed.stl
       --fix-non-manifold
  LINES "vertices: 4" "non_manifold_edges: 0")

meshready_cli_test(cli_help_fix_non_manifold
  ARGS --help
  TEXT "--fix-non-manifold")

meshready_cli_test(cli_help_remove_small_components
  ARGS --help
  TEXT "--remove-small-components")

add_test(
  NAME cli_atomic_bad_report_dir
  COMMAND ${CMAKE_COMMAND}
          -DMODE=bad_report_dir
          -DPROG=$<TARGET_FILE:meshready>
          -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/atomic_bad_report_out.stl
          -DREPORT=${CMAKE_CURRENT_BINARY_DIR}/no_such_dir/report.json
          -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
          -P ${CMAKE_SOURCE_DIR}/tests/atomic_writes.cmake)

add_test(
  NAME cli_atomic_same_input_output
  COMMAND ${CMAKE_COMMAND}
          -DMODE=same_input_output
          -DPROG=$<TARGET_FILE:meshready>
          -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/atomic_same_path_unused.stl
          -DREPORT=${CMAKE_CURRENT_BINARY_DIR}/atomic_same_path_report.json
          -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
          -P ${CMAKE_SOURCE_DIR}/tests/atomic_writes.cmake)

add_test(
  NAME cli_atomic_report_is_directory
  COMMAND ${CMAKE_COMMAND}
          -DMODE=report_is_directory
          -DPROG=$<TARGET_FILE:meshready>
          -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/atomic_report_dir_out.stl
          -DREPORT=${CMAKE_CURRENT_BINARY_DIR}/atomic_report_dir
          -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
          -P ${CMAKE_SOURCE_DIR}/tests/atomic_writes.cmake)

add_test(
  NAME cli_fill_holes_too_large
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_too_large.stl
          --fill-holes 513)
set_tests_properties(cli_fill_holes_too_large PROPERTIES WILL_FAIL TRUE)

meshready_cli_test(cli_fill_holes_max_accepted
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_max.stl
       --fill-holes 512
  LINES "holes_filled: 0")

meshready_cli_test(cli_double_ply_output
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_double.ply
       --double
  LINES "output_format: ply_binary_little_endian_double")

# CLI error paths (P1-9). tests/cli_negative.cmake runs one scenario per
# MODE and checks the exit code, the error text, and that no output file
# was written. The version scenario checks the exact --version output.
function(meshready_cli_negative name mode output)
  add_test(
    NAME ${name}
    COMMAND ${CMAKE_COMMAND}
            -DMODE=${mode}
            -DPROG=$<TARGET_FILE:meshready>
            -DINPUT=${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${output}
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
            -DEXPECTED_VERSION=${PROJECT_VERSION}
            -P ${CMAKE_SOURCE_DIR}/tests/cli_negative.cmake)
endfunction()

meshready_cli_test(cli_weld_duplicates_seam
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_welded.ply
       --weld-duplicates
       --report ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_report.json
  LINES "duplicate_points_exact_groups: 2" "weld_vertices_merged: 2" "vertices: 4" "components: 1")

meshready_cli_test(cli_duplicate_diagnosis_without_weld
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_kept.ply
  LINES "duplicate_points_exact_vertices: 2" "weld_duplicate_points: off" "vertices: 6" "components: 2")

meshready_cli_test(cli_weld_duplicates_exact_only
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_exact.ply
       --weld-duplicates 0
  LINES "weld_vertices_merged: 2" "vertices: 4")

# Welding two coincident tetrahedra must leave one, with nothing for the
# non-manifold fix to split.
meshready_cli_test(cli_weld_coincident_tetrahedra
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/coincident_tetrahedra.ply
       -o ${CMAKE_CURRENT_BINARY_DIR}/coincident_welded.ply
       --weld-duplicates --fix-non-manifold
  LINES "weld_vertices_merged: 4" "weld_faces_removed: 0" "weld_duplicate_faces_removed: 4"
        "weld_opposite_face_pairs_kept: 0" "non_manifold_edges_fixed: 0"
        "vertices: 4" "faces: 4" "components: 1" "closed_shell: yes")

meshready_cli_test(cli_help_weld_duplicates
  ARGS --help
  TEXT "--weld-duplicates")

meshready_cli_negative(cli_unknown_flag unknown_flag cli_unknown_flag_out.stl)
meshready_cli_negative(cli_duplicate_ascii duplicate_ascii cli_duplicate_ascii_out.stl)
meshready_cli_negative(cli_duplicate_double duplicate_double cli_duplicate_double_out.ply)
meshready_cli_negative(cli_output_missing_value output_missing_value cli_missing_value_out.stl)
meshready_cli_negative(cli_fill_holes_negative fill_holes_negative cli_fill_negative_out.stl)
meshready_cli_negative(cli_fill_all_needs_fill_holes fill_all_alone cli_fill_all_alone_out.stl)
meshready_cli_negative(cli_fill_holes_non_numeric fill_holes_non_numeric cli_fill_non_numeric_out.stl)
meshready_cli_negative(cli_nonexistent_input nonexistent_input cli_nonexistent_out.stl)
meshready_cli_negative(cli_bad_output_extension bad_output_extension cli_bad_extension_out.obj)
meshready_cli_negative(cli_version version cli_version_unused.stl)
meshready_cli_negative(cli_duplicate_weld duplicate_weld cli_duplicate_weld_out.ply)
meshready_cli_negative(cli_weld_epsilon_too_large weld_epsilon_too_large cli_weld_too_large_out.ply)
meshready_cli_test(cli_weld_epsilon_warning
  ARGS ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
       -o ${CMAKE_CURRENT_BINARY_DIR}/weld_epsilon_warning.ply
       --weld-duplicates 0.3
  LINES "duplicate_points_epsilon_check: large" "vertices: 4" "faces: 4")
meshready_cli_negative(cli_weld_negative_epsilon weld_negative_epsilon cli_weld_negative_out.ply)

# Seeded property tests over random, degenerate, truncated and corrupted input
# (see fuzz/README.md). TIMEOUT turns a hang into a failure; the input is then
# in fuzz_cases/<group>_last.*.
set(fuzz_cases ${CMAKE_CURRENT_BINARY_DIR}/fuzz_cases)
file(MAKE_DIRECTORY ${fuzz_cases})
add_executable(test_fuzz tests/test_fuzz.cpp)
target_link_libraries(test_fuzz PRIVATE meshready_core)
meshready_warnings(test_fuzz)
foreach(group topology zero_area extreme non_finite truncated corrupt hostile)
  add_test(NAME fuzz_${group} COMMAND test_fuzz ${group} --out ${fuzz_cases})
  set_tests_properties(fuzz_${group} PROPERTIES TIMEOUT 120)
endforeach()
add_test(
  NAME cli_hostile_files
  COMMAND ${CMAKE_COMMAND}
          -DPROG=$<TARGET_FILE:meshready>
          -DGENERATOR=$<TARGET_FILE:test_fuzz>
          -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/hostile_files
          -P ${CMAKE_SOURCE_DIR}/tests/cli_hostile.cmake)

# Problems the fuzz tests found that are not fixed yet. These pass while the
# problem exists and fail once it is fixed; see tests/test_known_issues.cpp.
add_executable(test_known_issues tests/test_known_issues.cpp)
target_link_libraries(test_known_issues PRIVATE meshready_core)
meshready_warnings(test_known_issues)
foreach(issue far_outlier many_loops float32_overflow subnormal_ascii truncated_ascii_stl)
  add_test(NAME known_issue_${issue} COMMAND test_known_issues ${issue})
  set_tests_properties(known_issue_${issue} PROPERTIES
    PASS_REGULAR_EXPRESSION "KNOWN ISSUE PRESENT" TIMEOUT 60)
endforeach()
# These two compare timings, so nothing else may run beside them.
set_tests_properties(known_issue_far_outlier known_issue_many_loops PROPERTIES RUN_SERIAL TRUE)

# Optional libFuzzer targets for the mesh parsers and for the whole repair
# pipeline (see fuzz/README.md). Off by default; requires Clang. The core library is instrumented too, so the
# fuzzer gets coverage and AddressSanitizer checks inside the parsers.
option(MESHREADY_FUZZ "Build the libFuzzer targets (requires Clang)" OFF)
if(MESHREADY_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "MESHREADY_FUZZ requires Clang (-fsanitize=fuzzer)")
  endif()
  target_compile_options(meshready_core PRIVATE -fsanitize=fuzzer-no-link,address)
  foreach(target load_mesh repair)
    add_executable(meshready_fuzz_${target} fuzz/${target}_fuzzer.cpp)
    target_link_libraries(meshready_fuzz_${target} PRIVATE meshready_core)
    meshready_warnings(meshready_fuzz_${target})
    target_compile_options(meshready_fuzz_${target} PRIVATE -fsanitize=fuzzer,address)
    target_link_options(meshready_fuzz_${target} PRIVATE -fsanitize=fuzzer,address)
  endforeach()
endif()

# Optional WebAssembly build of the same core. Native configures leave this
# off, so the CLI and the tests never include Emscripten headers.
option(MESHREADY_WASM "Build the in-browser repair module with Emscripten" OFF)
if(MESHREADY_WASM)
  if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "MESHREADY_WASM requires the Emscripten toolchain (emcmake)")
  endif()
  target_compile_options(meshready_core PRIVATE -fwasm-exceptions)
  add_executable(meshready_wasm wasm/meshready_wasm.cpp)
  target_link_libraries(meshready_wasm PRIVATE meshready_core)
  meshready_warnings(meshready_wasm)
  target_compile_options(meshready_wasm PRIVATE -fwasm-exceptions)
  target_link_options(meshready_wasm PRIVATE
    -fwasm-exceptions
    --bind
    "-sMODULARIZE=1"
    "-sEXPORT_ES6=1"
    "-sEXPORT_NAME=createMeshReady"
    "SHELL:-sENVIRONMENT=web,worker,node"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sINITIAL_MEMORY=67108864"
    "-sMAXIMUM_MEMORY=2147483648"
    "-sSTACK_SIZE=8388608"
    "-sNO_EXIT_RUNTIME=1")
  set_target_properties(meshready_wasm PROPERTIES
    OUTPUT_NAME meshready
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/wasm")
endif()

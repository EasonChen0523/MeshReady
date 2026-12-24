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

add_test(
  NAME cli_tetrahedron
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_out.stl
          --report ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_report.json)
set_tests_properties(cli_tetrahedron PROPERTIES PASS_REGULAR_EXPRESSION "vertices: 4")

add_test(
  NAME cli_two_triangles
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_out.ply
          --report ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_report.json)
set_tests_properties(cli_two_triangles PROPERTIES PASS_REGULAR_EXPRESSION "components: 2")

add_test(
  NAME cli_nonmanifold_fan
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/nonmanifold_fan.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/fan_out.stl)
set_tests_properties(cli_nonmanifold_fan PROPERTIES PASS_REGULAR_EXPRESSION "non_manifold_edges: 1")

add_test(
  NAME cli_ascii_flag
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_ascii.stl
          --ascii)
set_tests_properties(cli_ascii_flag PROPERTIES PASS_REGULAR_EXPRESSION "output_format: stl_ascii")

add_test(
  NAME cli_fill_holes_closed
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_filled.stl
          --fill-holes 32
          --report ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_fill_report.json)
set_tests_properties(cli_fill_holes_closed PROPERTIES PASS_REGULAR_EXPRESSION "holes_filled: 0")

add_test(
  NAME cli_help_fill_holes
  COMMAND meshready --help)
set_tests_properties(cli_help_fill_holes PROPERTIES PASS_REGULAR_EXPRESSION "--fill-holes")

add_test(
  NAME cli_help_mark_added
  COMMAND meshready --help)
set_tests_properties(cli_help_mark_added PROPERTIES PASS_REGULAR_EXPRESSION "--mark-added")

add_test(
  NAME cli_mark_added_demo
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/viewer/demo/before.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/demo_marked.ply
          --fill-holes 8
          --mark-added
          --ascii
          --report ${CMAKE_CURRENT_BINARY_DIR}/demo_marked_report.json)
set_tests_properties(cli_mark_added_demo PROPERTIES PASS_REGULAR_EXPRESSION "mark_added: 3")

# Rim spike removal deletes faces before filling adds any. The flags must
# still mark exactly the added faces, and the run must not fail when more
# faces were removed than added.
foreach(fixture rim_spike open_island)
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

add_test(
  NAME cli_remove_small_components_two_triangles
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed.ply
          --remove-small-components 2
          --report ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed_report.json)
set_tests_properties(cli_remove_small_components_two_triangles PROPERTIES PASS_REGULAR_EXPRESSION "faces: 0")

add_test(
  NAME cli_remove_small_components_keeps_tetrahedron
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_kept.stl
          --remove-small-components 2)
set_tests_properties(cli_remove_small_components_keeps_tetrahedron PROPERTIES PASS_REGULAR_EXPRESSION "faces: 4")

add_test(
  NAME cli_remove_small_components_mark_added
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_removed_marked.ply
          --remove-small-components 2
          --fill-holes 8
          --mark-added
          --ascii)
set_tests_properties(cli_remove_small_components_mark_added PROPERTIES PASS_REGULAR_EXPRESSION "mark_added: 0")

add_test(
  NAME cli_fix_non_manifold_fan
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/nonmanifold_fan.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/fan_fixed.stl
          --fix-non-manifold
          --report ${CMAKE_CURRENT_BINARY_DIR}/fan_fixed_report.json)
set_tests_properties(cli_fix_non_manifold_fan PROPERTIES PASS_REGULAR_EXPRESSION
  "non_manifold_edges: 0;faces: 3")

add_test(
  NAME cli_fix_non_manifold_tetrahedron
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_fixed.stl
          --fix-non-manifold)
set_tests_properties(cli_fix_non_manifold_tetrahedron PROPERTIES PASS_REGULAR_EXPRESSION
  "vertices: 4;non_manifold_edges: 0")

add_test(
  NAME cli_help_fix_non_manifold
  COMMAND meshready --help)
set_tests_properties(cli_help_fix_non_manifold PROPERTIES PASS_REGULAR_EXPRESSION "--fix-non-manifold")

add_test(
  NAME cli_help_remove_small_components
  COMMAND meshready --help)
set_tests_properties(cli_help_remove_small_components PROPERTIES PASS_REGULAR_EXPRESSION "--remove-small-components")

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

add_test(
  NAME cli_fill_holes_max_accepted
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/tetrahedron.stl
          -o ${CMAKE_CURRENT_BINARY_DIR}/tetrahedron_max.stl
          --fill-holes 512)
set_tests_properties(cli_fill_holes_max_accepted PROPERTIES PASS_REGULAR_EXPRESSION "holes_filled: 0")

add_test(
  NAME cli_double_ply_output
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/two_triangles.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/two_triangles_double.ply
          --double)
set_tests_properties(cli_double_ply_output PROPERTIES
  PASS_REGULAR_EXPRESSION "output_format: ply_binary")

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

add_test(
  NAME cli_weld_duplicates_seam
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_welded.ply
          --weld-duplicates
          --report ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_report.json)
set_tests_properties(cli_weld_duplicates_seam PROPERTIES PASS_REGULAR_EXPRESSION
  "duplicate_points_exact_groups: 2;weld_vertices_merged: 2;vertices: 4;components: 1")

add_test(
  NAME cli_duplicate_diagnosis_without_weld
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_kept.ply)
set_tests_properties(cli_duplicate_diagnosis_without_weld PROPERTIES
  PASS_REGULAR_EXPRESSION
  "duplicate_points_exact_vertices: 2;weld_duplicate_points: off;vertices: 6;components: 2")

add_test(
  NAME cli_weld_duplicates_exact_only
  COMMAND meshready
          ${CMAKE_SOURCE_DIR}/data/synthetic/duplicate_points.ply
          -o ${CMAKE_CURRENT_BINARY_DIR}/duplicate_points_exact.ply
          --weld-duplicates 0)
set_tests_properties(cli_weld_duplicates_exact_only PROPERTIES
  PASS_REGULAR_EXPRESSION "weld_vertices_merged: 2;vertices: 4")

add_test(
  NAME cli_help_weld_duplicates
  COMMAND meshready --help)
set_tests_properties(cli_help_weld_duplicates PROPERTIES
  PASS_REGULAR_EXPRESSION "--weld-duplicates")

meshready_cli_negative(cli_unknown_flag unknown_flag cli_unknown_flag_out.stl)
meshready_cli_negative(cli_duplicate_ascii duplicate_ascii cli_duplicate_ascii_out.stl)
meshready_cli_negative(cli_duplicate_double duplicate_double cli_duplicate_double_out.ply)
meshready_cli_negative(cli_output_missing_value output_missing_value cli_missing_value_out.stl)
meshready_cli_negative(cli_fill_holes_negative fill_holes_negative cli_fill_negative_out.stl)
meshready_cli_negative(cli_fill_holes_non_numeric fill_holes_non_numeric cli_fill_non_numeric_out.stl)
meshready_cli_negative(cli_nonexistent_input nonexistent_input cli_nonexistent_out.stl)
meshready_cli_negative(cli_bad_output_extension bad_output_extension cli_bad_extension_out.obj)
meshready_cli_negative(cli_version version cli_version_unused.stl)
meshready_cli_negative(cli_duplicate_weld duplicate_weld cli_duplicate_weld_out.ply)
meshready_cli_negative(cli_weld_negative_epsilon weld_negative_epsilon cli_weld_negative_out.ply)

# Optional libFuzzer target for the mesh parsers (see fuzz/README.md). Off
# by default; requires Clang. The core library is instrumented too, so the
# fuzzer gets coverage and AddressSanitizer checks inside the parsers.
option(MESHREADY_FUZZ "Build the libFuzzer load_mesh target (requires Clang)" OFF)
if(MESHREADY_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "MESHREADY_FUZZ requires Clang (-fsanitize=fuzzer)")
  endif()
  target_compile_options(meshready_core PRIVATE -fsanitize=fuzzer-no-link,address)
  add_executable(meshready_fuzz_load_mesh fuzz/load_mesh_fuzzer.cpp)
  target_link_libraries(meshready_fuzz_load_mesh PRIVATE meshready_core)
  meshready_warnings(meshready_fuzz_load_mesh)
  target_compile_options(meshready_fuzz_load_mesh PRIVATE -fsanitize=fuzzer,address)
  target_link_options(meshready_fuzz_load_mesh PRIVATE -fsanitize=fuzzer,address)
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

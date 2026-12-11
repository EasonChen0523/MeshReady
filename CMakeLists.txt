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

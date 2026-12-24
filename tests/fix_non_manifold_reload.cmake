# Repair non-manifold geometry, then load the written file again. STL repeats
# coordinates per triangle and loading welds them, so the split vertices join
# again: the tool must say so and state the count a reload really gives. PLY
# keeps the split and must not warn.
if(NOT DEFINED PROG OR NOT DEFINED DATA OR NOT DEFINED WORKDIR)
  message(FATAL_ERROR "PROG, DATA, and WORKDIR are required")
endif()

function(run out err)
  execute_process(COMMAND "${PROG}" ${ARGN}
    RESULT_VARIABLE code OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "exit code ${code} for ${ARGN}\n${stdout}\n${stderr}")
  endif()
  set(${out} "\n${stdout}" PARENT_SCOPE)
  set(${err} "${stderr}" PARENT_SCOPE)
endfunction()

# Repair INPUT to NAME, reload it, and compare. An empty RELOADED means that
# the fix must last and nothing may be said about reloading.
function(check input name reloaded)
  set(output "${WORKDIR}/reload_${name}")
  run(stdout stderr "${input}" -o "${output}" --fix-non-manifold
      --report "${output}.json" ${ARGN})
  if(NOT stdout MATCHES "\nnon_manifold_edges: 0\n")
    message(FATAL_ERROR "${name}: edges were not fixed\n${stdout}")
  endif()
  file(READ "${output}.json" json)
  if(reloaded STREQUAL "")
    set(expected 0)
    if("${stdout}${stderr}${json}" MATCHES "on_reload|--fix-non-manifold split")
      message(FATAL_ERROR "${name}: unexpected reload warning\n${stdout}\n${stderr}")
    endif()
  else()
    set(expected ${reloaded})
    if(NOT stderr MATCHES "warning: --fix-non-manifold split .*write PLY")
      message(FATAL_ERROR "${name}: no warning\n${stderr}")
    endif()
    if(NOT stdout MATCHES "\nnon_manifold_edges_on_reload: ${reloaded}\n")
      message(FATAL_ERROR "${name}: wrong reload count\n${stdout}")
    endif()
    if(NOT json MATCHES "\"non_manifold_edges_on_reload\": ${reloaded}\n")
      message(FATAL_ERROR "${name}: wrong reload count in the report\n${json}")
    endif()
  endif()
  run(stdout stderr "${output}" -o "${WORKDIR}/reload_again.ply")
  if(NOT stdout MATCHES "\nnon_manifold_edges: ${expected}\n")
    message(FATAL_ERROR "${name}: reload should give ${expected}\n${stdout}")
  endif()
endfunction()

set(fan "${DATA}/nonmanifold_fan.stl")
check("${fan}" fan.stl 1)
check("${fan}" fan_ascii.stl 1 --ascii)
check("${fan}" fan.ply "")
check("${fan}" fan_ascii.ply "" --ascii)
# Nothing is split, so there is nothing to lose.
check("${DATA}/tetrahedron.stl" tetrahedron.stl "")

# Two triangles that touch at one vertex: no non-manifold edge, but the vertex
# is split and joins again.
set(pinched "${WORKDIR}/reload_pinched_input.ply")
file(WRITE "${pinched}" "ply\nformat ascii 1.0\nelement vertex 5\nproperty float x\nproperty float y\nproperty float z\nelement face 2\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n1 0 0\n0 1 0\n-1 0 0\n0 -1 0\n3 0 1 2\n3 0 3 4\n")
check("${pinched}" pinched.stl 0)
check("${pinched}" pinched.ply "")

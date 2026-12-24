# Run the CLI on every hostile file from "test_fuzz corpus". accept_* files
# must succeed and reject_* files must fail with a message and no output. A
# crash or a timeout gives a result that is not a plain exit code.
if(NOT DEFINED PROG OR NOT DEFINED GENERATOR OR NOT DEFINED WORKDIR)
  message(FATAL_ERROR "PROG, GENERATOR and WORKDIR are required")
endif()

file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}")
execute_process(COMMAND "${GENERATOR}" corpus --out "${WORKDIR}" RESULT_VARIABLE code)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "could not write the corpus: ${code}")
endif()

file(GLOB inputs "${WORKDIR}/accept_*" "${WORKDIR}/reject_*")
list(LENGTH inputs count)
if(count LESS 50)
  message(FATAL_ERROR "only ${count} hostile files")
endif()
set(failures 0)
foreach(input IN LISTS inputs)
  get_filename_component(name "${input}" NAME)
  set(output "${WORKDIR}/out.ply")
  file(REMOVE "${output}")
  execute_process(
    COMMAND "${PROG}" "${input}" -o "${output}" --double --weld-duplicates 0
            --remove-small-components 2 --fix-non-manifold --fill-holes 512
            --fill-all-boundaries --mark-added --report "${WORKDIR}/report.json"
    TIMEOUT 20
    RESULT_VARIABLE code
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr)
  set(problem "")
  if(name MATCHES "^accept_")
    if(NOT "${code}" STREQUAL "0")
      set(problem "expected success")
    elseif(NOT EXISTS "${output}")
      set(problem "no output was written")
    endif()
  elseif(NOT "${code}" STREQUAL "1")
    set(problem "expected exit code 1")
  elseif(NOT "${stderr}" MATCHES "^meshready: .")
    set(problem "no error message")
  elseif(EXISTS "${output}")
    set(problem "output was written for a rejected input")
  endif()
  if(problem)
    message("${name}: ${problem} (result: ${code})\n${stderr}")
    math(EXPR failures "${failures} + 1")
  endif()
endforeach()
if(failures GREATER 0)
  message(FATAL_ERROR "${failures} of ${count} hostile files failed; they are in ${WORKDIR}")
endif()
message("${count} hostile files passed")

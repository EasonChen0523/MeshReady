# Fill holes with --mark-added and check that the `added` flags in the written
# file are 1 for exactly the last faces_added faces and 0 for all others.
if(NOT DEFINED PROG OR NOT DEFINED INPUT OR NOT DEFINED OUTPUT)
  message(FATAL_ERROR "PROG, INPUT, and OUTPUT are required")
endif()

file(REMOVE "${OUTPUT}")
execute_process(
  COMMAND "${PROG}" "${INPUT}" -o "${OUTPUT}" --fill-holes 10 --mark-added --ascii
  RESULT_VARIABLE code
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "exit code ${code}\n${stdout}\n${stderr}")
endif()

if(NOT stdout MATCHES "\nfaces_added: ([0-9]+)\n")
  message(FATAL_ERROR "no faces_added line\n${stdout}")
endif()
set(added ${CMAKE_MATCH_1})
if(NOT stdout MATCHES "\nmark_added: ${added}\n")
  message(FATAL_ERROR "mark_added is not ${added}\n${stdout}")
endif()

# Five-token lines after the header are faces: 3 a b c added.
file(STRINGS "${OUTPUT}" faces REGEX "^3 [0-9]+ [0-9]+ [0-9]+ [01]$")
list(LENGTH faces count)
if(NOT stdout MATCHES "\nfaces: ${count}\n")
  message(FATAL_ERROR "found ${count} flagged face lines\n${stdout}")
endif()
math(EXPR first_added "${count} - ${added}")
set(index 0)
foreach(face IN LISTS faces)
  set(expected 0)
  if(NOT index LESS first_added)
    set(expected 1)
  endif()
  if(NOT face MATCHES " ${expected}$")
    message(FATAL_ERROR "face ${index} should have added=${expected}: ${face}")
  endif()
  math(EXPR index "${index} + 1")
endforeach()

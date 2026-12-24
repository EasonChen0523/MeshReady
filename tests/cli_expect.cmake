# Run PROG with ARGS and require exit code 0 plus every expected output.
# LINES are whole stdout lines, so "faces: 3" does not match "faces: 30".
# TEXT entries are plain substrings of stdout. Entries are separated by "|",
# because add_test() would split a ";" list into separate arguments.
#
# Use this instead of PASS_REGULAR_EXPRESSION, which passes when any one of
# its ";"-separated patterns matches and ignores the exit code.
if(NOT DEFINED PROG OR NOT DEFINED ARGS)
  message(FATAL_ERROR "PROG and ARGS are required")
endif()
if("${LINES}${TEXT}" STREQUAL "")
  message(FATAL_ERROR "nothing to check: set LINES or TEXT")
endif()
string(REPLACE "|" ";" ARGS "${ARGS}")
string(REPLACE "|" ";" LINES "${LINES}")
string(REPLACE "|" ";" TEXT "${TEXT}")

execute_process(
  COMMAND "${PROG}" ${ARGS}
  RESULT_VARIABLE code
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "exit code ${code}, expected 0\n${stdout}\n${stderr}")
endif()

string(REPLACE "\r\n" "\n" stdout "${stdout}")
foreach(line IN LISTS LINES)
  string(FIND "\n${stdout}\n" "\n${line}\n" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "missing output line '${line}'\n${stdout}")
  endif()
endforeach()
foreach(text IN LISTS TEXT)
  string(FIND "${stdout}" "${text}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "missing output text '${text}'\n${stdout}")
  endif()
endforeach()

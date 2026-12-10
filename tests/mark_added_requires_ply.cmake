if(NOT DEFINED PROG OR NOT DEFINED INPUT OR NOT DEFINED OUTPUT)
  message(FATAL_ERROR "PROG, INPUT, and OUTPUT are required")
endif()

execute_process(
  COMMAND "${PROG}" "${INPUT}" -o "${OUTPUT}" --mark-added
  RESULT_VARIABLE code
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)

if(code EQUAL 0)
  message(FATAL_ERROR "expected --mark-added with STL output to fail\n${stdout}\n${stderr}")
endif()

set(combined "${stdout}\n${stderr}")
string(FIND "${combined}" "--mark-added applies only to PLY" found)
if(found EQUAL -1)
  message(FATAL_ERROR "missing PLY-only error\n${combined}")
endif()

if(EXISTS "${OUTPUT}")
  message(FATAL_ERROR "STL output was written even though --mark-added was rejected")
endif()

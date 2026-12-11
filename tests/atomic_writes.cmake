# P1-6 atomic-write checks. MODE selects the scenario; PROG, INPUT,
# OUTPUT, REPORT and WORKDIR are required.
if(NOT DEFINED MODE OR NOT DEFINED PROG OR NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR
   NOT DEFINED REPORT OR NOT DEFINED WORKDIR)
  message(FATAL_ERROR "MODE, PROG, INPUT, OUTPUT, REPORT, and WORKDIR are required")
endif()

if(MODE STREQUAL "bad_report_dir")
  # A report path in a non-existent directory must fail before anything is
  # written, and a pre-existing output file must be left untouched.
  file(WRITE "${OUTPUT}" "sentinel: do not touch\n")
  execute_process(
    COMMAND "${PROG}" "${INPUT}" -o "${OUTPUT}" --report "${REPORT}"
    RESULT_VARIABLE code
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr)
  if(code EQUAL 0)
    message(FATAL_ERROR "expected failure for a report in a non-existent directory\n${stdout}\n${stderr}")
  endif()
  file(READ "${OUTPUT}" content)
  if(NOT content STREQUAL "sentinel: do not touch\n")
    message(FATAL_ERROR "existing output file was modified")
  endif()
  if(EXISTS "${REPORT}")
    message(FATAL_ERROR "report was written even though its directory does not exist")
  endif()
elseif(MODE STREQUAL "same_input_output")
  # Input and output being the same file must be refused, and the file must
  # be byte-identical afterwards. The input is a copy, never a source file.
  set(work "${WORKDIR}/atomic_same_path_input.stl")
  file(REMOVE "${work}")
  file(COPY "${INPUT}" DESTINATION "${WORKDIR}")
  file(RENAME "${WORKDIR}/tetrahedron.stl" "${work}")
  file(READ "${work}" before)
  execute_process(
    COMMAND "${PROG}" "${work}" -o "${work}"
    RESULT_VARIABLE code
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr)
  if(code EQUAL 0)
    message(FATAL_ERROR "expected failure for input == output\n${stdout}\n${stderr}")
  endif()
  file(READ "${work}" after)
  if(NOT before STREQUAL after)
    message(FATAL_ERROR "input file was modified even though input == output was refused")
  endif()
elseif(MODE STREQUAL "report_is_directory")
  # A report path that is an existing directory must fail before the mesh
  # is written.
  file(MAKE_DIRECTORY "${REPORT}")
  execute_process(
    COMMAND "${PROG}" "${INPUT}" -o "${OUTPUT}" --report "${REPORT}"
    RESULT_VARIABLE code
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr)
  if(code EQUAL 0)
    message(FATAL_ERROR "expected failure for a report path that is a directory\n${stdout}\n${stderr}")
  endif()
  if(EXISTS "${OUTPUT}")
    message(FATAL_ERROR "output was written even though the report path is a directory")
  endif()
else()
  message(FATAL_ERROR "unknown MODE ${MODE}")
endif()

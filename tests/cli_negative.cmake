# P1-9 CLI error-path checks. MODE selects the scenario; PROG, INPUT,
# OUTPUT, WORKDIR and EXPECTED_VERSION are required. Every scenario except
# "version" must fail with the expected error text and must not write the
# output file.
if(NOT DEFINED MODE OR NOT DEFINED PROG OR NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR
   NOT DEFINED WORKDIR OR NOT DEFINED EXPECTED_VERSION)
  message(FATAL_ERROR
    "MODE, PROG, INPUT, OUTPUT, WORKDIR, and EXPECTED_VERSION are required")
endif()

set(expect_success FALSE)
set(expected_text "")

if(MODE STREQUAL "unknown_flag")
  set(args "${INPUT}" -o "${OUTPUT}" --bogus)
  set(expected_text "unknown option --bogus")
elseif(MODE STREQUAL "duplicate_ascii")
  set(args "${INPUT}" -o "${OUTPUT}" --ascii --ascii)
  set(expected_text "ascii given more than once")
elseif(MODE STREQUAL "duplicate_double")
  set(args "${INPUT}" -o "${OUTPUT}" --double --double)
  set(expected_text "double given more than once")
elseif(MODE STREQUAL "output_missing_value")
  # "-o --ascii": the next token is an option, not a path, so this is a
  # missing value rather than an output file literally named "--ascii".
  set(args "${INPUT}" -o --ascii)
  set(expected_text "missing value for -o")
  file(REMOVE "${WORKDIR}/--ascii")
elseif(MODE STREQUAL "fill_holes_negative")
  set(args "${INPUT}" -o "${OUTPUT}" --fill-holes -1)
  set(expected_text "missing value for --fill-holes")
elseif(MODE STREQUAL "fill_all_alone")
  set(args "${INPUT}" -o "${OUTPUT}" --fill-all-boundaries)
  set(expected_text "--fill-all-boundaries needs --fill-holes")
elseif(MODE STREQUAL "fill_holes_non_numeric")
  set(args "${INPUT}" -o "${OUTPUT}" --fill-holes abc)
  set(expected_text "--fill-holes expects a non-negative integer")
elseif(MODE STREQUAL "nonexistent_input")
  set(args "${WORKDIR}/no_such_input_file.stl" -o "${OUTPUT}")
elseif(MODE STREQUAL "bad_output_extension")
  set(args "${INPUT}" -o "${OUTPUT}")
elseif(MODE STREQUAL "duplicate_weld")
  set(args "${INPUT}" -o "${OUTPUT}" --weld-duplicates --weld-duplicates)
  set(expected_text "weld-duplicates given more than once")
elseif(MODE STREQUAL "weld_epsilon_too_large")
  # The tetrahedron's edges are 1 and 1.41 long.
  set(args "${INPUT}" -o "${OUTPUT}" --weld-duplicates 0.9)
  set(expected_text "is too large for this mesh")
elseif(MODE STREQUAL "weld_negative_epsilon")
  # A negative epsilon starts with '-', so it is not consumed as the
  # optional value and is rejected as an unknown option.
  set(args "${INPUT}" -o "${OUTPUT}" --weld-duplicates -1)
  set(expected_text "unknown option -1")
elseif(MODE STREQUAL "version")
  set(args --version)
  set(expect_success TRUE)
else()
  message(FATAL_ERROR "unknown MODE ${MODE}")
endif()

file(REMOVE "${OUTPUT}")
execute_process(
  COMMAND "${PROG}" ${args}
  WORKING_DIRECTORY "${WORKDIR}"
  RESULT_VARIABLE code
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr)

set(combined "${stdout}\n${stderr}")

if(expect_success)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "expected --version to succeed\n${combined}")
  endif()
  string(STRIP "${stdout}" version_line)
  if(NOT version_line STREQUAL "meshready ${EXPECTED_VERSION}")
    message(FATAL_ERROR
      "expected 'meshready ${EXPECTED_VERSION}', got '${version_line}'")
  endif()
else()
  if(code EQUAL 0)
    message(FATAL_ERROR "expected failure for MODE=${MODE}\n${combined}")
  endif()
  if(NOT expected_text STREQUAL "")
    string(FIND "${combined}" "${expected_text}" found)
    if(found EQUAL -1)
      message(FATAL_ERROR "missing error text '${expected_text}'\n${combined}")
    endif()
  endif()
  if(EXISTS "${OUTPUT}")
    message(FATAL_ERROR "output was written even though MODE=${MODE} failed")
  endif()
  if(MODE STREQUAL "output_missing_value" AND EXISTS "${WORKDIR}/--ascii")
    message(FATAL_ERROR "an output file literally named --ascii was written")
  endif()
endif()

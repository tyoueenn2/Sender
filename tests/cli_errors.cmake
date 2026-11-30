function(expect_argument_error pattern)
  execute_process(COMMAND "${SENDER}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 5)
  if(NOT status STREQUAL "1" OR NOT error MATCHES "${pattern}")
    string(JOIN " " arguments ${ARGN})
    message(FATAL_ERROR "Command ${arguments} returned ${status}\nstdout: ${output}\nstderr: ${error}")
  endif()
endfunction()

expect_argument_error("Unknown capture method: unknown" --capture unknown)
expect_argument_error("Missing value after --capture" --capture)
expect_argument_error("FPS must be 0 or between" --fps 1e-20)
expect_argument_error("Invalid port" --port -4294967295)

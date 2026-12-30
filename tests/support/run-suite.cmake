# Runs one QtTest binary and asks it for two things: the exit status it gave, and
# the `Totals:` line QtTest prints after its last case.
#
#   cmake -P tests/support/run-suite.cmake -- <binary> [argument...]
#
# **An exit status alone cannot tell a suite that passed from one that stopped.**
# `~AppController` ends the process with status 0 when a task will not let go
# (MOLE-532), which is right for an application that is quitting. In a test binary
# it is the end of the suite, wherever the suite happened to be: on 2026-12-30
# tst_Walkthrough stopped at two thirds, every time, and ctest called it passed.
# See MOLE-558.
#
# Neither of the two shorter ways to ask works. ctest's PASS_REGULAR_EXPRESSION on
# the `Totals:` line makes it stop looking at the exit status, so a suite with a
# failing case would pass, and so would a leak reported after the totals. An exit
# handler in MoleTestMain.h is never reached, because `std::_Exit` runs none.
#
# CMake rather than shell because every platform that has ctest has it, and the
# suites are run on Windows as well.

set(command "")
set(collecting FALSE)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(index RANGE ${last})
    if(collecting)
        list(APPEND command "${CMAKE_ARGV${index}}")
    elseif("${CMAKE_ARGV${index}}" STREQUAL "--")
        set(collecting TRUE)
    endif()
endforeach()
if(NOT command)
    message(FATAL_ERROR "usage: cmake -P run-suite.cmake -- <binary> [argument...]")
endif()
list(GET command 0 binary)
get_filename_component(suite "${binary}" NAME)

# Both streams into one variable, which is what keeps them in the order they were
# written, and echoed as they arrive so a suite being watched can be watched.
execute_process(COMMAND ${command}
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE output
    ECHO_OUTPUT_VARIABLE
    ECHO_ERROR_VARIABLE)

# At the start of a line: a case may well print the word in the middle of one.
set(finished FALSE)
if("\n${output}" MATCHES "\nTotals: ")
    set(finished TRUE)
endif()

if(finished AND status STREQUAL "0")
    return()
endif()

# In the shape QtTest gives a failure, so whatever picks the FAIL lines out of a
# log picks this one out as well.
if(NOT finished)
    set(why "stopped before its last case: no Totals line, and it ended with: ${status}")
else()
    set(why "ran to its last case and ended with: ${status}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "FAIL!  : ${suite} ${why}")
message(FATAL_ERROR "${suite} did not pass")

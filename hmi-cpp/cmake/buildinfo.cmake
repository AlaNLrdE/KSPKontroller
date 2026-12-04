# Writes OUT (a header) with KSPHMI_BUILD = "<git short hash>[+] <commit date>", rewritten only when it changes, so a
# rebuild after a pull or a local edit shows the right build (user, 2026-12-04: "which build is the Mac running?").
# Run at build time: cmake -DSRC=<repo dir> -DOUT=<header> -P buildinfo.cmake. Without git: "unknown".
set(build "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${SRC}" log -1 --format=%h\ %cd --date=short
                  OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE rc ERROR_QUIET)
  if(rc EQUAL 0 AND head)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${SRC}" status --porcelain --untracked-files=no -- .
                    OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(dirty)
      string(REPLACE " " "+ " head "${head}")  # a "+" after the hash: built with local hmi-cpp changes
    endif()
    set(build "${head}")
  endif()
endif()
set(text "#pragma once\n#define KSPHMI_BUILD \"${build}\"\n")
if(EXISTS "${OUT}")
  file(READ "${OUT}" old)
endif()
if(NOT old STREQUAL text)
  file(WRITE "${OUT}" "${text}")
endif()

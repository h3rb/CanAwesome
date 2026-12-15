# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes BuildStamp.h: the pull request a build comes from and the day it was built, for the About dialog and the
# splash. src/core runs it with `cmake -P` on every build (target canawesome_buildstamp), so every build, by hand,
# build.ps1, package-windows.ps1 or CI, is stamped without anyone passing anything. The header is rewritten only
# when a value changes, so an unchanged build recompiles nothing.
#
# In:  SOURCE_DIR (the repository), OUTPUT (the header to write), TEMPLATE (BuildStamp.h.in).
# The pull request, first found wins:
#   1. CANAWESOME_BUILD_PR in the environment (a number), for automation that knows it;
#   2. GITHUB_REF in the environment, refs/pull/<n>/merge, in GitHub Actions pull request runs;
#   3. git: the newest "Merge pull request #<n>" on the first-parent line. When HEAD is that merge, the build is
#      exactly that PR; when commits follow it (a branch not merged yet), the short commit is added, "202+1a2b3c4".
# Without git or a merge the PR is left empty and only the commit, if any, is shown.

set(pr "")
set(commit "")
if(DEFINED ENV{CANAWESOME_BUILD_PR} AND "$ENV{CANAWESOME_BUILD_PR}" MATCHES "^[0-9]+$")
    set(pr "$ENV{CANAWESOME_BUILD_PR}")
elseif(DEFINED ENV{GITHUB_REF} AND "$ENV{GITHUB_REF}" MATCHES "^refs/pull/([0-9]+)/")
    set(pr "${CMAKE_MATCH_1}")
endif()

find_program(GIT_EXECUTABLE git)
if(GIT_EXECUTABLE)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
        WORKING_DIRECTORY "${SOURCE_DIR}" OUTPUT_VARIABLE head RESULT_VARIABLE failed
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT failed)
        string(SUBSTRING "${head}" 0 7 commit)
        if(pr STREQUAL "")
            execute_process(COMMAND "${GIT_EXECUTABLE}" log -1 --first-parent --merges "--grep=^Merge pull request #" --format=%H%x09%s HEAD
                WORKING_DIRECTORY "${SOURCE_DIR}" OUTPUT_VARIABLE merge RESULT_VARIABLE failed
                OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(NOT failed AND merge MATCHES "^([0-9a-f]+)\tMerge pull request #([0-9]+)")
                set(pr "${CMAKE_MATCH_2}")
                if(NOT CMAKE_MATCH_1 STREQUAL head)
                    string(APPEND pr "+${commit}")
                endif()
            endif()
        endif()
    endif()
endif()

# The day, in UTC so a build reads the same wherever it is made. Only the day: a time would change every build
# and recompile what includes the header.
string(TIMESTAMP date "%Y-%m-%d" UTC)

set(CANAWESOME_BUILD_PR "${pr}")
set(CANAWESOME_BUILD_COMMIT "${commit}")
set(CANAWESOME_BUILD_DATE "${date}")
configure_file("${TEMPLATE}" "${OUTPUT}" @ONLY)

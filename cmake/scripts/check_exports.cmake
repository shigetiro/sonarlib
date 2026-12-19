# SPDX-License-Identifier: GPL-3.0-or-later
# The abi_exports test: libsonar exports exactly the names its installed headers declare SL_API, and those are the
# names abi/libsonar.exports records, so that any change to the exported set is deliberate and shows in review.
#
# cmake -DNM=<nm> -DLIBRARY=<libsonar> -DLIST=<abi/libsonar.exports> -DSOURCE_DIR=<sonarlib's source>
#       -DHEADER_DIRS=<the public header directories, relative, joined with |> -P check_exports.cmake
cmake_minimum_required(VERSION 3.25)

# The exported names: the dynamic symbol table's defined ones.
execute_process(COMMAND "${NM}" -D --defined-only -P "${LIBRARY}" RESULT_VARIABLE result OUTPUT_VARIABLE output
                ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "abi_exports: ${NM} could not read ${LIBRARY} (${result}):\n${error}")
endif()
string(REPLACE "\n" ";" lines "${output}")
set(exported "")
foreach(line IN LISTS lines)
    if(line MATCHES "^([^ ]+) ")
        list(APPEND exported "${CMAKE_MATCH_1}")
    endif()
endforeach()

# The declared names: a declaration that starts its line with SL_API, in the public headers outside sonar/base/ and
# sonar/dev/. A function's name is the one before its first parenthesis, a variable's the last before its semicolon.
string(REPLACE "|" ";" header_dirs "${HEADER_DIRS}")
set(declared "")
foreach(dir IN LISTS header_dirs)
    file(GLOB_RECURSE headers "${SOURCE_DIR}/${dir}/sonar/*.h")
    list(FILTER headers EXCLUDE REGEX "/sonar/(base|dev)/")
    foreach(header IN LISTS headers)
        file(READ "${header}" text)
        # Brackets would stop CMake splitting the matches into a list.
        string(REPLACE "[" "<" text "${text}")
        string(REPLACE "]" ">" text "${text}")
        string(REGEX MATCHALL "\nSL_API[^;{]*" declarations "\n${text}")
        foreach(declaration IN LISTS declarations)
            string(REGEX REPLACE "SL_DEPRECATED\\(\"[^\"]*\"\\)|SL_PRINTF_LIKE\\([^)]*\\)" "" declaration
                   "${declaration}")
            if(declaration MATCHES "([A-Za-z_][A-Za-z0-9_]*)[ \t\n]*\\(")
                list(APPEND declared "${CMAKE_MATCH_1}")
            elseif(declaration MATCHES "([A-Za-z_][A-Za-z0-9_]*)[ \t\n]*$")
                list(APPEND declared "${CMAKE_MATCH_1}")
            else()
                message(FATAL_ERROR "abi_exports: no name in this declaration of ${header}:${declaration}")
            endif()
        endforeach()
    endforeach()
endforeach()

# The recorded names: the list's lines other than comments and blank ones.
file(STRINGS "${LIST}" recorded REGEX "^[^#]")

foreach(set exported declared recorded)
    list(REMOVE_DUPLICATES ${set})
    list(SORT ${set})
endforeach()

# The names in `a` that `b` lacks, as indented lines.
function(missing out a b)
    set(names "")
    foreach(name IN LISTS ${a})
        if(NOT name IN_LIST ${b})
            string(APPEND names "\n  ${name}")
        endif()
    endforeach()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

set(failures "")
missing(names exported declared)
if(names)
    string(APPEND failures "\nlibsonar exports names that no installed header declares with SL_API:${names}")
endif()
missing(names declared exported)
if(names)
    string(APPEND failures "\ninstalled headers declare names with SL_API that libsonar does not export:${names}")
endif()
missing(names exported recorded)
if(names)
    string(APPEND failures "\nlibsonar exports names that ${LIST} does not record; add them to it:${names}")
endif()
missing(names recorded exported)
if(names)
    string(APPEND failures "\nlibsonar no longer exports names that ${LIST} records. Taking a name away breaks the ABI:"
           " before 1.0 only in a new minor version, from 1.0 only in a new major one, with CHANGELOG.md saying so;"
           " then take them off the list:${names}")
endif()
if(failures)
    message(FATAL_ERROR "abi_exports:${failures}")
endif()
list(LENGTH exported count)
message(STATUS "abi_exports: libsonar exports the ${count} names its headers declare and ${LIST} records")

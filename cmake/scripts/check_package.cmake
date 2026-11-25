# SPDX-License-Identifier: GPL-3.0-or-later
# The package test: installs this build of sonarlib into the build tree, then configures, builds and runs
# tests/package against it with find_package, as a port's build would.
#
# cmake -DBUILD_DIR=<build> -DCONFIG=<config> -DSOURCE=<tests/package> -DGENERATOR=<generator>
#       -DC_COMPILER=<cc> -DCXX_COMPILER=<c++> -DC_FLAGS=<flags> -DCXX_FLAGS=<flags> -DLINKER_FLAGS=<flags>
#       -DVERSION=<sonarlib's version> -DBINDIR=<the install's bin directory, relative>
#       -P check_package.cmake

set(root "${BUILD_DIR}/package-test")
set(prefix "${root}/prefix")
set(build "${root}/build")
file(REMOVE_RECURSE "${root}")

function(run what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "package test: ${what} failed (${result}):\n${output}")
    endif()
endfunction()

if(CONFIG)
    set(config_args --config "${CONFIG}")
endif()
run("installing sonarlib" "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${prefix}" ${config_args})
# Only the stable C headers install: not base's internals (sonar/base/), not the test and measurement tools' headers
# (sonar/dev/), and no C++ headers.
file(GLOB_RECURSE unstable RELATIVE "${prefix}" "${prefix}/include/sonar/base/*" "${prefix}/include/sonar/dev/*"
     "${prefix}/include/*.hpp")
if(unstable)
    message(FATAL_ERROR "package test: headers outside the stable set were installed: ${unstable}")
endif()
# The installed tools run from the prefix and name the version.
foreach(tool sl-schema sl-seam-audit sl-disc sl-card sl-package)
    execute_process(COMMAND "${prefix}/${BINDIR}/${tool}" --version RESULT_VARIABLE result OUTPUT_VARIABLE output
                    ERROR_VARIABLE output)
    if(NOT result EQUAL 0 OR NOT output STREQUAL "${tool} ${VERSION}\n")
        message(FATAL_ERROR "package test: the installed ${tool} --version gave ${result}:\n${output}")
    endif()
endforeach()
# The port builds with the same compilers and sanitizer flags, so it links the installed static libraries.
run("configuring the port" "${CMAKE_COMMAND}" -S "${SOURCE}" -B "${build}" -G "${GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-DCMAKE_BUILD_TYPE=${CONFIG}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_C_FLAGS=${C_FLAGS}" "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}" "-DCMAKE_EXE_LINKER_FLAGS=${LINKER_FLAGS}")
run("building the port" "${CMAKE_COMMAND}" --build "${build}" ${config_args})
file(GLOB_RECURSE program "${build}/package_test" "${build}/package_test.exe")
if(NOT program)
    message(FATAL_ERROR "package test: the port's program was not built")
endif()
list(GET program 0 program)
run("running the port" "${program}")
message(STATUS "package test: found, built and ran against ${prefix}")

# SPDX-License-Identifier: GPL-3.0-or-later
# The package test: installs this build of sonarlib into the build tree, then configures, builds and runs
# tests/package against it with find_package, as a port's build would. For a shared build it also checks that
# libsonar installed in place of the static libraries and, with pkg-config, builds and runs a program from
# sonarlib.pc.
#
# cmake -DBUILD_DIR=<build> -DCONFIG=<config> -DSOURCE=<tests/package> -DGENERATOR=<generator>
#       -DC_COMPILER=<cc> -DCXX_COMPILER=<c++> -DC_FLAGS=<flags> -DCXX_FLAGS=<flags> -DLINKER_FLAGS=<flags>
#       -DVERSION=<sonarlib's version> -DBINDIR=<the install's bin directory, relative> -DLIBDIR=<its lib directory>
#       -DSHARED=<ON for a shared build> -DSOVERSION=<libsonar's> -DPKG_CONFIG=<pkg-config, or empty>
#       -P check_package.cmake
cmake_minimum_required(VERSION 3.25)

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
# The installed tools run from the prefix and name the version (when SONAR_BUILD_TOOLS is ON).
if(NOT DEFINED BUILD_TOOLS OR BUILD_TOOLS)
    foreach(tool sl-schema sl-seam-audit sl-disc sl-card sl-package)
        set(tool_bin "${prefix}/${BINDIR}/${tool}")
        if(CMAKE_HOST_WIN32 AND EXISTS "${tool_bin}.exe")
            set(tool_bin "${tool_bin}.exe")
        endif()
        execute_process(COMMAND "${tool_bin}" --version RESULT_VARIABLE result OUTPUT_VARIABLE output
                        ERROR_VARIABLE output)
        string(REPLACE "\r\n" "\n" output "${output}")
        if(NOT result EQUAL 0 OR NOT output STREQUAL "${tool} ${VERSION}\n")
            message(FATAL_ERROR "package test: the installed ${tool} --version gave ${result}:\n${output}")
        endif()
    endforeach()
endif()
# A shared build installs libsonar under its version's name and none of the static libraries it holds.
if(SHARED)
    file(GLOB statics "${prefix}/${LIBDIR}/*sonar_core*" "${prefix}/${LIBDIR}/*sonar_kit_vi*")
    if(statics)
        message(FATAL_ERROR "package test: a shared build installed static libraries that libsonar holds: ${statics}")
    endif()
    if(CMAKE_HOST_UNIX AND NOT CMAKE_HOST_APPLE AND NOT EXISTS "${prefix}/${LIBDIR}/libsonar.so.${SOVERSION}")
        message(FATAL_ERROR "package test: no ${LIBDIR}/libsonar.so.${SOVERSION} was installed")
    endif()
endif()
# The port builds with the same compilers and sanitizer flags, so it links the installed libraries.
set(expect_tools ON)
if(DEFINED BUILD_TOOLS AND NOT BUILD_TOOLS)
    set(expect_tools OFF)
endif()
run("configuring the port" "${CMAKE_COMMAND}" -S "${SOURCE}" -B "${build}" -G "${GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-DCMAKE_BUILD_TYPE=${CONFIG}" "-DSONARLIB_EXPECT_SHARED=${SHARED}"
    "-DSONARLIB_EXPECT_TOOLS=${expect_tools}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_C_FLAGS=${C_FLAGS}" "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}" "-DCMAKE_EXE_LINKER_FLAGS=${LINKER_FLAGS}")
run("building the port" "${CMAKE_COMMAND}" --build "${build}" ${config_args})
file(GLOB_RECURSE program "${build}/package_test" "${build}/package_test.exe")
if(NOT program)
    message(FATAL_ERROR "package test: the port's program was not built")
endif()
list(GET program 0 program)
run("running the port" "${program}")

# pkg-config finds libsonar through the installed sonarlib.pc, and a C program built with only its flags runs.
if(SHARED AND PKG_CONFIG)
    set(pc_env "${CMAKE_COMMAND}" -E env "PKG_CONFIG_PATH=${prefix}/${LIBDIR}/pkgconfig" --unset=PKG_CONFIG_LIBDIR
        --unset=PKG_CONFIG_SYSROOT_DIR)
    execute_process(COMMAND ${pc_env} "${PKG_CONFIG}" --modversion sonarlib RESULT_VARIABLE result
                    OUTPUT_VARIABLE pc_version ERROR_VARIABLE pc_version OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT result EQUAL 0 OR NOT pc_version STREQUAL "${VERSION}")
        message(FATAL_ERROR "package test: pkg-config's sonarlib is '${pc_version}' (${result}), not ${VERSION}")
    endif()
    execute_process(COMMAND ${pc_env} "${PKG_CONFIG}" --cflags --libs sonarlib RESULT_VARIABLE result
                    OUTPUT_VARIABLE pc_flags ERROR_VARIABLE pc_flags OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "package test: pkg-config gave no flags for sonarlib (${result}):\n${pc_flags}")
    endif()
    separate_arguments(pc_flags UNIX_COMMAND "${pc_flags}")
    separate_arguments(c_flags UNIX_COMMAND "${C_FLAGS} ${LINKER_FLAGS}")
    set(pc_program "${build}/pkgconfig_test")
    run("building a program with pkg-config's flags" "${C_COMPILER}" ${c_flags} "${SOURCE}/pkgconfig.c" ${pc_flags}
        "-Wl,-rpath,${prefix}/${LIBDIR}" -o "${pc_program}")
    run("running the program built with pkg-config's flags" "${pc_program}")
endif()
message(STATUS "package test: found, built and ran against ${prefix}")

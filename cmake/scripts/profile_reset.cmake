# SPDX-License-Identifier: GPL-3.0-or-later
# The first run of a profile-guided build's training (cmake/SonarProfile.cmake):
#   cmake -DDIR=<SONAR_PROFILE_DIR> -P profile_reset.cmake
# Removes every count file under DIR, GCC's .gcda and Clang's .profraw, which the runs before the training wrote: the
# build's own tools as it builds, other tests, an earlier training. A GENERATE build adds each run's counts to those
# already there, and counts of code changed since were built from another source, so without this the USE build would
# read them all. Nothing else under DIR is touched.
cmake_minimum_required(VERSION 3.25)

if("${DIR}" STREQUAL "")
    message(FATAL_ERROR "profile_reset: DIR is not set")
endif()
file(GLOB_RECURSE counts "${DIR}/*.gcda" "${DIR}/*.profraw")
list(LENGTH counts found)
if(counts)
    file(REMOVE ${counts})
endif()
message("profile_reset: removed ${found} count files from ${DIR}")

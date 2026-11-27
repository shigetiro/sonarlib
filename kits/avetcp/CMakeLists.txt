# SPDX-License-Identifier: GPL-3.0-or-later
# AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter, on core's network: its sockets, its name
# lookups and its set-up, under AVE-TCP's names, for any port whose game links it. Depends on core.
add_library(sonar_kit_avetcp STATIC src/dns.cpp src/kit.cpp src/setup.cpp src/tcp.cpp src/udp.cpp)
add_library(sonar::kit_avetcp ALIAS sonar_kit_avetcp)
target_include_directories(sonar_kit_avetcp PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_avetcp PUBLIC sonar::core)
sl_target_defaults(sonar_kit_avetcp)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_avetcp TIER unit SOURCES tests/avetcp_test.cpp tests/avetcp_c.c LIBRARIES sonar::kit_avetcp)
    if(TARGET kit_avetcp)
        # The tests call the kit's functions through its own declarations of AVE-TCP's names.
        target_include_directories(kit_avetcp PRIVATE src)
    endif()
endif()

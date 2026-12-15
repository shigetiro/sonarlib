# SPDX-License-Identifier: GPL-3.0-or-later
# AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter, on core's network: its sockets, its name
# lookups and its set-up, under AVE-TCP's names, for any port whose game links it. Depends on core.
sonar_add_kit(avetcp
    SOURCES src/dns.cpp src/kit.cpp src/setup.cpp src/tcp.cpp src/udp.cpp
    DEFINES_FOREIGN_ABI
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_avetcp TIER unit SOURCES tests/avetcp_test.cpp tests/avetcp_c.c LIBRARIES sonar::kit_avetcp)
    if(TARGET kit_avetcp)
        # The tests call the kit's functions through its own declarations of AVE-TCP's names.
        target_include_directories(kit_avetcp PRIVATE src)
    endif()
endif()

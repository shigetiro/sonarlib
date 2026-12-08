# SPDX-License-Identifier: GPL-3.0-or-later
# Whole programs on the stable API, which the guides point to and the tests run headless (tests/CMakeLists.txt). Each
# links sonar::sonar as a port's build does, which in a shared build is libsonar, so they use only what it exports.
#
#   first        the getting-started guide's program: callback mode, a window, the GPU sink
#   game_thread  game-thread mode, as a source port runs: the game's main on a game thread, the main thread presents
#   saves        the file system and the save store, with a section migrated from an older version

foreach(example IN ITEMS first game_thread saves console_first)
    add_executable(sonar_example_${example} ${example}/main.c)
    set_target_properties(sonar_example_${example} PROPERTIES OUTPUT_NAME ${example})
    target_link_libraries(sonar_example_${example} PRIVATE sonar::sonar)
    sl_target_defaults(sonar_example_${example})
endforeach()

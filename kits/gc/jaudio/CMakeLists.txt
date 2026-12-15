# SPDX-License-Identifier: GPL-3.0-or-later
# The JAudio DSP microcode rendered on the host (jaudio/dsp.h), the Nas_* engine's audio ROM laid out for the host
# (jaudio/nas_rom.h), and JAudio1's banks and wave sets laid out for the host (jaudio/jaudio1.h). Depends on core only.
sonar_add_kit(jaudio
    SOURCES src/dsp.cpp src/jaudio1.cpp src/jaudio2.cpp src/nas_rom.cpp
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_jaudio TIER unit SOURCES tests/dsp_test.cpp tests/dsp_c.c tests/jaudio1_test.cpp
                tests/jaudio2_test.cpp tests/nas_rom_test.cpp LIBRARIES sonar::kit_jaudio)
endif()

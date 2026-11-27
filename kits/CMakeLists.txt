# SPDX-License-Identifier: GPL-3.0-or-later
# Middleware kits: each replaces a middleware library's hardware-facing backend with core calls.
add_subdirectory(card)
add_subdirectory(dolphin_os)
add_subdirectory(emu64)
add_subdirectory(jaudio)
add_subdirectory(jsys)
add_subdirectory(musyx)
add_subdirectory(ninja)
add_subdirectory(pad)
add_subdirectory(vi)
# Last: it rests on the SDK kits above.
add_subdirectory(dolphin_sdk)

# SPDX-License-Identifier: GPL-3.0-or-later
# GameCube / Wii SDK and console-specific middleware kits.
add_subdirectory(avetcp)
add_subdirectory(card)
add_subdirectory(dolphin_os)
add_subdirectory(emu64)
add_subdirectory(j3d)
add_subdirectory(jaudio)
add_subdirectory(jsys)
add_subdirectory(musyx)
add_subdirectory(newsyx)
add_subdirectory(pad)
add_subdirectory(vi)
# Last of built-in SDK kits: it rests on the SDK kits above.
add_subdirectory(dolphin_sdk)

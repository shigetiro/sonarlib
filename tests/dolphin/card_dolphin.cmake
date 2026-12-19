# SPDX-License-Identifier: GPL-3.0-or-later
# sl-card's cards against Dolphin's own card code: Dolphin's image and GCI folder imported and their files extracted
# byte for byte, sl-card's exports valid in Dolphin with the same files, an export of an export the same bytes, GCS
# and SAV files added, and the game's own writes through kits/card exported.
#
# cmake -DFIXTURES=<card_fixtures> -DSL_CARD=<sl-card> -DCHECKER=<card_checker> -DWORK_DIR=<dir> -P card_dolphin.cmake
cmake_minimum_required(VERSION 3.25)

foreach(var FIXTURES SL_CARD CHECKER WORK_DIR)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "card_dolphin.cmake: ${var} is not set")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/in" "${WORK_DIR}/converted")
set(w "${WORK_DIR}")

# Runs a command that must exit 0; its standard output is left in `output`.
function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        list(JOIN ARGN " " command)
        message(FATAL_ERROR "${command} exited ${result}:\n${out}${err}")
    endif()
    set(output "${out}" PARENT_SCOPE)
endfunction()

# sl-card on a store in the work directory.
function(sl_card store)
    run("${SL_CARD}" --saves "${w}/${store}" ${ARGN})
endfunction()

# A file's bytes in hexadecimal, with its directory entry's first block (bytes 0x36 and 0x37) left out when
# `first_block` is false.
function(read_gci path first_block out)
    file(READ "${path}" hex HEX)
    if(NOT first_block)
        string(SUBSTRING "${hex}" 0 108 head)
        string(SUBSTRING "${hex}" 112 -1 tail)
        set(hex "${head}${tail}")
    endif()
    set(${out} "${hex}" PARENT_SCOPE)
endfunction()

function(names folder out)
    file(GLOB found LIST_DIRECTORIES false RELATIVE "${folder}" "${folder}/*")
    list(SORT found)
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Two folders hold the same file names, and each file the same bytes, but for first blocks when `first_block` is
# false.
function(same_folders a b first_block)
    names("${a}" a_names)
    names("${b}" b_names)
    if(NOT a_names OR NOT a_names STREQUAL b_names)
        message(FATAL_ERROR "${a} holds '${a_names}', ${b} holds '${b_names}'")
    endif()
    foreach(name IN LISTS a_names)
        read_gci("${a}/${name}" ${first_block} a_bytes)
        read_gci("${b}/${name}" ${first_block} b_bytes)
        if(NOT a_bytes STREQUAL b_bytes)
            message(FATAL_ERROR "${a}/${name} and ${b}/${name} differ")
        endif()
    endforeach()
endfunction()

# Dolphin's Open finds no issue in an image, and names its files as the files in `folder`.
function(dolphin_check image folder)
    run("${CHECKER}" check "${image}")
    if(output MATCHES "issue: ")
        message(FATAL_ERROR "Dolphin finds an issue in ${image}:\n${output}")
    endif()
    string(REGEX MATCHALL "slot [0-9]+: [^\n]*" lines "${output}")
    set(checked "")
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "^slot [0-9]+: " "" name "${line}")
        list(APPEND checked "${name}")
    endforeach()
    list(SORT checked)
    names("${folder}" expected)
    if(NOT checked STREQUAL expected)
        message(FATAL_ERROR "Dolphin names the files of ${image} '${checked}', ${folder} holds '${expected}'")
    endif()
endfunction()

# 1. Dolphin's own files: three GCIs, and the GCS and SAV Dolphin writes of one, with the GCI it reads from each.
run("${FIXTURES}" gci "${w}/in")
run("${CHECKER}" convert "${w}/in/three.gci" gcs "${w}/in/three.gcs")
run("${CHECKER}" convert "${w}/in/three.gci" sav "${w}/in/three.sav")
run("${CHECKER}" convert "${w}/in/three.gcs" gci "${w}/converted/gcs.gci")
run("${CHECKER}" convert "${w}/in/three.sav" gci "${w}/converted/sav.gci")

# 2. Dolphin's image, its first file removed and imported again: fragmented, the copy counters raised.
run("${CHECKER}" make "${w}/dolphin.raw" 16 "${w}/in/one.gci" "${w}/in/three.gci" "${w}/in/nine.gci" -0
    "${w}/in/one.gci")

# 3. Image in: what sl-card extracts is what Dolphin exports.
sl_card(saves import card-a "${w}/dolphin.raw")
sl_card(saves extract card-a "${w}/extracted")
run("${CHECKER}" export "${w}/dolphin.raw" "${w}/dolphin-export")
same_folders("${w}/extracted" "${w}/dolphin-export" TRUE)

# 4. Image out: valid in Dolphin, with the same files but for where their blocks are.
sl_card(saves export card-a "${w}/export.raw")
dolphin_check("${w}/export.raw" "${w}/extracted")
run("${CHECKER}" export "${w}/export.raw" "${w}/export-dolphin")
same_folders("${w}/extracted" "${w}/export-dolphin" FALSE)

# 5. Deterministic export: the export through a second card gives the same bytes.
sl_card(saves import card-b "${w}/export.raw")
sl_card(saves export card-b "${w}/export-again.raw")
file(SHA256 "${w}/export.raw" first)
file(SHA256 "${w}/export-again.raw" again)
if(NOT first STREQUAL again)
    message(FATAL_ERROR "export.raw and export-again.raw differ")
endif()

# 6. A GCI folder: Dolphin's files in, the same files out into a folder made empty first, and extracting over the
# folder leaves it as it was.
sl_card(saves import card-c "${w}/dolphin-export")
file(REMOVE_RECURSE "${w}/folder-extracted")
file(MAKE_DIRECTORY "${w}/folder-extracted")
sl_card(saves extract card-c "${w}/folder-extracted")
same_folders("${w}/dolphin-export" "${w}/folder-extracted" TRUE)
file(COPY "${w}/dolphin-export/" DESTINATION "${w}/dolphin-export-before")
sl_card(saves extract card-c "${w}/dolphin-export" --replace)
same_folders("${w}/dolphin-export-before" "${w}/dolphin-export" TRUE)

# 7. GCS and SAV: each added to an empty card extracts as the GCI Dolphin reads from it.
foreach(kind gcs sav)
    sl_card(saves new card-${kind})
    sl_card(saves add card-${kind} "${w}/in/three.${kind}")
    sl_card(saves extract card-${kind} "${w}/${kind}-extracted")
    names("${w}/${kind}-extracted" extracted)
    list(LENGTH extracted count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "card-${kind} extracts '${extracted}'")
    endif()
    read_gci("${w}/${kind}-extracted/${extracted}" TRUE extracted_bytes)
    read_gci("${w}/converted/${kind}.gci" TRUE converted_bytes)
    if(NOT extracted_bytes STREQUAL converted_bytes)
        message(FATAL_ERROR "${w}/${kind}-extracted/${extracted} is not the GCI Dolphin reads from three.${kind}")
    endif()
endforeach()

# 8. The game's own writes, through kits/card: each card's export valid in Dolphin, with the files sl-card extracts
# but for where their blocks are.
run("${FIXTURES}" kit "${w}/game-saves")
foreach(card card-a card-b)
    sl_card(game-saves export ${card} "${w}/game-${card}.raw")
    sl_card(game-saves extract ${card} "${w}/game-${card}-extracted")
    dolphin_check("${w}/game-${card}.raw" "${w}/game-${card}-extracted")
    run("${CHECKER}" export "${w}/game-${card}.raw" "${w}/game-${card}-dolphin")
    same_folders("${w}/game-${card}-extracted" "${w}/game-${card}-dolphin" FALSE)
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")

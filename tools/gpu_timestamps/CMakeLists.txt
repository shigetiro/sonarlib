# SPDX-License-Identifier: GPL-3.0-or-later
# gpu_timestamps: a Vulkan layer that stamps each primary command buffer with the
# GPU's clock, and gpu_timestamps.py, which runs a program under it and reads its rows. Linux and Vulkan only, built
# when the Vulkan headers are found, and never installed. The layer, its manifest and the script are written to one
# directory, the layer's: VK_ADD_LAYER_PATH names it, and the script finds the manifest beside itself.
find_path(SONAR_VULKAN_LAYER_INCLUDE_DIR vulkan/vk_layer.h)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT SONAR_VULKAN_LAYER_INCLUDE_DIR)
    message(STATUS "gpu_timestamps: not built, as it needs Linux and vulkan/vk_layer.h")
    return()
endif()
add_library(sl_gpu_timestamps MODULE layer.c)
set_target_properties(sl_gpu_timestamps PROPERTIES OUTPUT_NAME VkLayer_sonar_gpu_timestamps
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" C_VISIBILITY_PRESET hidden)
target_include_directories(sl_gpu_timestamps PRIVATE "${SONAR_VULKAN_LAYER_INCLUDE_DIR}")
target_link_libraries(sl_gpu_timestamps PRIVATE Threads::Threads)
sl_target_defaults(sl_gpu_timestamps)
# The manifest names the layer's built path, known only at generation.
set(SL_GPU_TIMESTAMPS_LIBRARY "$<TARGET_FILE:sl_gpu_timestamps>")
configure_file(VkLayer_sonar_gpu_timestamps.json.in VkLayer_sonar_gpu_timestamps.json.in @ONLY)
configure_file(gpu_timestamps.py gpu_timestamps.py.in COPYONLY)
foreach(file VkLayer_sonar_gpu_timestamps.json gpu_timestamps.py)
    file(GENERATE OUTPUT "$<TARGET_FILE_DIR:sl_gpu_timestamps>/${file}" INPUT "${CMAKE_CURRENT_BINARY_DIR}/${file}.in")
endforeach()

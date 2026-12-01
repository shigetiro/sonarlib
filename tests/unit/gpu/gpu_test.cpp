// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU layer without a device: format sizes and the descriptors create_device refuses before it looks for a
// GPU. The gpu tier (tests/gpu) covers devices.
#include <gpu/device.hpp>

#include "sl_test.hpp"

#include <cstdint>

namespace gpu = sonar::gpu;

TEST_CASE("gpu: format sizes") {
    CHECK_EQ(gpu::format_info(gpu::Format::invalid).block_bytes, 0u);
    CHECK_EQ(gpu::format_info(gpu::Format::count).block_bytes, 0u);
    CHECK_EQ(gpu::format_info(gpu::Format::rgba8_unorm).block_bytes, 4u);
    CHECK_EQ(gpu::format_info(gpu::Format::rgba32_float).block_bytes, 16u);
    CHECK(gpu::format_info(gpu::Format::d24_unorm_s8_uint).depth);
    CHECK(gpu::format_info(gpu::Format::d24_unorm_s8_uint).stencil);
    CHECK(!gpu::format_info(gpu::Format::d32_float).stencil);
    CHECK(!gpu::format_info(gpu::Format::bgra8_srgb).depth);
    for (uint32_t i = 1; i < static_cast<uint32_t>(gpu::Format::count); ++i) {
        const gpu::FormatInfo info = gpu::format_info(static_cast<gpu::Format>(i));
        CHECK(info.block_bytes != 0);
        CHECK(info.block_size == 1 || info.block_size == 4);
    }

    CHECK_EQ(gpu::format_bytes(gpu::Format::rgba8_unorm, 8, 4), 128u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::b5g6r5_unorm, 3, 3), 18u);
    // Compressed formats round up to whole 4x4 blocks.
    CHECK_EQ(gpu::format_bytes(gpu::Format::bc1_unorm, 4, 4), 8u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::bc1_unorm, 5, 1), 16u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::bc3_unorm, 8, 8), 64u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::bc7_unorm, 8, 4), 32u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::rg32_float, 3, 2), 48u);
    CHECK_EQ(gpu::format_bytes(gpu::Format::invalid, 4, 4), 0u);
    // Sizes past 4 GiB are refused, not wrapped.
    CHECK_EQ(gpu::format_bytes(gpu::Format::rgba32_float, 65536, 65536), 0u);
}

TEST_CASE("gpu: create_device refuses before looking for a GPU") {
    gpu::Device* device = reinterpret_cast<gpu::Device*>(uintptr_t{1});
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::gl;
    CHECK_EQ(gpu::create_device(desc, &device), SL_ERROR_UNSUPPORTED);
    CHECK(device == nullptr);
    desc.backend = static_cast<gpu::Backend>(7);
    CHECK_EQ(gpu::create_device(desc, &device), SL_ERROR_INVALID_ARGUMENT);
    desc.backend = gpu::Backend::any;
    desc.shader_formats = 0x80;
    CHECK_EQ(gpu::create_device(desc, &device), SL_ERROR_INVALID_ARGUMENT);
    CHECK(device == nullptr);
    desc.shader_formats = 0;
    CHECK_EQ(gpu::create_device(desc, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

// The overlay's GPU renderer drawing into an offscreen target, as it draws over a swapchain image: the viewport
// scaled to the target, vertex colors, premultiplied alpha blending as RmlUi's colors are, clip rectangles, whole and
// partial texture updates, textures resized under their id, unknown and destroyed textures, and every object released.
// Needs a GPU the sdlgpu backend can use; without one every case fails rather than skips (validation.md, gpu tier).
#include <gpu/device.hpp>

#include "render/ui_renderer.hpp"

#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>

namespace gpu = sonar::gpu;
namespace ui = sonar::ui;
using sonar::render::UiRenderer;

namespace {

gpu::Device* open() {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.debug = true;
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    return device;
}

// The target is twice the overlay's viewport, which sits at (10, 20) in the draw data's coordinates.
constexpr uint32_t target_w = 64, target_h = 32;
constexpr float origin_x = 10, origin_y = 20, view_w = 32, view_h = 16;

// Colors as the draw data holds them, ABGR in memory order RGBA, premultiplied: half green is green 128 at alpha 128.
constexpr uint32_t white = 0xffffffff, red = 0xff0000ff, half_green = 0x80008000, half_blue = 0x80800000;

struct Rgba {
    uint8_t r, g, b, a;
};

// Geometry for one frame: quads, each its own command.
struct Frame {
    ui::UiVertex vertices[64];
    uint16_t indices[96];
    ui::UiCommand commands[16];
    uint32_t vertex_count = 0, index_count = 0, command_count = 0;

    // A quad over viewport units (x0, y0)-(x1, y1) with uv 0 to 1, clipped to clip (relative to the viewport).
    void quad(float x0, float y0, float x1, float y1, uint32_t color, uint64_t texture,
              const float (&clip)[4] = {0, 0, view_w, view_h}) {
        const uint32_t base = vertex_count;
        const float ax = origin_x + x0, ay = origin_y + y0, bx = origin_x + x1, by = origin_y + y1;
        vertices[vertex_count++] = {ax, ay, 0, 0, color};
        vertices[vertex_count++] = {bx, ay, 1, 0, color};
        vertices[vertex_count++] = {bx, by, 1, 1, color};
        vertices[vertex_count++] = {ax, by, 0, 1, color};
        ui::UiCommand& c = commands[command_count++];
        c = {{clip[0], clip[1], clip[2], clip[3]}, texture, index_count, 6, base};
        for (uint16_t i : {uint16_t{0}, uint16_t{1}, uint16_t{2}, uint16_t{0}, uint16_t{2}, uint16_t{3}})
            indices[index_count++] = i; // vertex_offset adds the quad's base
    }

    ui::UiDrawData data() const {
        ui::UiDrawData d{};
        d.vertices = vertices;
        d.vertex_count = vertex_count;
        d.indices = indices;
        d.index_count = index_count;
        d.commands = commands;
        d.command_count = command_count;
        d.display_pos[0] = origin_x;
        d.display_pos[1] = origin_y;
        d.display_size[0] = view_w;
        d.display_size[1] = view_h;
        return d;
    }
};

// Clears the target to opaque black, draws the renderer's last geometry over it and reads it back.
void draw_and_read(gpu::Device& device, UiRenderer& renderer, gpu::Texture* target, Rgba (&out)[target_h][target_w]) {
    gpu::CommandBuffer* cmd = device.acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPassDesc clear{};
    clear.color[0] = {target, 0, 0, gpu::LoadOp::clear, gpu::StoreOp::store, {0, 0, 0, 1}, nullptr, false, false};
    clear.color_count = 1;
    gpu::RenderPass* pass = device.begin_render_pass(cmd, clear);
    REQUIRE(pass != nullptr);
    device.end_render_pass(pass);
    renderer.draw_over(cmd, target, target_w, target_h);
    gpu::Fence* fence = device.submit_with_fence(cmd);
    REQUIRE(fence != nullptr);
    CHECK(device.wait(fence));
    device.release(fence);
    gpu::TextureRegion region{};
    region.texture = target;
    region.width = target_w;
    region.height = target_h;
    REQUIRE_EQ(gpu::read_texture(device, region, out, 0), SL_OK);
}

void check_pixel(const Rgba (&image)[target_h][target_w], uint32_t x, uint32_t y, Rgba want) {
    const Rgba got = image[y][x];
    const auto near = [](uint8_t a, uint8_t b) { return std::abs(int{a} - int{b}) <= 2; };
    if (!near(got.r, want.r) || !near(got.g, want.g) || !near(got.b, want.b) || !near(got.a, want.a)) {
        CHECK_EQ(got.r, want.r);
        CHECK_EQ(got.g, want.g);
        CHECK_EQ(got.b, want.b);
        CHECK_EQ(got.a, want.a);
    }
}

ui::UiTexture whole(uint64_t id, uint32_t width, uint32_t height, const uint32_t* pixels) {
    return {id, 1, width, height, reinterpret_cast<const uint8_t*>(pixels), 0, 0, width, height};
}

} // namespace

TEST_CASE("gpu: the overlay's renderer draws its geometry over a target") {
    gpu::Device* device = open();
    {
        UiRenderer renderer(*device);
        REQUIRE(renderer.init());
        gpu::TextureDesc desc{};
        desc.format = gpu::Format::rgba8_unorm;
        desc.usage = gpu::texture_color_target;
        desc.width = target_w;
        desc.height = target_h;
        gpu::Texture* target = device->create_texture(desc);
        REQUIRE(target != nullptr);
        static Rgba image[target_h][target_w];

        const uint32_t white4[16] = {white, white, white, white, white, white, white, white,
                                     white, white, white, white, white, white, white, white};
        renderer.texture_update(whole(1, 4, 4, white4));
        // Texels red, green; blue, white, sampled at their centers by a quad of 2x2 pixels.
        const uint32_t quad2[4] = {0xff0000ff, 0xff00ff00, 0xffff0000, white};
        renderer.texture_update(whole(2, 2, 2, quad2));
        CHECK_EQ(renderer.texture_count(), 2u);

        Frame frame;
        frame.quad(0, 0, 16, 8, red, 1);                                  // the top left quarter, opaque
        frame.quad(8, 0, 12, 4, half_blue, 1);                            // half blue over the red, pixels 16-24
        frame.quad(0, 0, view_w, view_h, half_green, 1, {16, 8, 32, 16}); // everything, clipped to the bottom right
        frame.quad(24, 0, 25, 1, white, 2);                               // texture 2 at pixels (48, 0)-(50, 2)
        frame.quad(0, 0, view_w, view_h, white, 99);                      // no such texture: skipped
        frame.quad(0, 0, view_w, view_h, white, 1, {4, 4, 4, 12});        // empty clip: skipped
        renderer.draw(frame.data());
        CHECK_EQ(renderer.command_count(), 6u);
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 5, 5, {255, 0, 0, 255});
        check_pixel(image, 20, 4, {127, 0, 128, 255}); // blue 128 + red 255 x (1 - 128/255)
        check_pixel(image, 24, 4, {255, 0, 0, 255});
        check_pixel(image, 31, 15, {255, 0, 0, 255});
        check_pixel(image, 32, 15, {0, 0, 0, 255});   // outside the red quad, above the clip
        check_pixel(image, 31, 16, {0, 0, 0, 255});   // left of the clip
        check_pixel(image, 40, 20, {0, 128, 0, 255}); // half green over black; alpha stays covered
        check_pixel(image, 63, 31, {0, 128, 0, 255});
        check_pixel(image, 48, 0, {255, 0, 0, 255});
        check_pixel(image, 49, 0, {0, 255, 0, 255});
        check_pixel(image, 48, 1, {0, 0, 255, 255});
        check_pixel(image, 49, 1, {255, 255, 255, 255});
        check_pixel(image, 50, 0, {0, 0, 0, 255});

        // A partial update rewrites its rectangle alone, whatever else the overlay's pixels now hold.
        const uint32_t yellow = 0xff00ffff, magenta = 0xffff00ff;
        const uint32_t changed[4] = {yellow, yellow, yellow, magenta};
        renderer.texture_update({2, 2, 2, 2, reinterpret_cast<const uint8_t*>(changed), 1, 1, 1, 1});
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 48, 0, {255, 0, 0, 255});
        check_pixel(image, 49, 0, {0, 255, 0, 255});
        check_pixel(image, 48, 1, {0, 0, 255, 255});
        check_pixel(image, 49, 1, {255, 0, 255, 255});

        // An update outside the texture is ignored; a new size under the same id makes the texture anew, whole.
        renderer.texture_update({2, 3, 2, 2, reinterpret_cast<const uint8_t*>(changed), 1, 1, 2, 1});
        CHECK_EQ(renderer.texture_count(), 2u);
        const uint32_t yellow4[16] = {yellow, yellow, yellow, yellow, yellow, yellow, yellow, yellow,
                                      yellow, yellow, yellow, yellow, yellow, yellow, yellow, yellow};
        renderer.texture_update({2, 4, 4, 4, reinterpret_cast<const uint8_t*>(yellow4), 3, 3, 1, 1});
        CHECK_EQ(renderer.texture_count(), 2u);
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 48, 0, {255, 255, 0, 255});
        check_pixel(image, 49, 1, {255, 255, 0, 255});

        // A destroyed texture's commands are skipped; the rest still draw.
        renderer.texture_destroy(1);
        renderer.texture_destroy(1);
        CHECK_EQ(renderer.texture_count(), 1u);
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 5, 5, {0, 0, 0, 255});
        check_pixel(image, 40, 20, {0, 0, 0, 255});
        check_pixel(image, 48, 0, {255, 255, 0, 255});

        // A hidden overlay hands over no geometry: nothing is drawn.
        renderer.draw(ui::UiDrawData{});
        CHECK_EQ(renderer.command_count(), 0u);
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 48, 0, {0, 0, 0, 255});

        device->release(target);
    }
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
}

TEST_CASE("gpu: the overlay's renderer grows its buffers for larger frames") {
    gpu::Device* device = open();
    {
        UiRenderer renderer(*device);
        REQUIRE(renderer.init());
        const uint32_t pixel = white;
        renderer.texture_update(whole(1, 1, 1, &pixel));
        gpu::TextureDesc desc{};
        desc.format = gpu::Format::rgba8_unorm;
        desc.usage = gpu::texture_color_target;
        desc.width = target_w;
        desc.height = target_h;
        gpu::Texture* target = device->create_texture(desc);
        REQUIRE(target != nullptr);
        static Rgba image[target_h][target_w];

        // 8192 quads: more vertices and indices than the first buffers hold. The last quad is the one checked.
        constexpr uint32_t quads = 8192;
        static ui::UiVertex vertices[quads * 4];
        static uint16_t indices[quads * 6];
        for (uint32_t q = 0; q < quads; ++q) {
            const bool last = q == quads - 1;
            const float x0 = origin_x + (last ? 16.0f : 0.0f), x1 = x0 + 1.0f;
            const uint32_t color = last ? red : 0;
            vertices[q * 4 + 0] = {x0, origin_y, 0, 0, color};
            vertices[q * 4 + 1] = {x1, origin_y, 1, 0, color};
            vertices[q * 4 + 2] = {x1, origin_y + 1, 1, 1, color};
            vertices[q * 4 + 3] = {x0, origin_y + 1, 0, 1, color};
        }
        // Commands of 8192 vertices each, their indices 16-bit from each command's vertex offset.
        static ui::UiCommand commands[quads * 4 / 8192];
        constexpr uint32_t corners[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t c = 0; c < quads * 4 / 8192; ++c) {
            for (uint32_t i = 0; i < 2048; ++i)
                for (uint32_t k = 0; k < 6; ++k)
                    indices[(c * 2048 + i) * 6 + k] = static_cast<uint16_t>(i * 4 + corners[k]);
            commands[c] = {{0, 0, view_w, view_h}, 1, c * 2048 * 6, 2048 * 6, c * 8192};
        }
        ui::UiDrawData data{};
        data.vertices = vertices;
        data.vertex_count = quads * 4;
        data.indices = indices;
        data.index_count = quads * 6;
        data.commands = commands;
        data.command_count = quads * 4 / 8192;
        data.display_pos[0] = origin_x;
        data.display_pos[1] = origin_y;
        data.display_size[0] = view_w;
        data.display_size[1] = view_h;
        // The first command alone, then all four: the buffers grow once and once more.
        ui::UiDrawData first = data;
        first.vertex_count = 8192;
        first.index_count = 2048 * 6;
        first.command_count = 1;
        renderer.draw(first);
        CHECK_EQ(renderer.command_count(), 1u);
        renderer.draw(data);
        CHECK_EQ(renderer.command_count(), 4u);
        draw_and_read(*device, renderer, target, image);
        check_pixel(image, 32, 0, {255, 0, 0, 255});
        check_pixel(image, 33, 1, {255, 0, 0, 255});
        check_pixel(image, 34, 0, {0, 0, 0, 255});
        device->release(target);
    }
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
}

// SPDX-License-Identifier: GPL-3.0-or-later
// sl-shader-cross: turns one shader's SPIR-V into the other formats sonarlib embeds, checks its resources against
// SDL_GPU's binding rules, and writes a C++ source holding every format as an sl_shader_blob_set
// (sonar/base/shader_blob.h). sonar_add_shaders (cmake/SonarShaders.cmake) runs it once per shader.
#include <spirv_glsl.hpp>
#include <spirv_msl.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace sonar {
namespace {

using spirv_cross::BuiltInResource;
using spirv_cross::Compiler;
using spirv_cross::CompilerGLSL;
using spirv_cross::CompilerMSL;
using spirv_cross::Resource;
using spirv_cross::ShaderResources;

constexpr uint32_t spirv_magic = 0x07230203u;

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class Stage { vertex, fragment, compute };

struct Options {
    Stage stage = Stage::vertex;
    std::string name;
    std::string symbol;
    std::string spirv_in;
    std::string dxil_in;
    std::string msl_out;
    std::string glsl_out;
    std::string essl_out;
    std::string cpp_out;
    bool rays = false; // ray queries: acceleration structures allowed, SPIR-V only
};

// One binding the shader declares, in SDL_GPU's terms. The write kinds are compute's read-write storage.
enum class Kind {
    sampler,
    storage_texture,
    storage_buffer,
    uniform_buffer,
    write_storage_texture,
    write_storage_buffer,
    acceleration_structure // --rays only: a top level after the storage buffers
};

struct Binding {
    Kind kind;
    uint32_t id;
    uint32_t base_type_id;
    uint32_t set;
    uint32_t binding;
    std::string name;
};

struct Counts {
    uint32_t samplers = 0;
    uint32_t storage_textures = 0;
    uint32_t storage_buffers = 0;
    uint32_t uniform_buffers = 0;
    uint32_t write_storage_textures = 0;
    uint32_t write_storage_buffers = 0;
    uint32_t threads[3] = {0, 0, 0}; // compute: a group's threads
    uint32_t acceleration_structures = 0;
};

struct Reflection {
    std::vector<Binding> bindings;
    Counts counts;
};

struct Blob {
    const char* format;
    std::string entry_point;
    std::vector<uint8_t> bytes;
    bool text;
};

const char* stage_name(Stage stage) {
    return stage == Stage::vertex ? "vertex" : stage == Stage::fragment ? "fragment" : "compute";
}

spv::ExecutionModel execution_model(Stage stage) {
    return stage == Stage::vertex     ? spv::ExecutionModelVertex
           : stage == Stage::fragment ? spv::ExecutionModelFragment
                                      : spv::ExecutionModelGLCompute;
}

// SDL_GPU's descriptor sets: vertex shaders bind textures and buffers in set 0 and uniform buffers in set 1,
// fragment shaders in sets 2 and 3; compute shaders bind what they read in set 0, what they write in set 1 and
// uniform buffers in set 2.
uint32_t resource_set(Stage stage) { return stage == Stage::fragment ? 2u : 0u; }
uint32_t uniform_set(Stage stage) { return stage == Stage::vertex ? 1u : stage == Stage::fragment ? 3u : 2u; }
constexpr uint32_t write_set = 1;

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw Error("cannot read " + path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_file(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    if (!out)
        throw Error("cannot write " + path);
}

std::vector<uint32_t> spirv_words(const std::vector<uint8_t>& bytes, const std::string& path) {
    if (bytes.size() < 20 || bytes.size() % 4 != 0)
        throw Error(path + ": not a SPIR-V module (size " + std::to_string(bytes.size()) + ")");
    std::vector<uint32_t> words(bytes.size() / 4);
    for (size_t i = 0; i < words.size(); ++i) {
        words[i] = static_cast<uint32_t>(bytes[i * 4]) | static_cast<uint32_t>(bytes[i * 4 + 1]) << 8 |
                   static_cast<uint32_t>(bytes[i * 4 + 2]) << 16 | static_cast<uint32_t>(bytes[i * 4 + 3]) << 24;
    }
    if (words[0] != spirv_magic)
        throw Error(path + ": not a SPIR-V module (bad magic number)");
    return words;
}

void reject(const spirv_cross::SmallVector<Resource>& resources, const char* what) {
    if (!resources.empty())
        throw Error(std::string(what) + " are not supported (" + resources[0].name + ")");
}

// Collects the shader's bindings, checks them against SDL_GPU's rules, and counts them. Every declared resource
// counts, used or not, because SDL_GPU's descriptor layouts cover every slot up to the count.
Reflection reflect(const Compiler& compiler, Stage stage, bool rays) {
    const ShaderResources resources = compiler.get_shader_resources();
    reject(resources.push_constant_buffers, "push constants");
    reject(resources.subpass_inputs, "subpass inputs");
    reject(resources.atomic_counters, "atomic counters");
    if (!rays || stage == Stage::vertex)
        reject(resources.acceleration_structures, "acceleration structures (only with --rays, not in vertex shaders)");
    reject(resources.shader_record_buffers, "shader record buffers");
    if (!resources.separate_samplers.empty() || !resources.separate_images.empty()) {
        const Resource& first =
            resources.separate_samplers.empty() ? resources.separate_images[0] : resources.separate_samplers[0];
        throw Error("'" + first.name +
                    "' is not part of a texture and sampler pair: declare each Texture at t[n] with its "
                    "SamplerState at s[n] in the same space, and sample the texture only with that sampler");
    }

    Reflection out;
    auto add = [&](const spirv_cross::SmallVector<Resource>& list, Kind kind) {
        for (const Resource& resource : list) {
            const spirv_cross::SPIRType& type = compiler.get_type(resource.type_id);
            if (!type.array.empty())
                throw Error("'" + resource.name + "': resource arrays are not supported");
            Binding binding;
            binding.kind = kind;
            binding.id = resource.id;
            binding.base_type_id = resource.base_type_id;
            binding.set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
            binding.binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
            binding.name = resource.name;
            out.bindings.push_back(binding);
        }
    };
    add(resources.sampled_images, Kind::sampler);
    add(resources.storage_images, Kind::storage_texture);
    add(resources.storage_buffers, Kind::storage_buffer);
    add(resources.uniform_buffers, Kind::uniform_buffer);
    add(resources.acceleration_structures, Kind::acceleration_structure);

    // What a shader writes is compute's read-write storage, in its own set; graphics shaders only read storage.
    for (Binding& binding : out.bindings) {
        bool writes = false;
        if (binding.kind == Kind::storage_texture)
            writes = !compiler.has_decoration(binding.id, spv::DecorationNonWritable);
        else if (binding.kind == Kind::storage_buffer)
            writes = !compiler.get_buffer_block_flags(binding.id).get(spv::DecorationNonWritable);
        if (writes && stage != Stage::compute)
            throw Error("'" + binding.name + "': storage in graphics shaders is read-only");
        if (writes)
            binding.kind =
                binding.kind == Kind::storage_texture ? Kind::write_storage_texture : Kind::write_storage_buffer;
        switch (binding.kind) {
        case Kind::sampler: ++out.counts.samplers; break;
        case Kind::storage_texture: ++out.counts.storage_textures; break;
        case Kind::storage_buffer: ++out.counts.storage_buffers; break;
        case Kind::uniform_buffer: ++out.counts.uniform_buffers; break;
        case Kind::write_storage_texture: ++out.counts.write_storage_textures; break;
        case Kind::write_storage_buffer: ++out.counts.write_storage_buffers; break;
        case Kind::acceleration_structure: ++out.counts.acceleration_structures; break;
        }
    }
    if (stage == Stage::compute)
        for (uint32_t i = 0; i < 3; ++i)
            out.counts.threads[i] = compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, i);

    // Each kind takes the slots after the kinds before it, from 0, with no gaps: SDL_GPU binds slot n of a kind at
    // the binding after all slots of the earlier kinds.
    const Counts& c = out.counts;
    for (const Binding& binding : out.bindings) {
        uint32_t set = resource_set(stage);
        uint32_t first = 0;
        uint32_t count = 0;
        const char* expected = "";
        switch (binding.kind) {
        case Kind::sampler:
            count = c.samplers;
            expected = "t[n] and s[n]";
            break;
        case Kind::storage_texture:
            first = c.samplers;
            count = c.storage_textures;
            expected = "t[n], after the sampled textures,";
            break;
        case Kind::storage_buffer:
            first = c.samplers + c.storage_textures;
            count = c.storage_buffers;
            expected = "t[n], after the sampled and storage textures,";
            break;
        case Kind::uniform_buffer:
            set = uniform_set(stage);
            count = c.uniform_buffers;
            expected = "b[n]";
            break;
        case Kind::write_storage_texture:
            set = write_set;
            count = c.write_storage_textures;
            expected = "u[n]";
            break;
        case Kind::write_storage_buffer:
            set = write_set;
            first = c.write_storage_textures;
            count = c.write_storage_buffers;
            expected = "u[n], after the read-write storage textures,";
            break;
        case Kind::acceleration_structure:
            first = c.samplers + c.storage_textures + c.storage_buffers;
            count = c.acceleration_structures;
            expected = "binding n, after the sampled and storage textures and the storage buffers,";
            break;
        }
        if (binding.set != set || binding.binding < first || binding.binding >= first + count) {
            throw Error("'" + binding.name + "' is at register " + std::to_string(binding.binding) + ", space" +
                        std::to_string(binding.set) + "; a " + stage_name(stage) + " shader with this many of " +
                        "its kind declares it at " + expected + " in space" + std::to_string(set) + ", n from " +
                        std::to_string(first) + " to " + std::to_string(first + count - 1));
        }
    }
    for (size_t i = 0; i < out.bindings.size(); ++i) {
        for (size_t j = i + 1; j < out.bindings.size(); ++j) {
            const Binding& a = out.bindings[i];
            const Binding& b = out.bindings[j];
            if (a.set == b.set && a.binding == b.binding)
                throw Error("'" + a.name + "' and '" + b.name + "' share a register");
        }
    }
    return out;
}

std::vector<uint8_t> text_bytes(const std::string& text) { return std::vector<uint8_t>(text.begin(), text.end()); }

// MSL with SDL_GPU's Metal slots: [[texture(n)]] and [[sampler(n)]] for sampled textures, storage textures after
// them, then compute's read-write storage textures; [[buffer(n)]] for uniform buffers, storage buffers after them,
// then compute's read-write storage buffers.
std::string to_msl(const std::vector<uint32_t>& words, Stage stage, const Reflection& reflection,
                   std::string& entry_point) {
    CompilerMSL compiler(words);
    CompilerMSL::Options options = compiler.get_msl_options();
    options.platform = CompilerMSL::Options::macOS;
    options.set_msl_version(2, 1);
    compiler.set_msl_options(options);
    const Counts& c = reflection.counts;
    for (const Binding& binding : reflection.bindings) {
        spirv_cross::MSLResourceBinding msl;
        msl.stage = execution_model(stage);
        msl.desc_set = binding.set;
        msl.binding = binding.binding;
        msl.count = 1;
        switch (binding.kind) {
        case Kind::sampler:
            msl.msl_texture = binding.binding;
            msl.msl_sampler = binding.binding;
            break;
        case Kind::storage_texture: msl.msl_texture = binding.binding; break;
        case Kind::storage_buffer:
            msl.msl_buffer = c.uniform_buffers + (binding.binding - c.samplers - c.storage_textures);
            break;
        case Kind::uniform_buffer: msl.msl_buffer = binding.binding; break;
        case Kind::write_storage_texture: msl.msl_texture = c.samplers + c.storage_textures + binding.binding; break;
        case Kind::write_storage_buffer:
            msl.msl_buffer = c.uniform_buffers + c.storage_buffers + (binding.binding - c.write_storage_textures);
            break;
        case Kind::acceleration_structure: throw Error("a ray query shader is SPIR-V only");
        }
        compiler.add_msl_resource_binding(msl);
    }
    std::string text = compiler.compile();
    entry_point = compiler.get_cleansed_entry_point_name("main", execution_model(stage));
    return text;
}

// Whether the module gathers texels (OpImageGather, OpImageDrefGather or OpImageSparseGather).
bool gathers(const std::vector<uint32_t>& words) {
    for (size_t i = 5; i < words.size();) {
        const uint32_t count = words[i] >> 16, op = words[i] & 0xffffu;
        if (op == 96 || op == 97 || op == 314)
            return true;
        i += count != 0 ? count : 1;
    }
    return false;
}

// GLSL 330 or ESSL 300, or GLSL 430 / ESSL 310 for compute shaders and graphics shaders with read-only storage buffers
// (and ESSL 310 for a fragment shader with early fragment tests, a sample mask or a gather, which ESSL 300 lacks; GLSL
// 330 takes them from GL_ARB_shader_image_load_store, GL_ARB_sample_shading and GL_ARB_texture_gather, and ESSL 310 the
// sample mask from GL_OES_sample_variables). GL binds UBOs and samplers by name, storage buffers by explicit binding
// (vertex 0..7, fragment 8..15; compute read 0..3, compute write 4..7), and vertex outputs meet fragment inputs by
// name, so the names are fixed: sl_vs_tex<n>, sl_fs_tex<n> and sl_cs_tex<n> for samplers, sl_vs_ubo<n>, sl_fs_ubo<n>
// and sl_cs_ubo<n> for uniform blocks, sl_vs_ssbo<n>, sl_fs_ssbo<n>, sl_cs_ssbo<n> and sl_cs_rwssbo<n> for storage
// blocks, and sl_varying<location> between the stages. Vertex shaders map clip-space depth from [0, w] to GL's [-w, w].
std::string to_glsl(const std::vector<uint32_t>& words, Stage stage, const Reflection& reflection, bool es) {
    CompilerGLSL compiler(words);
    const ShaderResources resources = compiler.get_shader_resources();
    const Counts& c = reflection.counts;
    if (c.storage_textures != 0 || c.write_storage_textures != 0)
        throw Error(std::string(es ? "ESSL 310" : "GLSL 430") + " does not emit storage textures");
    const bool is_compute = stage == Stage::compute;
    const bool has_ssbo = c.storage_buffers != 0 || c.write_storage_buffers != 0;
    const std::string prefix = stage == Stage::vertex ? "sl_vs_" : stage == Stage::fragment ? "sl_fs_" : "sl_cs_";
    const uint32_t ssbo_base = stage == Stage::fragment ? 8u : 0u;
    constexpr uint32_t rw_ssbo_base = 4u;
    for (const Binding& binding : reflection.bindings) {
        if (binding.kind == Kind::sampler) {
            compiler.unset_decoration(binding.id, spv::DecorationDescriptorSet);
            compiler.unset_decoration(binding.id, spv::DecorationBinding);
            compiler.set_name(binding.id, prefix + "tex" + std::to_string(binding.binding));
        } else if (binding.kind == Kind::uniform_buffer) {
            compiler.unset_decoration(binding.id, spv::DecorationDescriptorSet);
            compiler.unset_decoration(binding.id, spv::DecorationBinding);
            compiler.set_name(binding.base_type_id, prefix + "ubo" + std::to_string(binding.binding));
            compiler.set_name(binding.id, prefix + "ubo" + std::to_string(binding.binding) + "_data");
        } else if (binding.kind == Kind::storage_buffer) {
            const uint32_t slot = binding.binding - c.samplers - c.storage_textures;
            compiler.unset_decoration(binding.id, spv::DecorationDescriptorSet);
            compiler.set_decoration(binding.id, spv::DecorationBinding, ssbo_base + slot);
            compiler.set_name(binding.base_type_id, prefix + "ssbo" + std::to_string(slot));
            compiler.set_name(binding.id, prefix + "ssbo" + std::to_string(slot) + "_data");
        } else if (binding.kind == Kind::write_storage_buffer) {
            const uint32_t slot = binding.binding - c.write_storage_textures;
            compiler.unset_decoration(binding.id, spv::DecorationDescriptorSet);
            compiler.set_decoration(binding.id, spv::DecorationBinding, rw_ssbo_base + slot);
            compiler.set_name(binding.base_type_id, prefix + "rwssbo" + std::to_string(slot));
            compiler.set_name(binding.id, prefix + "rwssbo" + std::to_string(slot) + "_data");
        }
    }
    if (!is_compute) {
        const auto& varyings = stage == Stage::vertex ? resources.stage_outputs : resources.stage_inputs;
        for (const Resource& varying : varyings) {
            const uint32_t location = compiler.get_decoration(varying.id, spv::DecorationLocation);
            compiler.set_name(varying.id, "sl_varying" + std::to_string(location));
        }
    }

    CompilerGLSL::Options options = compiler.get_common_options();
    bool newer =
        is_compute || compiler.get_execution_mode_bitset().get(spv::ExecutionModeEarlyFragmentTests) || gathers(words);
    for (const BuiltInResource& output : resources.builtin_outputs)
        newer = newer || output.builtin == spv::BuiltInSampleMask;
    options.version = es ? ((newer || has_ssbo) ? 310 : 300) : ((is_compute || has_ssbo) ? 430 : 330);
    options.es = es;
    options.enable_420pack_extension = false;
    options.vertex.fixup_clipspace = stage == Stage::vertex;
    options.vertex.support_nonzero_base_instance = false;
    options.fragment.default_float_precision = CompilerGLSL::Options::Highp;
    options.fragment.default_int_precision = CompilerGLSL::Options::Highp;
    compiler.set_common_options(options);
    return compiler.compile();
}

void append_bytes(std::ostringstream& out, const std::vector<uint8_t>& bytes, bool nul) {
    static const char digits[] = "0123456789abcdef";
    size_t column = 0;
    auto put = [&](uint8_t byte) {
        out << (column == 0 ? "    " : " ") << "0x" << digits[byte >> 4] << digits[byte & 15] << ',';
        if (++column == 16) {
            out << '\n';
            column = 0;
        }
    };
    for (uint8_t byte : bytes)
        put(byte);
    if (nul)
        put(0);
    if (column != 0)
        out << '\n';
}

std::string escape(const std::string& text) {
    std::string out;
    for (char ch : text) {
        if (ch == '"' || ch == '\\')
            out += '\\';
        out += ch;
    }
    return out;
}

std::string generate_cpp(const Options& options, const Counts& counts, const std::vector<Blob>& blobs) {
    std::ostringstream out;
    out << "// Generated by sl-shader-cross from " << options.name << ".hlsl. Do not edit.\n"
        << "#include <sonar/base/shader_blob.h>\n\n"
        << "namespace sonar::shader_data {\nnamespace {\n\n";
    for (size_t i = 0; i < blobs.size(); ++i) {
        out << "alignas(4) const uint8_t " << blobs[i].format << "[] = {\n";
        append_bytes(out, blobs[i].bytes, blobs[i].text);
        out << "};\n\n";
    }
    out << "const sl_shader_blob blobs[] = {\n";
    for (const Blob& blob : blobs) {
        const size_t size = blob.bytes.size();
        std::string format = blob.format;
        std::transform(format.begin(), format.end(), format.begin(),
                       [](char ch) { return static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch); });
        out << "    {SL_SHADER_BLOB_" << format << ", \"" << escape(blob.entry_point) << "\", " << blob.format << ", "
            << size << "u},\n";
    }
    out << "};\n\n} // namespace\n\n"
        << "extern const sl_shader_blob_set " << options.symbol << ";\n"
        << "const sl_shader_blob_set " << options.symbol << " = {\n"
        << "    \"" << escape(options.name) << "\",\n"
        << "    SL_SHADER_BLOB_"
        << (options.stage == Stage::vertex     ? "VERTEX"
            : options.stage == Stage::fragment ? "FRAGMENT"
                                               : "COMPUTE")
        << ",\n"
        << "    {" << counts.samplers << "u, " << counts.storage_textures << "u, " << counts.storage_buffers << "u, "
        << counts.uniform_buffers << "u, " << counts.write_storage_textures << "u, " << counts.write_storage_buffers
        << "u, {" << counts.threads[0] << "u, " << counts.threads[1] << "u, " << counts.threads[2] << "u}, "
        << counts.acceleration_structures << "u},\n"
        << "    blobs,\n"
        << "    " << blobs.size() << "u,\n"
        << "};\n\n} // namespace sonar::shader_data\n";
    return out.str();
}

void run(const Options& options) {
    const std::vector<uint8_t> spirv = read_file(options.spirv_in);
    const std::vector<uint32_t> words = spirv_words(spirv, options.spirv_in);

    Compiler compiler(words);
    const auto entry_points = compiler.get_entry_points_and_stages();
    if (entry_points.size() != 1 || entry_points[0].name != "main" ||
        entry_points[0].execution_model != execution_model(options.stage))
        throw Error(std::string("expected one ") + stage_name(options.stage) + " entry point named main");
    const Reflection reflection = reflect(compiler, options.stage, options.rays);
    if (options.rays && (!options.dxil_in.empty() || !options.msl_out.empty() || !options.glsl_out.empty() ||
                         !options.essl_out.empty()))
        throw Error("a ray query shader is SPIR-V only");

    // In sl_shader_blob_format order.
    std::vector<Blob> blobs;
    blobs.push_back({"spirv", "main", spirv, false});
    if (!options.dxil_in.empty())
        blobs.push_back({"dxil", "main", read_file(options.dxil_in), false});
    if (!options.msl_out.empty()) {
        std::string entry_point;
        const std::string text = to_msl(words, options.stage, reflection, entry_point);
        write_file(options.msl_out, text);
        blobs.push_back({"msl", entry_point, text_bytes(text), true});
    }
    if (!options.glsl_out.empty()) {
        const std::string text = to_glsl(words, options.stage, reflection, false);
        write_file(options.glsl_out, text);
        blobs.push_back({"glsl", "main", text_bytes(text), true});
    }
    if (!options.essl_out.empty()) {
        const std::string text = to_glsl(words, options.stage, reflection, true);
        write_file(options.essl_out, text);
        blobs.push_back({"essl", "main", text_bytes(text), true});
    }
    write_file(options.cpp_out, generate_cpp(options, reflection.counts, blobs));
}

void usage() {
    std::fputs("usage: sl-shader-cross --stage vertex|fragment|compute --name NAME --symbol IDENTIFIER --spirv IN.spv\n"
               "                       [--dxil IN.dxil] [--msl OUT] [--glsl OUT] [--essl OUT] [--rays] --cpp OUT.cpp\n"
               "\n"
               "Checks a shader's bindings against SDL_GPU's rules, converts its SPIR-V to MSL 2.1, GLSL 330\n"
               "and ESSL 300 (not for compute) as asked, and writes OUT.cpp: every format as the sl_shader_blob_set\n"
               "sonar::shader_data::IDENTIFIER (sonar/base/shader_blob.h). --rays takes a ray query shader's\n"
               "acceleration structures, SPIR-V only.\n",
               stderr);
}

bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--rays") {
            options.rays = true;
            continue;
        }
        if (i + 1 >= argc)
            return false;
        const std::string value = argv[++i];
        if (arg == "--stage") {
            if (value == "vertex")
                options.stage = Stage::vertex;
            else if (value == "fragment")
                options.stage = Stage::fragment;
            else if (value == "compute")
                options.stage = Stage::compute;
            else
                return false;
        } else if (arg == "--name") {
            options.name = value;
        } else if (arg == "--symbol") {
            options.symbol = value;
        } else if (arg == "--spirv") {
            options.spirv_in = value;
        } else if (arg == "--dxil") {
            options.dxil_in = value;
        } else if (arg == "--msl") {
            options.msl_out = value;
        } else if (arg == "--glsl") {
            options.glsl_out = value;
        } else if (arg == "--essl") {
            options.essl_out = value;
        } else if (arg == "--cpp") {
            options.cpp_out = value;
        } else {
            return false;
        }
    }
    return !options.name.empty() && !options.symbol.empty() && !options.spirv_in.empty() && !options.cpp_out.empty();
}

} // namespace
} // namespace sonar

int main(int argc, char** argv) {
    sonar::Options options;
    if (!sonar::parse(argc, argv, options)) {
        sonar::usage();
        return 2;
    }
    try {
        sonar::run(options);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "sl-shader-cross: %s: %s\n", options.name.c_str(), e.what());
        for (const std::string* path : {&options.msl_out, &options.glsl_out, &options.essl_out, &options.cpp_out}) {
            if (!path->empty())
                std::remove(path->c_str());
        }
        return 1;
    }
    return 0;
}

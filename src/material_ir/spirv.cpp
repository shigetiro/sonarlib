// SPDX-License-Identifier: GPL-3.0-or-later
// The SPIR-V writer (material_ir/spirv.hpp). The opcodes and enumerants are SPIRV-Headers' (MIT), used in this file
// alone.
#include <material_ir/spirv.hpp>

#include <sonar/base/hash_map.hpp>

#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>

#include <algorithm>
#include <array>
#include <bit>
#include <initializer_list>
#include <span>
#include <utility>

namespace sonar::material_ir {
namespace {

template <class E>
constexpr uint32_t word(E e) {
    return static_cast<uint32_t>(e);
}

// The fixed ids.
constexpr uint32_t import_id = 1, main_id = 2, void_id = 3, function_type_id = 4;

// What the lookups hold: types, pointers, scalar constants and the uniform blocks' structs, each by up to three words.
enum class Lookup : uint32_t { scalar, vector, matrix, pointer, constant, uniform_struct };

struct Key {
    uint32_t lookup, a, b, c;
    friend bool operator==(const Key&, const Key&) = default;
};

// An id's decorations are written in this order.
enum class Order : uint32_t {
    block, // Block or BufferBlock
    array_stride,
    location,
    flat,
    builtin,
    set,
    binding,
    non_writable,
    no_contraction,
    member_offset,
    member_non_writable,
};

struct Decoration {
    uint32_t id;
    Order order;
    spv::Decoration decoration;
    uint32_t operand;
    bool has_operand;
    bool member; // OpMemberDecorate of member 0
};

class Writer {
  public:
    explicit Writer(const Program& program) : program_(program), instructions_(program.instructions()) {}

    // false: an allocation failed.
    bool write(Vector<uint32_t>* words);

  private:
    uint32_t new_id() { return next_id_++; }

    void put(Vector<uint32_t>& to, spv::Op op, std::span<const uint32_t> operands);
    void put(Vector<uint32_t>& to, spv::Op op, std::initializer_list<uint32_t> operands) {
        put(to, op, std::span<const uint32_t>(operands.begin(), operands.size()));
    }
    void decorate(uint32_t id, Order order, spv::Decoration decoration) {
        add_decoration({id, order, decoration, 0, false, false});
    }
    void decorate(uint32_t id, Order order, spv::Decoration decoration, uint32_t operand) {
        add_decoration({id, order, decoration, operand, true, false});
    }
    void decorate_member(uint32_t id, Order order, spv::Decoration decoration) {
        add_decoration({id, order, decoration, 0, false, true});
    }
    void decorate_member(uint32_t id, Order order, spv::Decoration decoration, uint32_t operand) {
        add_decoration({id, order, decoration, operand, true, true});
    }
    void add_decoration(const Decoration& d) {
        if (!decorations_.push_back(d)) {
            ok_ = false;
        }
    }

    // The id under key, or a new one that make writes.
    template <class Make>
    uint32_t lookup(Key key, Make make) {
        if (const uint32_t* found = ids_.find(key)) {
            return *found;
        }
        const uint32_t id = new_id();
        if (ids_.try_emplace(key, id).value == nullptr) {
            ok_ = false;
        }
        make(id);
        return id;
    }
    uint32_t scalar_type(Scalar scalar);
    uint32_t type(Type t);
    uint32_t pointer(spv::StorageClass storage, uint32_t pointee);
    uint32_t constant(Scalar scalar, uint32_t bits);

    void resources();
    void interface();
    uint32_t interface_variable(uint32_t value_type, spv::StorageClass storage);
    void body();
    uint32_t instruction(uint32_t index);
    uint32_t value_op(spv::Op op, const Instruction& in);
    uint32_t extended_op(GLSLstd450 op, const Instruction& in);
    uint32_t loop_begin(uint32_t index);
    void loop_end();
    void patch(uint32_t at, uint32_t id) {
        if (ok_ && at < function_.size()) {
            function_[at] = id;
        }
    }
    uint32_t arg(const Instruction& in, uint32_t k) const { return results_[in.operands[k]]; }
    Scalar arg_scalar(const Instruction& in, uint32_t k) const { return instructions_[in.operands[k]].type.scalar; }

    const Program& program_;
    std::span<const Instruction> instructions_;
    Vector<uint32_t> interface_ids_; // the entry point's Input and Output variables, in instruction order
    Vector<uint32_t> globals_;       // the types, constants and variables, in id order
    Vector<uint32_t> function_;
    Vector<Decoration> decorations_;
    Vector<uint32_t> results_;   // each instruction's result id; 0 for none
    Vector<uint32_t> variables_; // each input's and output's variable; 0 for the rest
    Vector<uint32_t> next_at_;   // each loop_carry's phi's word for the value from the continue block
    HashMap<Key, uint32_t> ids_;
    std::array<uint32_t, max_textures> textures_{};
    std::array<uint32_t, max_storage_buffers> storage_buffers_{};
    std::array<uint32_t, max_uniform_buffers> uniform_buffers_{};
    std::array<uint32_t, max_ray_scenes> ray_scenes_{};
    uint32_t sampled_image_type_ = 0;
    uint32_t shadow_image_type_ = 0; // a shadow texture's sampled image: depth, arrayed
    uint32_t array_image_type_ = 0;  // a 2D array texture's sampled image: non-depth, arrayed
    uint32_t ray_scene_type_ = 0;    // an acceleration structure
    uint32_t ray_query_ = 0;         // the one ray query every ray_blocked and ray body takes in turn
    uint32_t next_id_ = function_type_id + 1;
    uint32_t label_ = 0; // the block being written
    // The open loop: its blocks, its index and the index's phi's word for the next index.
    struct {
        uint32_t header, body, next, merge, index, index_next_at;
    } loop_{};
    // The open ray body's blocks.
    struct {
        uint32_t pre, header, next, merge, skip_merge;
    } ray_{};
    // The open structured ifs, and the most recently closed if's predecessor blocks for if_merge phis.
    struct IfBlock {
        uint32_t before, merge;
    };
    std::array<IfBlock, max_if_depth> if_stack_{};
    uint32_t if_depth_ = 0;
    uint32_t last_if_before_ = 0;
    uint32_t last_if_end_ = 0;
    bool depth_ = false;
    bool ok_ = true;
};

void Writer::put(Vector<uint32_t>& to, spv::Op op, std::span<const uint32_t> operands) {
    // push_back grows the words geometrically; a failed one fails the whole write, so a partial put does no harm.
    const auto count = static_cast<uint32_t>(operands.size() + 1);
    if (!to.push_back(count << 16 | word(op))) {
        ok_ = false;
        return;
    }
    for (const uint32_t w : operands) {
        if (!to.push_back(w)) {
            ok_ = false;
            return;
        }
    }
}

uint32_t Writer::scalar_type(Scalar scalar) {
    return lookup({word(Lookup::scalar), word(scalar), 0, 0}, [&](uint32_t id) {
        switch (scalar) {
        case Scalar::boolean: put(globals_, spv::Op::OpTypeBool, {id}); break;
        case Scalar::i32: put(globals_, spv::Op::OpTypeInt, {id, 32, 1}); break;
        case Scalar::u32: put(globals_, spv::Op::OpTypeInt, {id, 32, 0}); break;
        case Scalar::f32:
        case Scalar::none: put(globals_, spv::Op::OpTypeFloat, {id, 32}); break;
        }
    });
}

uint32_t Writer::type(Type t) {
    if (t.columns > 1) {
        const uint32_t column = type({Scalar::f32, t.rows, 1});
        return lookup({word(Lookup::matrix), t.columns, t.rows, 0},
                      [&](uint32_t id) { put(globals_, spv::Op::OpTypeMatrix, {id, column, t.columns}); });
    }
    const uint32_t component = scalar_type(t.scalar);
    if (t.rows == 1) {
        return component;
    }
    return lookup({word(Lookup::vector), word(t.scalar), t.rows, 0},
                  [&](uint32_t id) { put(globals_, spv::Op::OpTypeVector, {id, component, t.rows}); });
}

uint32_t Writer::pointer(spv::StorageClass storage, uint32_t pointee) {
    return lookup({word(Lookup::pointer), word(storage), pointee, 0},
                  [&](uint32_t id) { put(globals_, spv::Op::OpTypePointer, {id, word(storage), pointee}); });
}

uint32_t Writer::constant(Scalar scalar, uint32_t bits) {
    const uint32_t t = scalar_type(scalar);
    return lookup({word(Lookup::constant), t, bits, 0}, [&](uint32_t id) {
        if (scalar == Scalar::boolean) {
            put(globals_, bits != 0 ? spv::Op::OpConstantTrue : spv::Op::OpConstantFalse, {t, id});
        } else {
            put(globals_, spv::Op::OpConstant, {t, id, bits});
        }
    });
}

// Every declared resource's variable: textures, then storage buffers, then ray scenes (SDL_GPU's layout with
// sonarlib's patch), then uniform buffers.
void Writer::resources() {
    const bool vertex = program_.stage() == Stage::vertex;
    const uint32_t resource_set = vertex ? 0 : 2, uniform_set = vertex ? 1 : 3;
    if (program_.textures() > 0) {
        // A program without a shadow or array texture declares no extra image type: they add no words to it.
        const uint32_t shadows = program_.shadow_textures();
        const uint32_t arrays = program_.array_textures();
        const uint32_t sampled = scalar_type(Scalar::f32);
        uint32_t ptr = 0, shadow_ptr = 0, array_ptr = 0;
        if ((((1u << program_.textures()) - 1) & ~shadows & ~arrays) != 0) {
            const uint32_t image = new_id();
            put(globals_, spv::Op::OpTypeImage,
                {image, sampled, word(spv::Dim::Dim2D), 0, 0, 0, 1, word(spv::ImageFormat::Unknown)});
            sampled_image_type_ = new_id();
            put(globals_, spv::Op::OpTypeSampledImage, {sampled_image_type_, image});
            ptr = pointer(spv::StorageClass::UniformConstant, sampled_image_type_);
        }
        if (shadows != 0) {
            const uint32_t image = new_id();
            put(globals_, spv::Op::OpTypeImage,
                {image, sampled, word(spv::Dim::Dim2D), 1, 1, 0, 1, word(spv::ImageFormat::Unknown)});
            shadow_image_type_ = new_id();
            put(globals_, spv::Op::OpTypeSampledImage, {shadow_image_type_, image});
            shadow_ptr = pointer(spv::StorageClass::UniformConstant, shadow_image_type_);
        }
        if (arrays != 0) {
            const uint32_t image = new_id();
            put(globals_, spv::Op::OpTypeImage,
                {image, sampled, word(spv::Dim::Dim2D), 0, 1, 0, 1, word(spv::ImageFormat::Unknown)});
            array_image_type_ = new_id();
            put(globals_, spv::Op::OpTypeSampledImage, {array_image_type_, image});
            array_ptr = pointer(spv::StorageClass::UniformConstant, array_image_type_);
        }
        for (uint32_t slot = 0; slot < program_.textures(); ++slot) {
            textures_[slot] = new_id();
            const uint32_t var_ptr = (shadows >> slot & 1u) != 0  ? shadow_ptr
                                     : (arrays >> slot & 1u) != 0 ? array_ptr
                                                                  : ptr;
            put(globals_, spv::Op::OpVariable, {var_ptr, textures_[slot], word(spv::StorageClass::UniformConstant)});
            decorate(textures_[slot], Order::set, spv::Decoration::DescriptorSet, resource_set);
            decorate(textures_[slot], Order::binding, spv::Decoration::Binding, slot);
        }
    }
    if (program_.storage_buffers() > 0) {
        const uint32_t u = scalar_type(Scalar::u32);
        const uint32_t words = new_id();
        put(globals_, spv::Op::OpTypeRuntimeArray, {words, u});
        decorate(words, Order::array_stride, spv::Decoration::ArrayStride, 4);
        const uint32_t block = new_id();
        put(globals_, spv::Op::OpTypeStruct, {block, words});
        decorate(block, Order::block, spv::Decoration::BufferBlock);
        decorate_member(block, Order::member_offset, spv::Decoration::Offset, 0);
        decorate_member(block, Order::member_non_writable, spv::Decoration::NonWritable);
        const uint32_t ptr = pointer(spv::StorageClass::Uniform, block);
        for (uint32_t slot = 0; slot < program_.storage_buffers(); ++slot) {
            storage_buffers_[slot] = new_id();
            put(globals_, spv::Op::OpVariable, {ptr, storage_buffers_[slot], word(spv::StorageClass::Uniform)});
            decorate(storage_buffers_[slot], Order::set, spv::Decoration::DescriptorSet, resource_set);
            decorate(storage_buffers_[slot], Order::binding, spv::Decoration::Binding, program_.textures() + slot);
            decorate(storage_buffers_[slot], Order::non_writable, spv::Decoration::NonWritable);
        }
    }
    if (program_.ray_scenes() > 0) {
        ray_scene_type_ = new_id();
        put(globals_, spv::Op::OpTypeAccelerationStructureKHR, {ray_scene_type_});
        const uint32_t ptr = pointer(spv::StorageClass::UniformConstant, ray_scene_type_);
        for (uint32_t slot = 0; slot < program_.ray_scenes(); ++slot) {
            ray_scenes_[slot] = new_id();
            put(globals_, spv::Op::OpVariable, {ptr, ray_scenes_[slot], word(spv::StorageClass::UniformConstant)});
            decorate(ray_scenes_[slot], Order::set, spv::Decoration::DescriptorSet, resource_set);
            decorate(ray_scenes_[slot], Order::binding, spv::Decoration::Binding,
                     program_.textures() + program_.storage_buffers() + slot);
        }
        // Private, as glslang declares one: SPIR-V 1.0 lists only Input and Output variables at the entry point.
        const uint32_t query = new_id();
        put(globals_, spv::Op::OpTypeRayQueryKHR, {query});
        ray_query_ = new_id();
        put(globals_, spv::Op::OpVariable,
            {pointer(spv::StorageClass::Private, query), ray_query_, word(spv::StorageClass::Private)});
    }
    const std::span<const uint32_t> rows = program_.uniform_rows();
    for (uint32_t slot = 0; slot < rows.size(); ++slot) {
        // One struct per row count: its array, then the struct.
        const Key key{word(Lookup::uniform_struct), rows[slot], 0, 0};
        uint32_t block = 0;
        if (const uint32_t* found = ids_.find(key)) {
            block = *found;
        } else {
            const uint32_t row = type({Scalar::u32, 4, 1});
            const uint32_t length = constant(Scalar::u32, rows[slot]);
            const uint32_t array = new_id();
            put(globals_, spv::Op::OpTypeArray, {array, row, length});
            decorate(array, Order::array_stride, spv::Decoration::ArrayStride, 16);
            block = new_id();
            put(globals_, spv::Op::OpTypeStruct, {block, array});
            decorate(block, Order::block, spv::Decoration::Block);
            decorate_member(block, Order::member_offset, spv::Decoration::Offset, 0);
            if (ids_.try_emplace(key, block).value == nullptr) {
                ok_ = false;
            }
        }
        const uint32_t ptr = pointer(spv::StorageClass::Uniform, block);
        uniform_buffers_[slot] = new_id();
        put(globals_, spv::Op::OpVariable, {ptr, uniform_buffers_[slot], word(spv::StorageClass::Uniform)});
        decorate(uniform_buffers_[slot], Order::set, spv::Decoration::DescriptorSet, uniform_set);
        decorate(uniform_buffers_[slot], Order::binding, spv::Decoration::Binding, slot);
    }
}

uint32_t Writer::interface_variable(uint32_t value_type, spv::StorageClass storage) {
    const uint32_t ptr = pointer(storage, value_type);
    const uint32_t id = new_id();
    put(globals_, spv::Op::OpVariable, {ptr, id, word(storage)});
    if (!interface_ids_.push_back(id)) {
        ok_ = false;
    }
    return id;
}

// Each input's and output's variable, in instruction order.
void Writer::interface() {
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        const Instruction& in = instructions_[i];
        const bool flat = in.literals[1] == word(Interpolation::flat);
        uint32_t var = 0;
        switch (in.op) {
        case Op::attribute:
            var = interface_variable(type(in.type), spv::StorageClass::Input);
            decorate(var, Order::location, spv::Decoration::Location, in.literals[0]);
            break;
        case Op::varying:
            var = interface_variable(type(in.type), spv::StorageClass::Input);
            decorate(var, Order::location, spv::Decoration::Location, in.literals[0]);
            if (flat) {
                decorate(var, Order::flat, spv::Decoration::Flat);
            }
            break;
        case Op::vertex_index:
            var = interface_variable(type(in.type), spv::StorageClass::Input);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::VertexIndex));
            break;
        case Op::frag_coord:
            var = interface_variable(type(in.type), spv::StorageClass::Input);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::FragCoord));
            break;
        case Op::front_facing:
            var = interface_variable(type(in.type), spv::StorageClass::Input);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::FrontFacing));
            break;
        case Op::color_out:
            var = interface_variable(type(instructions_[in.operands[0]].type), spv::StorageClass::Output);
            decorate(var, Order::location, spv::Decoration::Location, in.literals[0]);
            break;
        case Op::depth_out:
            var = interface_variable(type(instructions_[in.operands[0]].type), spv::StorageClass::Output);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::FragDepth));
            depth_ = true;
            break;
        case Op::coverage_out: {
            // The sample mask is an array of signed words, one for each 32 samples: one here.
            const uint32_t mask = scalar_type(Scalar::i32);
            const uint32_t length = constant(Scalar::u32, 1);
            const uint32_t array = new_id();
            put(globals_, spv::Op::OpTypeArray, {array, mask, length});
            var = interface_variable(array, spv::StorageClass::Output);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::SampleMask));
            break;
        }
        case Op::position_out:
            var = interface_variable(type(instructions_[in.operands[0]].type), spv::StorageClass::Output);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::Position));
            break;
        case Op::point_size_out:
            var = interface_variable(type(instructions_[in.operands[0]].type), spv::StorageClass::Output);
            decorate(var, Order::builtin, spv::Decoration::BuiltIn, word(spv::BuiltIn::PointSize));
            break;
        case Op::varying_out:
            var = interface_variable(type(instructions_[in.operands[0]].type), spv::StorageClass::Output);
            decorate(var, Order::location, spv::Decoration::Location, in.literals[0]);
            if (flat) {
                decorate(var, Order::flat, spv::Decoration::Flat);
            }
            break;
        default: break;
        }
        variables_[i] = var;
    }
}

// An operation on the instruction's operands, of its result type.
uint32_t Writer::value_op(spv::Op op, const Instruction& in) {
    std::array<uint32_t, 6> w{};
    w[0] = type(in.type);
    w[1] = new_id();
    for (uint32_t k = 0; k < in.operand_count; ++k) {
        w[2 + k] = arg(in, k);
    }
    put(function_, op, std::span<const uint32_t>(w.data(), 2u + in.operand_count));
    return w[1];
}

// A GLSL.std.450 instruction on the instruction's operands.
uint32_t Writer::extended_op(GLSLstd450 op, const Instruction& in) {
    std::array<uint32_t, 7> w{};
    w[0] = type(in.type);
    w[1] = new_id();
    w[2] = import_id;
    w[3] = static_cast<uint32_t>(op);
    for (uint32_t k = 0; k < in.operand_count; ++k) {
        w[4 + k] = arg(in, k);
    }
    put(function_, spv::Op::OpExtInst, std::span<const uint32_t>(w.data(), 4u + in.operand_count));
    return w[1];
}

// One instruction's code; its result id, or 0.
uint32_t Writer::instruction(uint32_t index) {
    const Instruction& in = instructions_[index];
    const Scalar s = in.operand_count > 0 ? arg_scalar(in, 0) : in.type.scalar;
    const bool fl = s == Scalar::f32, si = s == Scalar::i32, bo = s == Scalar::boolean;
    const auto by_scalar = [&](spv::Op f, spv::Op i, spv::Op u) { return fl ? f : si ? i : u; };
    const auto ext_by_scalar = [&](GLSLstd450 f, GLSLstd450 i, GLSLstd450 u) { return fl ? f : si ? i : u; };
    switch (in.op) {
    case Op::attribute:
    case Op::varying:
    case Op::vertex_index:
    case Op::frag_coord:
    case Op::front_facing: {
        const uint32_t t = type(in.type);
        const uint32_t id = new_id();
        put(function_, spv::Op::OpLoad, {t, id, variables_[index]});
        return id;
    }
    case Op::constant: {
        if (in.type.rows == 1) {
            return constant(in.type.scalar, in.literals[0]);
        }
        std::array<uint32_t, 6> w{};
        w[0] = type(in.type);
        for (uint32_t k = 0; k < in.literal_count; ++k) {
            w[2 + k] = constant(in.type.scalar, in.literals[k]);
        }
        w[1] = new_id();
        put(globals_, spv::Op::OpConstantComposite, std::span<const uint32_t>(w.data(), 2u + in.literal_count));
        return w[1];
    }
    case Op::storage_load: {
        const uint32_t count = in.literals[1];
        const uint32_t t = type(in.type);
        const uint32_t u = scalar_type(Scalar::u32);
        const uint32_t zero = constant(Scalar::i32, 0);
        const uint32_t ptr = pointer(spv::StorageClass::Uniform, u);
        std::array<uint32_t, 6> loads{};
        for (uint32_t k = 0; k < count; ++k) {
            uint32_t at = arg(in, 0);
            if (k > 0) {
                const uint32_t step = constant(Scalar::u32, k);
                at = new_id();
                put(function_, spv::Op::OpIAdd, {u, at, arg(in, 0), step});
            }
            const uint32_t chain = new_id();
            put(function_, spv::Op::OpAccessChain, {ptr, chain, storage_buffers_[in.literals[0]], zero, at});
            loads[2 + k] = new_id();
            put(function_, spv::Op::OpLoad, {u, loads[2 + k], chain});
        }
        if (count == 1) {
            return loads[2];
        }
        loads[0] = t;
        loads[1] = new_id();
        put(function_, spv::Op::OpCompositeConstruct, std::span<const uint32_t>(loads.data(), 2u + count));
        return loads[1];
    }
    case Op::uniform_load: {
        const uint32_t t = type(in.type);
        const uint32_t zero = constant(Scalar::i32, 0);
        const uint32_t ptr = pointer(spv::StorageClass::Uniform, t);
        const uint32_t chain = new_id();
        put(function_, spv::Op::OpAccessChain, {ptr, chain, uniform_buffers_[in.literals[0]], zero, arg(in, 0)});
        const uint32_t id = new_id();
        put(function_, spv::Op::OpLoad, {t, id, chain});
        return id;
    }
    case Op::add: return value_op(fl ? spv::Op::OpFAdd : spv::Op::OpIAdd, in);
    case Op::sub: return value_op(fl ? spv::Op::OpFSub : spv::Op::OpISub, in);
    case Op::mul: return value_op(fl ? spv::Op::OpFMul : spv::Op::OpIMul, in);
    case Op::div: return value_op(spv::Op::OpFDiv, in);
    case Op::neg: return value_op(fl ? spv::Op::OpFNegate : spv::Op::OpSNegate, in);
    case Op::shl: return value_op(spv::Op::OpShiftLeftLogical, in);
    case Op::shr: return value_op(si ? spv::Op::OpShiftRightArithmetic : spv::Op::OpShiftRightLogical, in);
    case Op::bit_and: return value_op(spv::Op::OpBitwiseAnd, in);
    case Op::bit_or: return value_op(spv::Op::OpBitwiseOr, in);
    case Op::bit_xor: return value_op(spv::Op::OpBitwiseXor, in);
    case Op::bit_not: return value_op(spv::Op::OpNot, in);
    case Op::min: return extended_op(ext_by_scalar(GLSLstd450FMin, GLSLstd450SMin, GLSLstd450UMin), in);
    case Op::max: return extended_op(ext_by_scalar(GLSLstd450FMax, GLSLstd450SMax, GLSLstd450UMax), in);
    case Op::clamp: return extended_op(ext_by_scalar(GLSLstd450FClamp, GLSLstd450SClamp, GLSLstd450UClamp), in);
    case Op::abs: return extended_op(fl ? GLSLstd450FAbs : GLSLstd450SAbs, in);
    case Op::convert: {
        const Scalar to = in.type.scalar;
        if (fl) {
            return value_op(to == Scalar::i32 ? spv::Op::OpConvertFToS : spv::Op::OpConvertFToU, in);
        }
        return value_op(si ? spv::Op::OpConvertSToF : spv::Op::OpConvertUToF, in);
    }
    case Op::bitcast: return value_op(spv::Op::OpBitcast, in);
    case Op::eq: return value_op(bo ? spv::Op::OpLogicalEqual : fl ? spv::Op::OpFOrdEqual : spv::Op::OpIEqual, in);
    case Op::ne:
        return value_op(bo ? spv::Op::OpLogicalNotEqual : fl ? spv::Op::OpFUnordNotEqual : spv::Op::OpINotEqual, in);
    case Op::lt: return value_op(by_scalar(spv::Op::OpFOrdLessThan, spv::Op::OpSLessThan, spv::Op::OpULessThan), in);
    case Op::le:
        return value_op(by_scalar(spv::Op::OpFOrdLessThanEqual, spv::Op::OpSLessThanEqual, spv::Op::OpULessThanEqual),
                        in);
    case Op::gt:
        return value_op(by_scalar(spv::Op::OpFOrdGreaterThan, spv::Op::OpSGreaterThan, spv::Op::OpUGreaterThan), in);
    case Op::ge:
        return value_op(
            by_scalar(spv::Op::OpFOrdGreaterThanEqual, spv::Op::OpSGreaterThanEqual, spv::Op::OpUGreaterThanEqual), in);
    case Op::is_nan: return value_op(spv::Op::OpIsNan, in);
    case Op::logical_and: return value_op(spv::Op::OpLogicalAnd, in);
    case Op::logical_or: return value_op(spv::Op::OpLogicalOr, in);
    case Op::logical_not: return value_op(spv::Op::OpLogicalNot, in);
    case Op::select: return value_op(spv::Op::OpSelect, in);
    case Op::construct: return value_op(spv::Op::OpCompositeConstruct, in);
    case Op::extract: {
        const uint32_t t = type(in.type);
        const uint32_t id = new_id();
        put(function_, spv::Op::OpCompositeExtract, {t, id, arg(in, 0), in.literals[0]});
        return id;
    }
    case Op::shuffle: {
        std::array<uint32_t, 8> w{};
        w[0] = type(in.type);
        w[1] = new_id();
        w[2] = arg(in, 0);
        w[3] = arg(in, in.operand_count - 1u); // one vector passed twice
        for (uint32_t k = 0; k < in.literal_count; ++k) {
            w[4 + k] = in.literals[k];
        }
        put(function_, spv::Op::OpVectorShuffle, std::span<const uint32_t>(w.data(), 4u + in.literal_count));
        return w[1];
    }
    case Op::dot: return value_op(spv::Op::OpDot, in);
    case Op::vector_times_scalar: return value_op(spv::Op::OpVectorTimesScalar, in);
    case Op::vector_times_matrix: return value_op(spv::Op::OpVectorTimesMatrix, in);
    case Op::round_even: return extended_op(GLSLstd450RoundEven, in);
    case Op::sqrt: return extended_op(GLSLstd450Sqrt, in);
    case Op::inverse_sqrt: return extended_op(GLSLstd450InverseSqrt, in);
    case Op::exp2: return extended_op(GLSLstd450Exp2, in);
    case Op::log2: return extended_op(GLSLstd450Log2, in);
    case Op::sin: return extended_op(GLSLstd450Sin, in);
    case Op::cos: return extended_op(GLSLstd450Cos, in);
    case Op::mix: return extended_op(GLSLstd450FMix, in);
    case Op::ddx: return value_op(spv::Op::OpDPdx, in);
    case Op::ddy: return value_op(spv::Op::OpDPdy, in);
    case Op::sample:
    case Op::sample_bias:
    case Op::sample_grad:
    case Op::sample_level: {
        const uint32_t t = type(in.type);
        const uint32_t image = new_id();
        put(function_, spv::Op::OpLoad, {sampled_image_type_, image, textures_[in.literals[0]]});
        const uint32_t id = new_id();
        switch (in.op) {
        case Op::sample: put(function_, spv::Op::OpImageSampleImplicitLod, {t, id, image, arg(in, 0)}); break;
        case Op::sample_bias:
            put(function_, spv::Op::OpImageSampleImplicitLod,
                {t, id, image, arg(in, 0), word(spv::ImageOperandsMask::Bias), arg(in, 1)});
            break;
        case Op::sample_grad:
            put(function_, spv::Op::OpImageSampleExplicitLod,
                {t, id, image, arg(in, 0), word(spv::ImageOperandsMask::Grad), arg(in, 1), arg(in, 2)});
            break;
        default:
            put(function_, spv::Op::OpImageSampleExplicitLod,
                {t, id, image, arg(in, 0), word(spv::ImageOperandsMask::Lod), arg(in, 1)});
            break;
        }
        return id;
    }
    case Op::sample_compare: {
        const uint32_t t = type(in.type);
        const uint32_t lod = constant(Scalar::f32, 0);
        const uint32_t image = new_id();
        put(function_, spv::Op::OpLoad, {shadow_image_type_, image, textures_[in.literals[0]]});
        const uint32_t id = new_id();
        put(function_, spv::Op::OpImageSampleDrefExplicitLod,
            {t, id, image, arg(in, 0), arg(in, 1), word(spv::ImageOperandsMask::Lod), lod});
        return id;
    }
    case Op::sample_array_level: {
        const uint32_t t = type(in.type);
        const uint32_t image = new_id();
        put(function_, spv::Op::OpLoad, {array_image_type_, image, textures_[in.literals[0]]});
        const uint32_t id = new_id();
        put(function_, spv::Op::OpImageSampleExplicitLod,
            {t, id, image, arg(in, 0), word(spv::ImageOperandsMask::Lod), arg(in, 1)});
        return id;
    }
    case Op::ray_blocked: {
        // Skip hardware ray-query initialization and traversal completely when mask's low 8 bits are 0 or max_t <=
        // min_t. Otherwise the committed intersection after one proceed completes the query (every instance opaque,
        // terminate on first hit).
        const uint32_t f3 = type({Scalar::f32, 3, 1}), f1 = scalar_type(Scalar::f32), u = scalar_type(Scalar::u32),
                       b1 = scalar_type(Scalar::boolean);
        std::array<uint32_t, 4> ray{}; // origin, least length, direction, greatest length
        for (uint32_t k = 0; k < 2; ++k) {
            ray[2 * k] = new_id();
            put(function_, spv::Op::OpVectorShuffle, {f3, ray[2 * k], arg(in, k), arg(in, k), 0, 1, 2});
            ray[2 * k + 1] = new_id();
            put(function_, spv::Op::OpCompositeExtract, {f1, ray[2 * k + 1], arg(in, k), 3});
        }
        const uint32_t mask8 = new_id(), mask_nz = new_id(), len_pos = new_id(), active = new_id();
        put(function_, spv::Op::OpBitwiseAnd, {u, mask8, arg(in, 2), constant(Scalar::u32, 0xFFu)});
        put(function_, spv::Op::OpINotEqual, {b1, mask_nz, mask8, constant(Scalar::u32, 0)});
        put(function_, spv::Op::OpFOrdGreaterThan, {b1, len_pos, ray[3], ray[1]});
        put(function_, spv::Op::OpLogicalAnd, {b1, active, mask_nz, len_pos});
        const uint32_t pre = label_, trace = new_id(), done = new_id();
        put(function_, spv::Op::OpSelectionMerge, {done, word(spv::SelectionControlMask::MaskNone)});
        put(function_, spv::Op::OpBranchConditional, {active, trace, done});
        put(function_, spv::Op::OpLabel, {trace});
        const uint32_t scene = new_id();
        put(function_, spv::Op::OpLoad, {ray_scene_type_, scene, ray_scenes_[in.literals[0]]});
        const uint32_t flags =
            constant(Scalar::u32, word(spv::RayFlagsMask::OpaqueKHR) | word(spv::RayFlagsMask::TerminateOnFirstHitKHR));
        put(function_, spv::Op::OpRayQueryInitializeKHR,
            {ray_query_, scene, flags, arg(in, 2), ray[0], ray[1], ray[2], ray[3]});
        const uint32_t proceed = new_id();
        put(function_, spv::Op::OpRayQueryProceedKHR, {b1, proceed, ray_query_});
        const uint32_t kind = new_id();
        put(function_, spv::Op::OpRayQueryGetIntersectionTypeKHR, {u, kind, ray_query_, constant(Scalar::u32, 1)});
        const uint32_t hit = new_id();
        put(function_, spv::Op::OpINotEqual, {b1, hit, kind, constant(Scalar::u32, 0)}); // 0: none committed
        put(function_, spv::Op::OpBranch, {done});
        put(function_, spv::Op::OpLabel, {done});
        label_ = done;
        const uint32_t id = new_id();
        put(function_, spv::Op::OpPhi, {b1, id, hit, trace, constant(Scalar::boolean, 0), pre});
        return id;
    }
    case Op::ray_candidates: {
        // Guard the ray query with (mask & 0xFF) != 0 && max_t > min_t so zero-mask and zero-length rays bypass
        // OpRayQueryInitializeKHR and hardware BVH traversal completely.
        const uint32_t f3 = type({Scalar::f32, 3, 1}), f1 = scalar_type(Scalar::f32), u = scalar_type(Scalar::u32),
                       b1 = scalar_type(Scalar::boolean);
        std::array<uint32_t, 4> ray{};
        for (uint32_t k = 0; k < 2; ++k) {
            ray[2 * k] = new_id();
            put(function_, spv::Op::OpVectorShuffle, {f3, ray[2 * k], arg(in, k), arg(in, k), 0, 1, 2});
            ray[2 * k + 1] = new_id();
            put(function_, spv::Op::OpCompositeExtract, {f1, ray[2 * k + 1], arg(in, k), 3});
        }
        const uint32_t mask8 = new_id(), mask_nz = new_id(), len_pos = new_id(), active = new_id();
        put(function_, spv::Op::OpBitwiseAnd, {u, mask8, arg(in, 2), constant(Scalar::u32, 0xFFu)});
        put(function_, spv::Op::OpINotEqual, {b1, mask_nz, mask8, constant(Scalar::u32, 0)});
        put(function_, spv::Op::OpFOrdGreaterThan, {b1, len_pos, ray[3], ray[1]});
        put(function_, spv::Op::OpLogicalAnd, {b1, active, mask_nz, len_pos});
        ray_.pre = label_;
        ray_.skip_merge = new_id();
        const uint32_t init = new_id();
        put(function_, spv::Op::OpSelectionMerge, {ray_.skip_merge, word(spv::SelectionControlMask::MaskNone)});
        put(function_, spv::Op::OpBranchConditional, {active, init, ray_.skip_merge});
        put(function_, spv::Op::OpLabel, {init});
        const uint32_t scene = new_id();
        put(function_, spv::Op::OpLoad, {ray_scene_type_, scene, ray_scenes_[in.literals[0]]});
        bool nearest = false;
        for (uint32_t k = index + 1; k < instructions_.size(); ++k) {
            const Instruction& end = instructions_[k];
            if ((end.op == Op::ray_candidates_end || end.op == Op::ray_nearest_end ||
                 end.op == Op::ray_nearest_hit_end) &&
                end.operands[0] == index) {
                nearest = end.op == Op::ray_nearest_end || end.op == Op::ray_nearest_hit_end;
                break;
            }
        }
        const uint32_t flags = constant(Scalar::u32, nearest ? word(spv::RayFlagsMask::MaskNone)
                                                             : word(spv::RayFlagsMask::TerminateOnFirstHitKHR));
        put(function_, spv::Op::OpRayQueryInitializeKHR,
            {ray_query_, scene, flags, arg(in, 2), ray[0], ray[1], ray[2], ray[3]});
        ray_.header = new_id();
        ray_.next = new_id();
        ray_.merge = new_id();
        const uint32_t test = new_id(), body = new_id();
        put(function_, spv::Op::OpBranch, {ray_.header});
        put(function_, spv::Op::OpLabel, {ray_.header});
        put(function_, spv::Op::OpLoopMerge, {ray_.merge, ray_.next, word(spv::LoopControlMask::MaskNone)});
        put(function_, spv::Op::OpBranch, {test});
        put(function_, spv::Op::OpLabel, {test});
        const uint32_t proceed = new_id();
        put(function_, spv::Op::OpRayQueryProceedKHR, {b1, proceed, ray_query_});
        put(function_, spv::Op::OpBranchConditional, {proceed, body, ray_.merge});
        put(function_, spv::Op::OpLabel, {body});
        label_ = body;
        const uint32_t candidate = constant(Scalar::u32, 0);
        const uint32_t custom = new_id(), triangle = new_id();
        put(function_, spv::Op::OpRayQueryGetIntersectionInstanceCustomIndexKHR, {u, custom, ray_query_, candidate});
        put(function_, spv::Op::OpRayQueryGetIntersectionPrimitiveIndexKHR, {u, triangle, ray_query_, candidate});
        const uint32_t id = new_id();
        put(function_, spv::Op::OpCompositeConstruct, {type(in.type), id, custom, triangle});
        return id;
    }
    case Op::ray_candidate_barycentrics: {
        const uint32_t id = new_id();
        put(function_, spv::Op::OpRayQueryGetIntersectionBarycentricsKHR,
            {type(in.type), id, ray_query_, constant(Scalar::u32, 0)});
        return id;
    }
    case Op::ray_candidates_end:
    case Op::ray_nearest_end:
    case Op::ray_nearest_hit_end: {
        // The candidate confirmed where commit is, the continue block back to the header, then the merge, where the
        // committed intersection's type tells whether there is one, and ray_nearest_end's its length or -1; then merge
        // with the skipped-ray path via OpPhi.
        const uint32_t b1 = scalar_type(Scalar::boolean);
        const uint32_t confirm = new_id(), after = new_id();
        put(function_, spv::Op::OpSelectionMerge, {after, word(spv::SelectionControlMask::MaskNone)});
        put(function_, spv::Op::OpBranchConditional, {arg(in, 1), confirm, after});
        put(function_, spv::Op::OpLabel, {confirm});
        put(function_, spv::Op::OpRayQueryConfirmIntersectionKHR, {ray_query_});
        put(function_, spv::Op::OpBranch, {after});
        put(function_, spv::Op::OpLabel, {after});
        put(function_, spv::Op::OpBranch, {ray_.next});
        put(function_, spv::Op::OpLabel, {ray_.next});
        put(function_, spv::Op::OpBranch, {ray_.header});
        put(function_, spv::Op::OpLabel, {ray_.merge});
        const uint32_t kind = new_id();
        put(function_, spv::Op::OpRayQueryGetIntersectionTypeKHR,
            {scalar_type(Scalar::u32), kind, ray_query_, constant(Scalar::u32, 1)});
        const uint32_t hit = new_id();
        put(function_, spv::Op::OpINotEqual, {b1, hit, kind, constant(Scalar::u32, 0)}); // 0: none committed
        if (in.op == Op::ray_candidates_end) {
            put(function_, spv::Op::OpBranch, {ray_.skip_merge});
            put(function_, spv::Op::OpLabel, {ray_.skip_merge});
            label_ = ray_.skip_merge;
            const uint32_t id = new_id();
            put(function_, spv::Op::OpPhi, {b1, id, hit, ray_.merge, constant(Scalar::boolean, 0), ray_.pre});
            return id;
        }
        const uint32_t f1 = scalar_type(Scalar::f32), length = new_id(), t_hit = new_id();
        const uint32_t neg_one = constant(Scalar::f32, std::bit_cast<uint32_t>(-1.0f));
        put(function_, spv::Op::OpRayQueryGetIntersectionTKHR, {f1, length, ray_query_, constant(Scalar::u32, 1)});
        put(function_, spv::Op::OpSelect, {f1, t_hit, hit, length, neg_one});
        if (in.op == Op::ray_nearest_end) {
            put(function_, spv::Op::OpBranch, {ray_.skip_merge});
            put(function_, spv::Op::OpLabel, {ray_.skip_merge});
            label_ = ray_.skip_merge;
            const uint32_t id = new_id();
            put(function_, spv::Op::OpPhi, {f1, id, t_hit, ray_.merge, neg_one, ray_.pre});
            return id;
        }
        const uint32_t u = scalar_type(Scalar::u32), u2 = type(in.type);
        const uint32_t t_bits = new_id(), raw_cid = new_id(), cid = new_id();
        const uint32_t neg_one_u = constant(Scalar::u32, std::bit_cast<uint32_t>(-1.0f));
        const uint32_t zero_u = constant(Scalar::u32, 0u);
        put(function_, spv::Op::OpBitcast, {u, t_bits, t_hit});
        put(function_, spv::Op::OpRayQueryGetIntersectionInstanceCustomIndexKHR,
            {u, raw_cid, ray_query_, constant(Scalar::u32, 1)});
        put(function_, spv::Op::OpSelect, {u, cid, hit, raw_cid, zero_u});
        put(function_, spv::Op::OpBranch, {ray_.skip_merge});
        put(function_, spv::Op::OpLabel, {ray_.skip_merge});
        label_ = ray_.skip_merge;
        const uint32_t t_phi = new_id(), cid_phi = new_id(), id = new_id();
        put(function_, spv::Op::OpPhi, {u, t_phi, t_bits, ray_.merge, neg_one_u, ray_.pre});
        put(function_, spv::Op::OpPhi, {u, cid_phi, cid, ray_.merge, zero_u, ray_.pre});
        put(function_, spv::Op::OpCompositeConstruct, {u2, id, t_phi, cid_phi});
        return id;
    }
    case Op::discard_if: {
        const uint32_t kill = new_id();
        const uint32_t merge = new_id();
        put(function_, spv::Op::OpSelectionMerge, {merge, word(spv::SelectionControlMask::MaskNone)});
        put(function_, spv::Op::OpBranchConditional, {arg(in, 0), kill, merge});
        put(function_, spv::Op::OpLabel, {kill});
        put(function_, spv::Op::OpKill, {});
        put(function_, spv::Op::OpLabel, {merge});
        label_ = merge;
        return 0;
    }
    case Op::loop_begin: return loop_begin(index);
    case Op::loop_carry: return results_[index]; // its phi, which loop_begin wrote
    case Op::loop_next: patch(next_at_[in.operands[0]], arg(in, 1)); return 0;
    case Op::loop_end: loop_end(); return 0;
    case Op::if_begin: {
        const uint32_t body = new_id(), merge = new_id();
        if_stack_[if_depth_++] = {label_, merge};
        put(function_, spv::Op::OpSelectionMerge, {merge, word(spv::SelectionControlMask::MaskNone)});
        put(function_, spv::Op::OpBranchConditional, {arg(in, 0), body, merge});
        put(function_, spv::Op::OpLabel, {body});
        label_ = body;
        return 0;
    }
    case Op::if_end: {
        const IfBlock blk = if_stack_[--if_depth_];
        last_if_before_ = blk.before;
        last_if_end_ = label_;
        put(function_, spv::Op::OpBranch, {blk.merge});
        put(function_, spv::Op::OpLabel, {blk.merge});
        label_ = blk.merge;
        return 0;
    }
    case Op::if_merge: {
        const uint32_t id = new_id();
        put(function_, spv::Op::OpPhi, {type(in.type), id, arg(in, 0), last_if_before_, arg(in, 1), last_if_end_});
        return id;
    }
    case Op::coverage_out: {
        const uint32_t mask = scalar_type(Scalar::i32);
        const uint32_t zero = constant(Scalar::i32, 0);
        const uint32_t ptr = pointer(spv::StorageClass::Output, mask);
        const uint32_t word0 = new_id();
        put(function_, spv::Op::OpBitcast, {mask, word0, arg(in, 0)});
        const uint32_t chain = new_id();
        put(function_, spv::Op::OpAccessChain, {ptr, chain, variables_[index], zero});
        put(function_, spv::Op::OpStore, {chain, word0});
        return 0;
    }
    case Op::color_out:
    case Op::depth_out:
    case Op::position_out:
    case Op::point_size_out:
    case Op::varying_out: put(function_, spv::Op::OpStore, {variables_[index], arg(in, 0)}); return 0;
    }
    return 0;
}

// A loop: the header's phis for the index and each carry, whose values from the continue block loop_next and loop_end
// fill in, then the test, the merge and the body. Its index's result id.
uint32_t Writer::loop_begin(uint32_t index) {
    loop_.header = new_id();
    loop_.body = new_id();
    loop_.next = new_id();
    loop_.merge = new_id();
    loop_.index = new_id();
    const uint32_t u32 = scalar_type(Scalar::u32);
    put(function_, spv::Op::OpBranch, {loop_.header});
    put(function_, spv::Op::OpLabel, {loop_.header});
    put(function_, spv::Op::OpPhi, {u32, loop_.index, constant(Scalar::u32, 0), label_, 0, loop_.next});
    loop_.index_next_at = static_cast<uint32_t>(function_.size()) - 2;
    for (uint32_t k = index + 1; k < instructions_.size() && instructions_[k].op == Op::loop_carry; ++k) {
        const Instruction& carry = instructions_[k];
        results_[k] = new_id();
        put(function_, spv::Op::OpPhi, {type(carry.type), results_[k], arg(carry, 0), label_, 0, loop_.next});
        next_at_[k] = static_cast<uint32_t>(function_.size()) - 2;
    }
    const uint32_t below = new_id();
    put(function_, spv::Op::OpULessThan,
        {scalar_type(Scalar::boolean), below, loop_.index, arg(instructions_[index], 0)});
    put(function_, spv::Op::OpLoopMerge, {loop_.merge, loop_.next, word(spv::LoopControlMask::MaskNone)});
    put(function_, spv::Op::OpBranchConditional, {below, loop_.body, loop_.merge});
    put(function_, spv::Op::OpLabel, {loop_.body});
    label_ = loop_.body;
    return loop_.index;
}

// The loop's end: the next index, the continue block back to the header, then the merge.
void Writer::loop_end() {
    const uint32_t u32 = scalar_type(Scalar::u32);
    put(function_, spv::Op::OpBranch, {loop_.next});
    put(function_, spv::Op::OpLabel, {loop_.next});
    const uint32_t next = new_id();
    put(function_, spv::Op::OpIAdd, {u32, next, loop_.index, constant(Scalar::u32, 1)});
    patch(loop_.index_next_at, next);
    put(function_, spv::Op::OpBranch, {loop_.header});
    put(function_, spv::Op::OpLabel, {loop_.merge});
    label_ = loop_.merge;
}

// The function: its label, each instruction, the return.
void Writer::body() {
    put(function_, spv::Op::OpFunction, {void_id, main_id, word(spv::FunctionControlMask::MaskNone), function_type_id});
    label_ = new_id();
    put(function_, spv::Op::OpLabel, {label_});
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        results_[i] = instruction(i);
        if (instructions_[i].exact) {
            decorate(results_[i], Order::no_contraction, spv::Decoration::NoContraction);
        }
    }
    put(function_, spv::Op::OpReturn, {});
    put(function_, spv::Op::OpFunctionEnd, {});
}

bool Writer::write(Vector<uint32_t>* words) {
    if (!results_.resize(instructions_.size(), 0) || !variables_.resize(instructions_.size(), 0) ||
        !next_at_.resize(instructions_.size(), 0)) {
        return false;
    }
    put(globals_, spv::Op::OpTypeVoid, {void_id});
    put(globals_, spv::Op::OpTypeFunction, {function_type_id, void_id});
    resources();
    interface();
    body();
    if (!ok_) {
        return false;
    }

    // The sections, in SPIR-V's order.
    Vector<uint32_t> head;
    const bool fragment = program_.stage() == Stage::fragment;
    put(head, spv::Op::OpCapability, {word(spv::Capability::Shader)});
    if (program_.ray_scenes() > 0) {
        put(head, spv::Op::OpCapability, {word(spv::Capability::RayQueryKHR)});
        put(head, spv::Op::OpExtension, {0x5F565053, 0x5F52484B, 0x5F796172, 0x72657571, 0x79}); // "SPV_KHR_ray_query"
    }
    put(head, spv::Op::OpExtInstImport, {import_id, 0x4C534C47, 0x6474732E, 0x3035342E, 0}); // "GLSL.std.450"
    put(head, spv::Op::OpMemoryModel, {word(spv::AddressingModel::Logical), word(spv::MemoryModel::GLSL450)});
    {
        Vector<uint32_t> entry;
        const spv::ExecutionModel model = fragment ? spv::ExecutionModel::Fragment : spv::ExecutionModel::Vertex;
        if (!entry.reserve(4 + interface_ids_.size()) || !entry.push_back(word(model)) || !entry.push_back(main_id) ||
            !entry.push_back(0x6E69616D) || !entry.push_back(0)) { // "main"
            return false;
        }
        for (const uint32_t id : interface_ids_) {
            if (!entry.push_back(id)) {
                return false;
            }
        }
        put(head, spv::Op::OpEntryPoint, std::span<const uint32_t>(entry.data(), entry.size()));
    }
    if (fragment) {
        put(head, spv::Op::OpExecutionMode, {main_id, word(spv::ExecutionMode::OriginUpperLeft)});
        if (program_.early_fragment_tests()) {
            put(head, spv::Op::OpExecutionMode, {main_id, word(spv::ExecutionMode::EarlyFragmentTests)});
        }
        if (depth_) {
            put(head, spv::Op::OpExecutionMode, {main_id, word(spv::ExecutionMode::DepthReplacing)});
        }
    }
    std::sort(decorations_.begin(), decorations_.end(), [](const Decoration& a, const Decoration& b) {
        return a.id != b.id ? a.id < b.id : word(a.order) < word(b.order);
    });
    for (const Decoration& d : decorations_) {
        const uint32_t decoration = word(d.decoration);
        if (d.member && d.has_operand) {
            put(head, spv::Op::OpMemberDecorate, {d.id, 0, decoration, d.operand});
        } else if (d.member) {
            put(head, spv::Op::OpMemberDecorate, {d.id, 0, decoration});
        } else if (d.has_operand) {
            put(head, spv::Op::OpDecorate, {d.id, decoration, d.operand});
        } else {
            put(head, spv::Op::OpDecorate, {d.id, decoration});
        }
    }
    if (!ok_) {
        return false;
    }

    Vector<uint32_t> all;
    const std::array<uint32_t, 5> header{spv::MagicNumber, 0x00010000, 0, next_id_, 0};
    if (!all.reserve(header.size() + head.size() + globals_.size() + function_.size())) {
        return false;
    }
    for (const std::span<const uint32_t> section :
         {std::span<const uint32_t>(header.data(), header.size()), std::span<const uint32_t>(head.data(), head.size()),
          std::span<const uint32_t>(globals_.data(), globals_.size()),
          std::span<const uint32_t>(function_.data(), function_.size())}) {
        for (const uint32_t w : section) {
            if (!all.push_back(w)) {
                return false;
            }
        }
    }
    *words = std::move(all);
    return true;
}

} // namespace

sl_result write_spirv(const Program& program, Spirv* out) {
    if (out == nullptr || !program.finished()) {
        return SL_ERROR_INVALID_ARGUMENT;
    }
    Vector<uint32_t> words;
    {
        Writer writer(program);
        if (!writer.write(&words)) {
            return SL_ERROR_OUT_OF_MEMORY;
        }
    }
    out->words = std::move(words);
    out->bindings = {program.textures(), 0, program.storage_buffers(),
                     static_cast<uint32_t>(program.uniform_rows().size()), program.ray_scenes()};
    return SL_OK;
}

} // namespace sonar::material_ir

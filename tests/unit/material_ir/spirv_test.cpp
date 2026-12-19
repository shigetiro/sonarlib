// SPDX-License-Identifier: GPL-3.0-or-later
// material_ir_spirv: spirv-val vulkan1.0 on every test program's module, and a module broken by hand rejected; the
// smallest module word for word; the same words twice; the opcode or GLSL.std.450 number of each row; NoContraction on
// the exact instructions alone; each resource's set and binding; and out of memory.
#include "fs_test_util.hpp"
#include "programs.hpp"

#include <material_ir/spirv.hpp>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifndef SL_TEST_SPIRV_VAL
#error "SL_TEST_SPIRV_VAL must name spirv-val"
#endif

namespace sonar::material_ir::test {
namespace {

using ::sonar::test::read_host_file;
using ::sonar::test::TempDir;
using ::sonar::test::write_host_file;

// The numbers of the SPIR-V 1.0 specification and of GLSL.std.450, written from the specifications and not taken from
// SPIRV-Headers, so the writer is checked against them and not against itself.
namespace spec {
constexpr uint32_t magic = 0x07230203;
// Opcodes.
constexpr uint32_t Extension = 10, ExtInstImport = 11, ExtInst = 12, MemoryModel = 14, EntryPoint = 15,
                   ExecutionMode = 16, Capability = 17;
constexpr uint32_t TypeVoid = 19, TypeInt = 21, TypeVector = 23, TypeFunction = 33, TypeArray = 28,
                   TypeRuntimeArray = 29, TypeStruct = 30, TypePointer = 32;
constexpr uint32_t ConstantTrue = 41, ConstantFalse = 42, Constant = 43, ConstantComposite = 44;
constexpr uint32_t Function = 54, FunctionEnd = 56, Variable = 59, Load = 61, Store = 62, AccessChain = 65;
constexpr uint32_t Bitcast = 124;
constexpr uint32_t Decorate = 71, MemberDecorate = 72;
constexpr uint32_t CompositeConstruct = 80;
constexpr uint32_t ImageSampleImplicitLod = 87, ImageSampleExplicitLod = 88, ImageSampleDrefExplicitLod = 90;
constexpr uint32_t TypeImage = 25, TypeSampledImage = 27;
constexpr uint32_t IAdd = 128, FAdd = 129, FSub = 131, FMul = 133, FDiv = 136, VectorTimesScalar = 142,
                   VectorTimesMatrix = 144, Dot = 148;
constexpr uint32_t Select = 169, INotEqual = 171, ULessThan = 176, FOrdLessThan = 184;
constexpr uint32_t VectorShuffle = 79, CompositeExtract = 81;
constexpr uint32_t TypeRayQuery = 4472, RayQueryInitialize = 4473, RayQueryProceed = 4477,
                   RayQueryGetIntersectionType = 4479, TypeAccelerationStructure = 5341;
constexpr uint32_t RayQueryConfirmIntersection = 4476, RayQueryGetIntersectionInstanceCustomIndex = 6019,
                   RayQueryGetIntersectionPrimitiveIndex = 6023, RayQueryGetIntersectionBarycentrics = 6024,
                   RayQueryGetIntersectionT = 6018;
constexpr uint32_t DPdx = 207, DPdy = 208;
constexpr uint32_t Phi = 245, LoopMerge = 246, SelectionMerge = 247, Label = 248, Branch = 249, BranchConditional = 250,
                   Kill = 252, Return = 253;
// Decorations, built-ins, storage classes, execution models and modes, image operands.
constexpr uint32_t Block = 2, BufferBlock = 3, ArrayStride = 6, BuiltIn = 11, Flat = 14, NonWritable = 24,
                   Location = 30, Binding = 33, DescriptorSet = 34, Offset = 35, NoContraction = 42;
constexpr uint32_t Position = 0, PointSize = 1, FragCoord = 15, FrontFacing = 17, SampleMask = 20, FragDepth = 22,
                   VertexIndex = 42;
constexpr uint32_t UniformConstant = 0, Input = 1, Uniform = 2, Output = 3, Private = 6;
constexpr uint32_t RayQueryCapability = 4472;
constexpr uint32_t Vertex = 0, Fragment = 4;
constexpr uint32_t OriginUpperLeft = 7, EarlyFragmentTests = 9, DepthReplacing = 12;
constexpr uint32_t Bias = 1, Lod = 2, Grad = 4;
} // namespace spec

constexpr uint32_t absent = 0xFFFFFFFF;

// ---- Reading a module -----------------------------------------------------------------------------------------------

struct Inst {
    uint32_t opcode = 0;
    std::vector<uint32_t> w; // w[0] is the word count and opcode
    uint32_t operator[](size_t k) const { return k < w.size() ? w[k] : absent; }
};

// The result id is word 1 for these, word 2 (after the result type) for every other op that makes one.
bool id_first(uint32_t op) {
    return op == spec::ExtInstImport || (op >= spec::TypeVoid && op <= spec::TypeFunction) || op == spec::Label ||
           op == spec::TypeRayQuery || op == spec::TypeAccelerationStructure;
}
bool no_result(uint32_t op) {
    switch (op) {
    case spec::Extension:
    case spec::RayQueryInitialize:
    case spec::RayQueryConfirmIntersection:
    case spec::MemoryModel:
    case spec::EntryPoint:
    case spec::ExecutionMode:
    case spec::Capability:
    case spec::Decorate:
    case spec::MemberDecorate:
    case spec::Store:
    case spec::LoopMerge:
    case spec::SelectionMerge:
    case spec::Branch:
    case spec::BranchConditional:
    case spec::Kill:
    case spec::Return:
    case spec::FunctionEnd: return true;
    default: return false;
    }
}

struct Module {
    std::vector<Inst> insts;
    std::map<uint32_t, size_t> defs;
    size_t body_begin = 0, body_end = 0;
    uint32_t bound = 0;

    explicit Module(const Vector<uint32_t>& words) {
        REQUIRE(words.size() >= 5);
        CHECK_EQ(words[0], spec::magic);
        bound = words[3];
        size_t at = 5;
        while (at < words.size()) {
            const uint32_t count = words[at] >> 16;
            REQUIRE(count > 0);
            REQUIRE(at + count <= words.size());
            Inst in;
            in.opcode = words[at] & 0xFFFF;
            in.w.assign(words.data() + at, words.data() + at + count);
            if (!no_result(in.opcode)) {
                const uint32_t id = id_first(in.opcode) ? in[1] : in[2];
                CHECK(id < bound);
                CHECK(defs.find(id) == defs.end());
                defs[id] = insts.size();
            }
            if (in.opcode == spec::Function) {
                body_begin = insts.size();
            }
            if (in.opcode == spec::FunctionEnd) {
                body_end = insts.size();
            }
            insts.push_back(std::move(in));
            at += count;
        }
        CHECK(body_begin < body_end);
    }

    const Inst* def(uint32_t id) const {
        const auto found = defs.find(id);
        return found == defs.end() ? nullptr : &insts[found->second];
    }
    // The operand of id's decoration, 0 for one without; absent when id lacks it.
    uint32_t decoration(uint32_t id, uint32_t decoration) const {
        for (const Inst& in : insts) {
            if (in.opcode == spec::Decorate && in[1] == id && in[2] == decoration) {
                return in.w.size() > 3 ? in[3] : 0;
            }
        }
        return absent;
    }
    bool decorated(uint32_t id, uint32_t d) const { return decoration(id, d) != absent; }
    uint32_t member_decoration(uint32_t id, uint32_t decoration) const {
        for (const Inst& in : insts) {
            if (in.opcode == spec::MemberDecorate && in[1] == id && in[2] == 0 && in[3] == decoration) {
                return in.w.size() > 4 ? in[4] : 0;
            }
        }
        return absent;
    }
    size_t count(uint32_t opcode) const {
        size_t n = 0;
        for (const Inst& in : insts) {
            n += in.opcode == opcode ? 1 : 0;
        }
        return n;
    }
    std::vector<const Inst*> body(uint32_t opcode) const {
        std::vector<const Inst*> found;
        for (size_t k = body_begin; k < body_end; ++k) {
            if (insts[k].opcode == opcode) {
                found.push_back(&insts[k]);
            }
        }
        return found;
    }
    const Inst* final_store() const {
        const std::vector<const Inst*> stores = body(spec::Store);
        return stores.empty() ? nullptr : stores.back();
    }
    bool has_mode(uint32_t mode) const {
        for (const Inst& in : insts) {
            if (in.opcode == spec::ExecutionMode && in[2] == mode) {
                return true;
            }
        }
        return false;
    }
    // The variables of a storage class, in id order.
    std::vector<const Inst*> variables(uint32_t storage) const {
        std::vector<const Inst*> found;
        for (const Inst& in : insts) {
            if (in.opcode == spec::Variable && in[3] == storage) {
                found.push_back(&in);
            }
        }
        return found;
    }
    // A variable's pointee: its pointer type's word 3.
    uint32_t pointee(const Inst& variable) const {
        const Inst* pointer = def(variable[1]);
        return pointer != nullptr && pointer->opcode == spec::TypePointer ? (*pointer)[3] : absent;
    }
    const Inst* entry_point() const {
        for (const Inst& in : insts) {
            if (in.opcode == spec::EntryPoint) {
                return &in;
            }
        }
        return nullptr;
    }
};

// ---- Writing --------------------------------------------------------------------------------------------------------

std::string quoted(const std::string& text) { return "\"" + text + "\""; }

std::string bytes(const uint32_t* words, size_t count) {
    return std::string(reinterpret_cast<const char*>(words), count * sizeof(uint32_t));
}

// spirv-val --target-env vulkan1.0 on the words, its output in *output; its exit status.
int spirv_val(const TempDir& tmp, const std::string& name, const uint32_t* words, size_t count, std::string* output) {
    const std::string file = tmp / (name + ".spv").c_str();
    const std::string out = tmp / (name + ".out").c_str();
    write_host_file(file, bytes(words, count));
    const std::string command =
        quoted(SL_TEST_SPIRV_VAL) + " --target-env vulkan1.0 " + quoted(file) + " > " + quoted(out) + " 2>&1";
    const int status = sonar::test::run_shell_command(command);
    *output = read_host_file(out);
    return status;
}

// Builds and writes listed program n.
void write_listed(uint32_t n, Program* out, Spirv* spirv) {
    const Listed listed = program(n);
    Error error{};
    REQUIRE_EQ(make(listed, out, &error), SL_OK);
    REQUIRE_EQ(write_spirv(*out, spirv), SL_OK);
}

void print_program(const Listed& listed, int before) {
    if (::sonar::test::case_failures() != before) {
        std::printf("    in: %s %s\n", listed.kind, listed.name);
    }
}

// ---- The rows' numbers ----------------------------------------------------------------------------------------------

struct Number {
    uint32_t opcode, ext; // ext: the GLSL.std.450 number when opcode is ExtInst
};

// From the SPIR-V 1.0 specification's opcodes and GLSL.std.450's instructions, by the first operand's scalar.
Number expected(Op op, Scalar operand, Scalar result) {
    const bool f = operand == Scalar::f32, i = operand == Scalar::i32, b = operand == Scalar::boolean;
    const auto by = [&](uint32_t fv, uint32_t iv, uint32_t uv) { return Number{f ? fv : i ? iv : uv, 0}; };
    const auto ext = [&](uint32_t fv, uint32_t iv, uint32_t uv) { return Number{spec::ExtInst, f ? fv : i ? iv : uv}; };
    switch (op) {
    case Op::add: return by(129, 128, 128);
    case Op::sub: return by(131, 130, 130);
    case Op::mul: return by(133, 132, 132);
    case Op::div: return {136, 0};
    case Op::neg: return by(127, 126, 126);
    case Op::shl: return {196, 0};
    case Op::shr: return by(0, 195, 194);
    case Op::bit_and: return {199, 0};
    case Op::bit_or: return {197, 0};
    case Op::bit_xor: return {198, 0};
    case Op::bit_not: return {200, 0};
    case Op::min: return ext(37, 39, 38);
    case Op::max: return ext(40, 42, 41);
    case Op::clamp: return ext(43, 45, 44);
    case Op::abs: return ext(4, 5, 0);
    case Op::convert:
        if (f) {
            return {result == Scalar::i32 ? 110u : 109u, 0};
        }
        return {i ? 111u : 112u, 0};
    case Op::bitcast: return {124, 0};
    case Op::eq: return {b ? 164u : f ? 180u : 170u, 0};
    case Op::ne: return {b ? 165u : f ? 183u : 171u, 0};
    case Op::lt: return by(184, 177, 176);
    case Op::le: return by(188, 179, 178);
    case Op::gt: return by(186, 173, 172);
    case Op::ge: return by(190, 175, 174);
    case Op::is_nan: return {156, 0};
    case Op::logical_and: return {167, 0};
    case Op::logical_or: return {166, 0};
    case Op::logical_not: return {168, 0};
    case Op::select: return {169, 0};
    case Op::construct: return {80, 0};
    case Op::extract: return {81, 0};
    case Op::shuffle: return {79, 0};
    case Op::dot: return {148, 0};
    case Op::vector_times_scalar: return {142, 0};
    case Op::vector_times_matrix: return {144, 0};
    case Op::round_even: return {spec::ExtInst, 2};
    case Op::sqrt: return {spec::ExtInst, 31};
    case Op::inverse_sqrt: return {spec::ExtInst, 32};
    case Op::exp2: return {spec::ExtInst, 29};
    case Op::log2: return {spec::ExtInst, 30};
    case Op::sin: return {spec::ExtInst, 13};
    case Op::cos: return {spec::ExtInst, 14};
    case Op::mix: return {spec::ExtInst, 46};
    case Op::ddx: return {spec::DPdx, 0};
    case Op::ddy: return {spec::DPdy, 0};
    default: return {0, 0};
    }
}

bool integer(Scalar s) { return s == Scalar::i32 || s == Scalar::u32; }

// The variable an OpLoad reads.
const Inst* loaded(const Module& m, const Inst& load) {
    REQUIRE_EQ(load.opcode, spec::Load);
    const Inst* variable = m.def(load[3]);
    REQUIRE(variable != nullptr);
    return variable;
}

// A Load of an AccessChain into a variable whose struct is decorated `block`.
void check_buffer_load(const Module& m, const Inst& load, uint32_t block) {
    CHECK_EQ(load.opcode, spec::Load);
    const Inst* chain = m.def(load[3]);
    REQUIRE(chain != nullptr);
    CHECK_EQ(chain->opcode, spec::AccessChain);
    const Inst* variable = m.def((*chain)[3]);
    REQUIRE(variable != nullptr);
    CHECK_EQ(variable->opcode, spec::Variable);
    CHECK_EQ((*variable)[3], spec::Uniform);
    CHECK(m.decorated(m.pointee(*variable), block));
}

// The row's final store: its value made by the row's operation, or what the row's input, constant or output gives.
void check_row(const Listed& listed, const Program& program, const Module& m) {
    const Inst* store = m.final_store();
    REQUIRE(store != nullptr);
    const Inst* value = m.def((*store)[2]);
    const Inst* target = m.def((*store)[1]);
    REQUIRE(value != nullptr);
    REQUIRE(target != nullptr);
    const uint32_t target_id = (*store)[1];
    const bool flat = integer(listed.operand);
    switch (listed.op) {
    case Op::attribute:
    case Op::varying: {
        const Inst* variable = loaded(m, *value);
        CHECK_EQ((*variable)[3], spec::Input);
        CHECK_EQ(m.decoration((*variable)[2], spec::Location), 3u);
        CHECK_EQ(m.decorated((*variable)[2], spec::Flat), listed.op == Op::varying && flat);
        CHECK_EQ(m.decoration(target_id, spec::Location), 0u);
        break;
    }
    case Op::vertex_index:
    case Op::frag_coord: {
        const Inst* variable = loaded(m, *value);
        CHECK_EQ((*variable)[3], spec::Input);
        CHECK_EQ(m.decoration((*variable)[2], spec::BuiltIn),
                 listed.op == Op::vertex_index ? spec::VertexIndex : spec::FragCoord);
        break;
    }
    case Op::front_facing: {
        // 1 or 0 selected by the bool loaded from an input decorated FrontFacing.
        CHECK_EQ(value->opcode, spec::Select);
        const Inst* front = m.def((*value)[3]);
        REQUIRE(front != nullptr);
        const Inst* variable = loaded(m, *front);
        CHECK_EQ((*variable)[3], spec::Input);
        CHECK_EQ(m.decoration((*variable)[2], spec::BuiltIn), spec::FrontFacing);
        break;
    }
    case Op::constant:
        switch (listed.operand) {
        case Scalar::boolean: {
            CHECK_EQ(value->opcode, spec::Select);
            const Inst* flags = m.def((*value)[3]);
            REQUIRE(flags != nullptr);
            CHECK_EQ(flags->opcode, spec::ConstantComposite);
            const Inst* x = m.def((*flags)[3]);
            const Inst* y = m.def((*flags)[4]);
            REQUIRE(x != nullptr);
            REQUIRE(y != nullptr);
            CHECK_EQ(x->opcode, spec::ConstantTrue);
            CHECK_EQ(y->opcode, spec::ConstantFalse);
            break;
        }
        case Scalar::i32:
            CHECK_EQ(value->opcode, spec::Constant);
            CHECK_EQ((*value)[3], 0xFFFFFFF9u);
            break;
        default: {
            CHECK_EQ(value->opcode, spec::ConstantComposite);
            const uint32_t components = listed.operand == Scalar::u32 ? 3 : 4;
            CHECK_EQ(value->w.size(), size_t{3 + components});
            for (uint32_t k = 0; k < components; ++k) {
                const Inst* c = m.def((*value)[3 + k]);
                REQUIRE(c != nullptr);
                CHECK_EQ(c->opcode, spec::Constant);
            }
            break;
        }
        }
        break;
    case Op::storage_load: {
        uint32_t count = 0;
        for (const Instruction& in : program.instructions()) {
            count = in.op == Op::storage_load ? in.literals[1] : count;
        }
        if (count == 1) {
            check_buffer_load(m, *value, spec::BufferBlock);
            CHECK_EQ(m.body(spec::IAdd).size(), size_t{0});
        } else {
            CHECK_EQ(count, 4u);
            CHECK_EQ(value->opcode, spec::CompositeConstruct);
            REQUIRE_EQ(value->w.size(), size_t{7});
            for (uint32_t k = 0; k < 4; ++k) {
                const Inst* load = m.def((*value)[3 + k]);
                REQUIRE(load != nullptr);
                check_buffer_load(m, *load, spec::BufferBlock);
            }
            CHECK_EQ(m.body(spec::IAdd).size(), size_t{3});
        }
        break;
    }
    case Op::uniform_load: check_buffer_load(m, *value, spec::Block); break;
    case Op::sample:
    case Op::sample_bias:
    case Op::sample_grad:
    case Op::sample_level: {
        const bool implicit = listed.op == Op::sample || listed.op == Op::sample_bias;
        CHECK_EQ(value->opcode, implicit ? spec::ImageSampleImplicitLod : spec::ImageSampleExplicitLod);
        const Inst* sampled = m.def((*value)[3]);
        REQUIRE(sampled != nullptr);
        const Inst* image = loaded(m, *sampled);
        CHECK_EQ((*image)[3], spec::UniformConstant);
        switch (listed.op) {
        case Op::sample: CHECK_EQ(value->w.size(), size_t{5}); break;
        case Op::sample_bias:
            CHECK_EQ(value->w.size(), size_t{7});
            CHECK_EQ((*value)[5], spec::Bias);
            break;
        case Op::sample_grad:
            CHECK_EQ(value->w.size(), size_t{8});
            CHECK_EQ((*value)[5], spec::Grad);
            break;
        default:
            CHECK_EQ(value->w.size(), size_t{7});
            CHECK_EQ((*value)[5], spec::Lod);
            break;
        }
        break;
    }
    case Op::sample_compare: {
        // The reference, then Lod 0; the image a 2D depth array, beside the color texture's 2D image.
        CHECK_EQ(value->opcode, spec::ImageSampleDrefExplicitLod);
        REQUIRE_EQ(value->w.size(), size_t{8});
        CHECK_EQ((*value)[6], spec::Lod);
        const Inst* lod = m.def((*value)[7]);
        REQUIRE(lod != nullptr);
        CHECK_EQ(lod->opcode, spec::Constant);
        CHECK_EQ((*lod)[3], 0u);
        const Inst* sampled = m.def((*value)[3]);
        REQUIRE(sampled != nullptr);
        const Inst* variable = loaded(m, *sampled);
        CHECK_EQ(m.decoration((*variable)[2], spec::Binding), 1u);
        const Inst* sampled_type = m.def((*sampled)[1]);
        REQUIRE(sampled_type != nullptr);
        CHECK_EQ(sampled_type->opcode, spec::TypeSampledImage);
        const Inst* image = m.def((*sampled_type)[2]);
        REQUIRE(image != nullptr);
        REQUIRE_EQ(image->opcode, spec::TypeImage);
        CHECK_EQ((*image)[4], 1u); // Depth
        CHECK_EQ((*image)[5], 1u); // Arrayed
        CHECK_EQ(m.count(spec::TypeImage), size_t{2});
        break;
    }
    case Op::sample_array_level: {
        // Explicit Lod on a non-depth 2D array image, beside the color texture's 2D image.
        CHECK_EQ(value->opcode, spec::ImageSampleExplicitLod);
        REQUIRE_EQ(value->w.size(), size_t{7});
        CHECK_EQ((*value)[5], spec::Lod);
        const Inst* sampled = m.def((*value)[3]);
        REQUIRE(sampled != nullptr);
        const Inst* variable = loaded(m, *sampled);
        CHECK_EQ(m.decoration((*variable)[2], spec::Binding), 1u);
        const Inst* sampled_type = m.def((*sampled)[1]);
        REQUIRE(sampled_type != nullptr);
        CHECK_EQ(sampled_type->opcode, spec::TypeSampledImage);
        const Inst* image = m.def((*sampled_type)[2]);
        REQUIRE(image != nullptr);
        REQUIRE_EQ(image->opcode, spec::TypeImage);
        CHECK_EQ((*image)[4], 0u); // Not depth-compare
        CHECK_EQ((*image)[5], 1u); // Arrayed
        CHECK_EQ(m.count(spec::TypeImage), size_t{2});
        break;
    }
    case Op::ray_blocked: {
        // A select on a Phi merging the active ray path (committed intersection type != none) and the zero-mask /
        // zero-length skip path (false); the query initialized with Opaque and TerminateOnFirstHit from the scene
        // after the texture and the storage buffer, then proceeded once.
        CHECK_EQ(value->opcode, spec::Select);
        const Inst* phi = m.def((*value)[3]);
        REQUIRE(phi != nullptr);
        REQUIRE_EQ(phi->opcode, spec::Phi);
        const Inst* blocked = m.def((*phi)[3]);
        REQUIRE(blocked != nullptr);
        CHECK_EQ(blocked->opcode, spec::INotEqual);
        const Inst* kind = m.def((*blocked)[3]);
        REQUIRE(kind != nullptr);
        REQUIRE_EQ(kind->opcode, spec::RayQueryGetIntersectionType);
        const Inst* committed = m.def((*kind)[4]);
        REQUIRE(committed != nullptr);
        CHECK_EQ((*committed)[3], 1u);
        const Inst* query = m.def((*kind)[3]);
        REQUIRE(query != nullptr);
        CHECK_EQ(query->opcode, spec::Variable);
        CHECK_EQ((*query)[3], spec::Private);
        const std::vector<const Inst*> inits = m.body(spec::RayQueryInitialize);
        REQUIRE_EQ(inits.size(), size_t{1});
        const Inst& init = *inits[0];
        CHECK_EQ(init[1], (*kind)[3]);
        const Inst* flags = m.def(init[3]);
        REQUIRE(flags != nullptr);
        CHECK_EQ((*flags)[3], 5u);
        const Inst* scene_load = m.def(init[2]);
        REQUIRE(scene_load != nullptr);
        const Inst* scene = loaded(m, *scene_load);
        CHECK_EQ((*scene)[3], spec::UniformConstant);
        CHECK_EQ(m.decoration((*scene)[2], spec::DescriptorSet), 2u);
        CHECK_EQ(m.decoration((*scene)[2], spec::Binding), 2u);
        CHECK_EQ(m.body(spec::RayQueryProceed).size(), size_t{1});
        CHECK_EQ(m.count(spec::TypeAccelerationStructure), size_t{1});
        CHECK_EQ(m.body(spec::VectorShuffle).size(), size_t{2});
        CHECK_EQ(m.body(spec::CompositeExtract).size(), size_t{2});
        break;
    }
    case Op::ray_candidates:
    case Op::ray_candidate_barycentrics:
    case Op::ray_candidates_end: {
        // A select on a Phi merging the active ray path (committed intersection type != none after a proceed loop) and
        // the skip path (false), initialized with TerminateOnFirstHit alone; in its body the candidate's custom index,
        // triangle and barycentrics, and a confirm under a selection (plus the outer skip selection).
        CHECK_EQ(value->opcode, spec::Select);
        const Inst* phi = m.def((*value)[3]);
        REQUIRE(phi != nullptr);
        REQUIRE_EQ(phi->opcode, spec::Phi);
        const Inst* blocked = m.def((*phi)[3]);
        REQUIRE(blocked != nullptr);
        CHECK_EQ(blocked->opcode, spec::INotEqual);
        const Inst* kind = m.def((*blocked)[3]);
        REQUIRE(kind != nullptr);
        REQUIRE_EQ(kind->opcode, spec::RayQueryGetIntersectionType);
        const Inst* committed = m.def((*kind)[4]);
        REQUIRE(committed != nullptr);
        CHECK_EQ((*committed)[3], 1u);
        const std::vector<const Inst*> inits = m.body(spec::RayQueryInitialize);
        REQUIRE_EQ(inits.size(), size_t{1});
        const Inst* flags = m.def((*inits[0])[3]);
        REQUIRE(flags != nullptr);
        CHECK_EQ((*flags)[3], 4u);
        CHECK_EQ(m.count(spec::LoopMerge), size_t{1});
        CHECK_EQ(m.count(spec::SelectionMerge), size_t{2});
        CHECK_EQ(m.body(spec::RayQueryProceed).size(), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryConfirmIntersection).size(), size_t{1});
        for (const uint32_t op :
             {spec::RayQueryGetIntersectionInstanceCustomIndex, spec::RayQueryGetIntersectionPrimitiveIndex,
              spec::RayQueryGetIntersectionBarycentrics}) {
            const std::vector<const Inst*> reads = m.body(op);
            REQUIRE_EQ(reads.size(), size_t{1});
            const Inst* candidate = m.def((*reads[0])[4]);
            REQUIRE(candidate != nullptr);
            CHECK_EQ((*candidate)[3], 0u);
        }
        break;
    }
    case Op::ray_nearest_end: {
        // A Phi merging the active ray path (committed intersection's length where type != none, else -1) and the skip
        // path (-1), after a loop that proceeds a query initialized with no flags, so that every candidate nearer than
        // the one committed runs the body.
        REQUIRE_EQ(value->opcode, spec::Phi);
        const Inst* sel = m.def((*value)[3]);
        REQUIRE(sel != nullptr);
        CHECK_EQ(sel->opcode, spec::Select);
        const Inst* hit = m.def((*sel)[3]);
        REQUIRE(hit != nullptr);
        CHECK_EQ(hit->opcode, spec::INotEqual);
        const Inst* kind = m.def((*hit)[3]);
        REQUIRE(kind != nullptr);
        REQUIRE_EQ(kind->opcode, spec::RayQueryGetIntersectionType);
        const Inst* length = m.def((*sel)[4]);
        REQUIRE(length != nullptr);
        REQUIRE_EQ(length->opcode, spec::RayQueryGetIntersectionT);
        const Inst* committed = m.def((*length)[4]);
        REQUIRE(committed != nullptr);
        CHECK_EQ((*committed)[3], 1u);
        const Inst* none = m.def((*sel)[5]);
        REQUIRE(none != nullptr);
        CHECK_EQ((*none)[3], 0xBF800000u);
        const std::vector<const Inst*> inits = m.body(spec::RayQueryInitialize);
        REQUIRE_EQ(inits.size(), size_t{1});
        const Inst* flags = m.def((*inits[0])[3]);
        REQUIRE(flags != nullptr);
        CHECK_EQ((*flags)[3], 0u);
        CHECK_EQ(m.count(spec::LoopMerge), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryProceed).size(), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryConfirmIntersection).size(), size_t{1});
        break;
    }
    case Op::ray_nearest_hit_end: {
        CHECK_EQ(m.body(spec::RayQueryInitialize).size(), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryProceed).size(), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryGetIntersectionT).size(), size_t{1});
        CHECK_EQ(m.body(spec::RayQueryGetIntersectionInstanceCustomIndex).size(), size_t{2});
        break;
    }
    case Op::discard_if: {
        CHECK_EQ(m.count(spec::Kill), size_t{1});
        CHECK_EQ(m.count(spec::SelectionMerge), size_t{1});
        const std::vector<const Inst*> branches = m.body(spec::BranchConditional);
        REQUIRE_EQ(branches.size(), size_t{1});
        const Inst* condition = m.def((*branches[0])[1]);
        REQUIRE(condition != nullptr);
        CHECK_EQ(condition->opcode, spec::FOrdLessThan);
        break;
    }
    case Op::loop_begin:
    case Op::loop_carry:
    case Op::loop_next:
    case Op::loop_end: {
        // The store is of the carry's phi: 0 from the block before, the sum from the continue block, which the loop
        // merge names; the index's phi counts from 0 by 1, and the header tests it below 5.
        CHECK_EQ(m.count(spec::LoopMerge), size_t{1});
        CHECK_EQ(m.count(spec::Phi), size_t{2});
        const std::vector<const Inst*> merges = m.body(spec::LoopMerge);
        REQUIRE_EQ(merges.size(), size_t{1});
        const uint32_t next = (*merges[0])[2];
        CHECK_EQ(value->opcode, spec::Phi);
        CHECK_EQ((*value)[6], next);
        const Inst* initial = m.def((*value)[3]);
        const Inst* sum = m.def((*value)[5]);
        REQUIRE(initial != nullptr);
        REQUIRE(sum != nullptr);
        CHECK_EQ(initial->opcode, spec::Constant);
        CHECK_EQ((*initial)[3], 0u);
        CHECK_EQ(sum->opcode, spec::IAdd);
        CHECK_EQ((*sum)[3], (*value)[2]);
        const Inst* index = m.def((*sum)[4]);
        REQUIRE(index != nullptr);
        CHECK_EQ(index->opcode, spec::Phi);
        CHECK_EQ((*index)[6], next);
        const Inst* step = m.def((*index)[5]);
        REQUIRE(step != nullptr);
        CHECK_EQ(step->opcode, spec::IAdd);
        CHECK_EQ((*step)[3], (*index)[2]);
        const std::vector<const Inst*> tests = m.body(spec::ULessThan);
        REQUIRE_EQ(tests.size(), size_t{1});
        CHECK_EQ((*tests[0])[3], (*index)[2]);
        const Inst* count = m.def((*tests[0])[4]);
        REQUIRE(count != nullptr);
        CHECK_EQ((*count)[3], 5u);
        break;
    }
    case Op::if_begin:
    case Op::if_end:
    case Op::if_merge: {
        CHECK_EQ(m.count(spec::SelectionMerge), size_t{1});
        CHECK_EQ(m.count(spec::BranchConditional), size_t{1});
        CHECK_EQ(m.count(spec::Phi), size_t{1});
        CHECK_EQ(value->opcode, spec::Phi);
        const Inst* initial = m.def((*value)[3]);
        const Inst* added = m.def((*value)[5]);
        REQUIRE(initial != nullptr);
        REQUIRE(added != nullptr);
        CHECK_EQ(initial->opcode, spec::Constant);
        CHECK_EQ(added->opcode, spec::IAdd);
        break;
    }
    case Op::color_out:
        CHECK_EQ((*target)[3], spec::Output);
        CHECK_EQ(m.decoration(target_id, spec::Location), 3u);
        CHECK_EQ(value->opcode, spec::ConstantComposite);
        break;
    case Op::depth_out:
        CHECK_EQ((*target)[3], spec::Output);
        CHECK_EQ(m.decoration(target_id, spec::BuiltIn), spec::FragDepth);
        CHECK(m.has_mode(spec::DepthReplacing));
        break;
    case Op::coverage_out: {
        // The operand's bits as a signed word, stored at word 0 of the sample mask: an array of one signed word.
        CHECK_EQ(value->opcode, spec::Bitcast);
        REQUIRE_EQ(target->opcode, spec::AccessChain);
        REQUIRE_EQ(target->w.size(), size_t{5});
        const Inst* variable = m.def((*target)[3]);
        REQUIRE(variable != nullptr);
        CHECK_EQ(variable->opcode, spec::Variable);
        CHECK_EQ((*variable)[3], spec::Output);
        CHECK_EQ(m.decoration((*variable)[2], spec::BuiltIn), spec::SampleMask);
        const Inst* at = m.def((*target)[4]);
        REQUIRE(at != nullptr);
        CHECK_EQ(at->opcode, spec::Constant);
        CHECK_EQ((*at)[3], 0u);
        const Inst* array = m.def(m.pointee(*variable));
        REQUIRE(array != nullptr);
        CHECK_EQ(array->opcode, spec::TypeArray);
        const Inst* word = m.def((*array)[2]);
        const Inst* length = m.def((*array)[3]);
        REQUIRE(word != nullptr);
        REQUIRE(length != nullptr);
        CHECK_EQ(word->opcode, spec::TypeInt);
        CHECK_EQ((*word)[3], 1u);
        CHECK_EQ((*value)[1], (*array)[2]);
        CHECK_EQ(length->opcode, spec::Constant);
        CHECK_EQ((*length)[3], 1u);
        break;
    }
    case Op::position_out:
    case Op::point_size_out:
        CHECK_EQ((*target)[3], spec::Output);
        CHECK_EQ(m.decoration(target_id, spec::BuiltIn),
                 listed.op == Op::position_out ? spec::Position : spec::PointSize);
        break;
    case Op::varying_out:
        CHECK_EQ((*target)[3], spec::Output);
        CHECK_EQ(m.decoration(target_id, spec::Location), 15u);
        CHECK_EQ(m.decorated(target_id, spec::Flat), flat);
        break;
    default: {
        const Inst* made = value;
        if (listed.result == Scalar::boolean) {
            CHECK_EQ(made->opcode, spec::Select);
            made = m.def((*made)[3]);
            REQUIRE(made != nullptr);
        }
        const Number n = expected(listed.op, listed.operand, listed.result);
        CHECK(n.opcode != 0);
        CHECK_EQ(made->opcode, n.opcode);
        if (n.opcode == spec::ExtInst) {
            CHECK_EQ((*made)[3], 1u); // the GLSL.std.450 import
            CHECK_EQ((*made)[4], n.ext);
        }
        break;
    }
    }
}

// ---- Resources ------------------------------------------------------------------------------------------------------

// Each resource's set and binding: textures, storage buffers and ray scenes in set 0 (vertex) or 2 (fragment), at
// bindings 0 to T - 1, T to T + S - 1 and on from T + S; uniform buffers in set 1 or 3 at their slots. The structs
// and arrays' decorations.
void check_resources(const Program& program, const Spirv& spirv, const Module& m) {
    const bool vertex = program.stage() == Stage::vertex;
    const uint32_t resource_set = vertex ? 0 : 2, uniform_set = vertex ? 1 : 3;
    CHECK_EQ(spirv.bindings.samplers, program.textures());
    CHECK_EQ(spirv.bindings.storage_textures, 0u);
    CHECK_EQ(spirv.bindings.storage_buffers, program.storage_buffers());
    CHECK_EQ(spirv.bindings.uniform_buffers, static_cast<uint32_t>(program.uniform_rows().size()));

    // Textures, then the ray scenes after the storage buffers.
    std::vector<const Inst*> textures, scenes;
    for (const Inst* v : m.variables(spec::UniformConstant)) {
        const Inst* type = m.def(m.pointee(*v));
        REQUIRE(type != nullptr);
        (type->opcode == spec::TypeAccelerationStructure ? scenes : textures).push_back(v);
    }
    REQUIRE_EQ(textures.size(), size_t{program.textures()});
    REQUIRE_EQ(scenes.size(), size_t{program.ray_scenes()});
    for (uint32_t k = 0; k < scenes.size(); ++k) {
        const uint32_t id = (*scenes[k])[2];
        CHECK_EQ(m.decoration(id, spec::DescriptorSet), resource_set);
        CHECK_EQ(m.decoration(id, spec::Binding), program.textures() + program.storage_buffers() + k);
    }
    for (uint32_t k = 0; k < textures.size(); ++k) {
        const uint32_t id = (*textures[k])[2];
        CHECK_EQ(m.decoration(id, spec::DescriptorSet), resource_set);
        CHECK_EQ(m.decoration(id, spec::Binding), k);
    }
    std::vector<const Inst*> storage, uniform;
    for (const Inst* v : m.variables(spec::Uniform)) {
        const uint32_t block = m.pointee(*v);
        if (m.decorated(block, spec::BufferBlock)) {
            storage.push_back(v);
        } else {
            CHECK(m.decorated(block, spec::Block));
            uniform.push_back(v);
        }
    }
    REQUIRE_EQ(storage.size(), size_t{program.storage_buffers()});
    for (uint32_t k = 0; k < storage.size(); ++k) {
        const uint32_t id = (*storage[k])[2];
        CHECK_EQ(m.decoration(id, spec::DescriptorSet), resource_set);
        CHECK_EQ(m.decoration(id, spec::Binding), program.textures() + k);
        CHECK(m.decorated(id, spec::NonWritable));
        const uint32_t block = m.pointee(*storage[k]);
        CHECK_EQ(m.member_decoration(block, spec::Offset), 0u);
        CHECK(m.member_decoration(block, spec::NonWritable) != absent);
        const Inst* s = m.def(block);
        REQUIRE(s != nullptr);
        CHECK_EQ(s->opcode, spec::TypeStruct);
        const Inst* words = m.def((*s)[2]);
        REQUIRE(words != nullptr);
        CHECK_EQ(words->opcode, spec::TypeRuntimeArray);
        CHECK_EQ(m.decoration((*words)[1], spec::ArrayStride), 4u);
        const Inst* u = m.def((*words)[2]);
        REQUIRE(u != nullptr);
        CHECK_EQ(u->opcode, spec::TypeInt);
        CHECK_EQ((*u)[2], 32u);
        CHECK_EQ((*u)[3], 0u);
    }
    const std::span<const uint32_t> rows = program.uniform_rows();
    REQUIRE_EQ(uniform.size(), rows.size());
    std::set<uint32_t> structs, row_counts;
    for (uint32_t k = 0; k < uniform.size(); ++k) {
        const uint32_t id = (*uniform[k])[2];
        CHECK_EQ(m.decoration(id, spec::DescriptorSet), uniform_set);
        CHECK_EQ(m.decoration(id, spec::Binding), k);
        CHECK(!m.decorated(id, spec::NonWritable));
        const uint32_t block = m.pointee(*uniform[k]);
        structs.insert(block);
        row_counts.insert(rows[k]);
        CHECK_EQ(m.member_decoration(block, spec::Offset), 0u);
        const Inst* s = m.def(block);
        REQUIRE(s != nullptr);
        const Inst* array = m.def((*s)[2]);
        REQUIRE(array != nullptr);
        CHECK_EQ(array->opcode, spec::TypeArray);
        CHECK_EQ(m.decoration((*array)[1], spec::ArrayStride), 16u);
        const Inst* row = m.def((*array)[2]);
        const Inst* length = m.def((*array)[3]);
        REQUIRE(row != nullptr);
        REQUIRE(length != nullptr);
        CHECK_EQ(row->opcode, spec::TypeVector);
        CHECK_EQ((*row)[3], 4u);
        CHECK_EQ(length->opcode, spec::Constant);
        CHECK_EQ((*length)[3], rows[k]);
    }
    CHECK_EQ(structs.size(), row_counts.size());
}

// The entry point, its interface and its modes.
void check_entry(const Program& program, const Module& m) {
    const Inst* entry = m.entry_point();
    REQUIRE(entry != nullptr);
    const bool fragment = program.stage() == Stage::fragment;
    CHECK_EQ((*entry)[1], fragment ? spec::Fragment : spec::Vertex);
    CHECK_EQ((*entry)[2], 2u);
    std::set<uint32_t> interface(entry->w.begin() + 5, entry->w.end());
    std::set<uint32_t> io;
    for (const uint32_t storage : {spec::Input, spec::Output}) {
        for (const Inst* v : m.variables(storage)) {
            io.insert((*v)[2]);
        }
    }
    CHECK(interface == io);
    bool depth = false;
    for (const Instruction& in : program.instructions()) {
        depth = depth || in.op == Op::depth_out;
    }
    CHECK_EQ(m.has_mode(spec::OriginUpperLeft), fragment);
    CHECK_EQ(m.has_mode(spec::EarlyFragmentTests), program.early_fragment_tests());
    CHECK_EQ(m.has_mode(spec::DepthReplacing), depth);
    // Shader, and with a ray scene RayQueryKHR and its extension.
    CHECK_EQ(m.count(spec::Capability), size_t{program.ray_scenes() > 0 ? 2u : 1u});
    bool ray_capability = false;
    for (const Inst& in : m.insts) {
        ray_capability = ray_capability || (in.opcode == spec::Capability && in[1] == spec::RayQueryCapability);
    }
    CHECK_EQ(ray_capability, program.ray_scenes() > 0);
    CHECK_EQ(m.count(spec::Extension), size_t{program.ray_scenes() > 0 ? 1u : 0u});
    CHECK_EQ(m.count(spec::Return), size_t{1});
}

// ---- The smallest module --------------------------------------------------------------------------------------------

constexpr uint32_t smallest_words[] = {
    0x07230203, 0x00010000, 0x00000000, 0x0000000A, 0x00000000,             // header
    0x00020011, 0x00000001,                                                 // Capability Shader
    0x0006000B, 0x00000001, 0x4C534C47, 0x6474732E, 0x3035342E, 0x00000000, // ExtInstImport
    0x0003000E, 0x00000000, 0x00000001,                                     // MemoryModel
    0x0006000F, 0x00000004, 0x00000002, 0x6E69616D, 0x00000000, 0x00000007, // EntryPoint
    0x00030010, 0x00000002, 0x00000007,                                     // ExecutionMode
    0x00040047, 0x00000007, 0x0000001E, 0x00000000,                         // Decorate Location 0
    0x00020013, 0x00000003,                                                 // TypeVoid
    0x00030021, 0x00000004, 0x00000003,                                     // TypeFunction
    0x00040015, 0x00000005, 0x00000020, 0x00000000,                         // TypeInt 32 0
    0x00040020, 0x00000006, 0x00000003, 0x00000005,                         // TypePointer Output
    0x0004003B, 0x00000006, 0x00000007, 0x00000003,                         // Variable Output
    0x0004002B, 0x00000005, 0x00000009, 0x00000007,                         // Constant 7
    0x00050036, 0x00000003, 0x00000002, 0x00000000, 0x00000004,             // Function
    0x000200F8, 0x00000008,                                                 // Label
    0x0003003E, 0x00000007, 0x00000009,                                     // Store
    0x000100FD,                                                             // Return
    0x00010038,                                                             // FunctionEnd
};
constexpr size_t smallest_count = sizeof(smallest_words) / sizeof(smallest_words[0]);
static_assert(smallest_count == 62);

TEST_CASE("the smallest module, word for word") {
    Program program;
    REQUIRE_EQ(make(Stage::fragment, smallest, &program, nullptr), SL_OK);
    Spirv spirv{};
    REQUIRE_EQ(write_spirv(program, &spirv), SL_OK);
    REQUIRE_EQ(spirv.words.size(), smallest_count);
    for (size_t k = 0; k < smallest_count; ++k) {
        CHECK_EQ(spirv.words[k], smallest_words[k]);
    }
    CHECK_EQ(spirv.bindings.samplers, 0u);
    CHECK_EQ(spirv.bindings.storage_buffers, 0u);
    CHECK_EQ(spirv.bindings.uniform_buffers, 0u);
}

// ---- spirv-val ------------------------------------------------------------------------------------------------------

TEST_CASE("spirv-val accepts every program's module, and rejects one broken by hand") {
    static_assert(sizeof(SL_TEST_SPIRV_VAL) > 1, "spirv-val must be found or built");
    const TempDir tmp("material_ir_spirv");
    std::string output;
    REQUIRE_EQ(spirv_val(tmp, "smallest", smallest_words, smallest_count, &output), 0);

    // The smallest module without its OpDecorate Location, words 25 to 28.
    std::vector<uint32_t> broken(smallest_words, smallest_words + 25);
    broken.insert(broken.end(), smallest_words + 29, smallest_words + smallest_count);
    REQUIRE_EQ(broken.size(), size_t{58});
    CHECK(spirv_val(tmp, "broken", broken.data(), broken.size(), &output) != 0);
    CHECK(output.find("Location") != std::string::npos);
    std::printf("  spirv-val on the broken module: %s", output.c_str());

    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program p;
        Spirv spirv{};
        write_listed(n, &p, &spirv);
        const int status = spirv_val(tmp, "p" + std::to_string(n), spirv.words.data(), spirv.words.size(), &output);
        CHECK_EQ(status, 0);
        if (status != 0) {
            std::printf("%s", output.c_str());
        }
        print_program(listed, before);
    }
}

// ---- The words ------------------------------------------------------------------------------------------------------

TEST_CASE("each program written twice gives the same words, and every module reads whole") {
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program p;
        Spirv first{}, second{};
        write_listed(n, &p, &first);
        REQUIRE_EQ(write_spirv(p, &second), SL_OK);
        CHECK_EQ(first.words.size(), second.words.size());
        bool same = first.words.size() == second.words.size();
        for (size_t k = 0; same && k < first.words.size(); ++k) {
            same = first.words[k] == second.words[k];
        }
        CHECK(same);
        const Module m(first.words);
        CHECK_EQ(m.bound, first.words[3]);
        check_entry(p, m);
        print_program(listed, before);
    }
}

TEST_CASE("each row writes its operation's opcode or GLSL.std.450 number, and the rows cover every operation") {
    std::set<uint32_t> covered;
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        if (std::string(listed.kind) != "row") {
            continue;
        }
        covered.insert(static_cast<uint32_t>(listed.op));
        const int before = ::sonar::test::case_failures();
        Program p;
        Spirv spirv{};
        write_listed(n, &p, &spirv);
        const Module m(spirv.words);
        check_row(listed, p, m);
        print_program(listed, before);
    }
    CHECK_EQ(covered.size(), size_t{op_count});
}

// ---- NoContraction --------------------------------------------------------------------------------------------------

uint32_t contractible_opcode(const Program& program, const Instruction& in) {
    const bool f = in.operand_count > 0 && program.instructions()[in.operands[0]].type.scalar == Scalar::f32;
    switch (in.op) {
    case Op::add: return f ? spec::FAdd : 0;
    case Op::sub: return f ? spec::FSub : 0;
    case Op::mul: return f ? spec::FMul : 0;
    case Op::div: return f ? spec::FDiv : 0;
    case Op::vector_times_scalar: return spec::VectorTimesScalar;
    case Op::dot: return spec::Dot;
    case Op::vector_times_matrix: return spec::VectorTimesMatrix;
    default: return 0;
    }
}

TEST_CASE("NoContraction once on each exact instruction's id, and on no other") {
    uint32_t exact_seen = 0;
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program p;
        Spirv spirv{};
        write_listed(n, &p, &spirv);
        const Module m(spirv.words);
        // The program's F add, sub, mul and div, vector_times_scalar, dot and vector_times_matrix, and the module's
        // instructions of those opcodes, in order: one each.
        std::vector<const Instruction*> ir;
        for (const Instruction& in : p.instructions()) {
            if (contractible_opcode(p, in) != 0) {
                ir.push_back(&in);
            }
        }
        std::vector<const Inst*> made;
        for (size_t k = m.body_begin; k < m.body_end; ++k) {
            switch (m.insts[k].opcode) {
            case spec::FAdd:
            case spec::FSub:
            case spec::FMul:
            case spec::FDiv:
            case spec::VectorTimesScalar:
            case spec::Dot:
            case spec::VectorTimesMatrix: made.push_back(&m.insts[k]); break;
            default: break;
            }
        }
        REQUIRE_EQ(made.size(), ir.size());
        size_t exact = 0;
        for (size_t k = 0; k < ir.size(); ++k) {
            CHECK_EQ(made[k]->opcode, contractible_opcode(p, *ir[k]));
            CHECK_EQ(m.decorated((*made[k])[2], spec::NoContraction), ir[k]->exact);
            exact += ir[k]->exact ? 1 : 0;
        }
        size_t decorations = 0;
        for (const Inst& in : m.insts) {
            decorations += in.opcode == spec::Decorate && in[2] == spec::NoContraction ? 1 : 0;
        }
        CHECK_EQ(decorations, exact);
        exact_seen += static_cast<uint32_t>(exact);
        print_program(listed, before);
    }
    CHECK_EQ(exact_seen, 19u); // exact_seven's seven, exact_marked's two and the marked fusing programs' ten
}

// ---- Resources ------------------------------------------------------------------------------------------------------

TEST_CASE("each resource's set and binding, and Bindings, in every program") {
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program p;
        Spirv spirv{};
        write_listed(n, &p, &spirv);
        const Module m(spirv.words);
        check_resources(p, spirv, m);
        print_program(listed, before);
    }
}

// Listed program by name.
uint32_t find(const char* name) {
    for (uint32_t n = 0; n < program_count(); ++n) {
        if (std::string(program(n).name) == name) {
            return n;
        }
    }
    REQUIRE(false);
    return 0;
}

TEST_CASE("the resources at their limits and the binding scenes, by number") {
    for (const char* name : {"limits_vertex", "limits_fragment"}) {
        Program p;
        Spirv spirv{};
        write_listed(find(name), &p, &spirv);
        const Module m(spirv.words);
        CHECK_EQ(spirv.bindings.samplers, 16u);
        CHECK_EQ(spirv.bindings.storage_textures, 0u);
        CHECK_EQ(spirv.bindings.storage_buffers, 8u);
        CHECK_EQ(spirv.bindings.uniform_buffers, 4u);
        const bool vertex = p.stage() == Stage::vertex;
        const std::vector<const Inst*> textures = m.variables(spec::UniformConstant);
        REQUIRE_EQ(textures.size(), size_t{16});
        CHECK_EQ(m.decoration((*textures[15])[2], spec::Binding), 15u);
        CHECK_EQ(m.decoration((*textures[15])[2], spec::DescriptorSet), vertex ? 0u : 2u);
        std::vector<uint32_t> bindings, sets;
        for (const Inst* v : m.variables(spec::Uniform)) {
            bindings.push_back(m.decoration((*v)[2], spec::Binding));
            sets.push_back(m.decoration((*v)[2], spec::DescriptorSet));
        }
        const uint32_t r = vertex ? 0 : 2, u = vertex ? 1 : 3;
        CHECK(bindings == (std::vector<uint32_t>{16, 17, 18, 19, 20, 21, 22, 23, 0, 1, 2, 3}));
        CHECK(sets == (std::vector<uint32_t>{r, r, r, r, r, r, r, r, u, u, u, u}));
        // One struct for the four uniform buffers of 256 rows.
        std::set<uint32_t> structs;
        for (const Inst* v : m.variables(spec::Uniform)) {
            if (m.decorated(m.pointee(*v), spec::Block)) {
                structs.insert(m.pointee(*v));
            }
        }
        CHECK_EQ(structs.size(), size_t{1});
    }
    {
        Program p;
        Spirv spirv{};
        write_listed(find("bindings_storage"), &p, &spirv);
        const Module m(spirv.words);
        const std::vector<const Inst*> textures = m.variables(spec::UniformConstant);
        REQUIRE_EQ(textures.size(), size_t{1});
        CHECK_EQ(m.decoration((*textures[0])[2], spec::Binding), 0u);
        CHECK_EQ(m.decoration((*textures[0])[2], spec::DescriptorSet), 2u);
        std::vector<uint32_t> bindings;
        for (const Inst* v : m.variables(spec::Uniform)) {
            bindings.push_back(m.decoration((*v)[2], spec::Binding));
            CHECK_EQ(m.decoration((*v)[2], spec::DescriptorSet), 2u);
        }
        CHECK(bindings == (std::vector<uint32_t>{1, 2}));
        CHECK_EQ(spirv.bindings.samplers, 1u);
        CHECK_EQ(spirv.bindings.storage_buffers, 2u);
    }
    for (const char* name : {"bindings_uniform_vertex", "bindings_uniform_fragment"}) {
        Program p;
        Spirv spirv{};
        write_listed(find(name), &p, &spirv);
        const Module m(spirv.words);
        const uint32_t set = p.stage() == Stage::vertex ? 1 : 3;
        std::vector<uint32_t> bindings;
        std::set<uint32_t> structs;
        for (const Inst* v : m.variables(spec::Uniform)) {
            bindings.push_back(m.decoration((*v)[2], spec::Binding));
            CHECK_EQ(m.decoration((*v)[2], spec::DescriptorSet), set);
            structs.insert(m.pointee(*v));
        }
        CHECK(bindings == (std::vector<uint32_t>{0, 1}));
        CHECK_EQ(structs.size(), size_t{2}); // 1 row and 2 rows
        CHECK_EQ(spirv.bindings.uniform_buffers, 2u);
    }
}

// ---- Arguments and memory -------------------------------------------------------------------------------------------

TEST_CASE("write_spirv refuses a null out and a program finish did not make") {
    Program finished;
    REQUIRE_EQ(make(Stage::fragment, smallest, &finished, nullptr), SL_OK);
    CHECK_EQ(write_spirv(finished, nullptr), SL_ERROR_INVALID_ARGUMENT);
    Spirv out{};
    const Program empty;
    CHECK_EQ(write_spirv(empty, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out.words.size(), size_t{0});
    Program moved = std::move(finished);
    CHECK_EQ(write_spirv(finished, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out.words.size(), size_t{0});
    CHECK_EQ(write_spirv(moved, &out), SL_OK);
    CHECK_EQ(out.words.size(), smallest_count);
    // An error leaves out as it was.
    CHECK_EQ(write_spirv(empty, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out.words.size(), smallest_count);
}

TEST_CASE("write_spirv under every failing allocation: out of memory, out unchanged, nothing leaked") {
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program p;
        REQUIRE_EQ(make(listed, &p, nullptr), SL_OK);
        bool written = false;
        for (uint32_t k = 0; k < 100000 && !written; ++k) {
            const LeakCheck leaks;
            const FailFrom fail(k);
            Spirv out{};
            const sl_result result = write_spirv(p, &out);
            if (FailFrom::failed) {
                CHECK_EQ(result, SL_ERROR_OUT_OF_MEMORY);
                CHECK_EQ(out.words.size(), size_t{0});
            } else {
                CHECK_EQ(result, SL_OK);
                written = true;
            }
            if (::sonar::test::case_failures() != before) {
                break;
            }
        }
        CHECK(written);
        print_program(listed, before);
    }
}

} // namespace
} // namespace sonar::material_ir::test

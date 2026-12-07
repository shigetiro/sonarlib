// SPDX-License-Identifier: GPL-3.0-or-later
// material_ir_validate: every validation error from a program that breaks only its rule, with its instruction and
// operand; the first of two errors in the order; the edges accepted; every test program finishing; describe; and out of
// memory at every allocation, leaking nothing.
#include "programs.hpp"

#include <cstdio>
#include <utility>

namespace sonar::material_ir::test {
namespace {

constexpr uint32_t one_f = 0x3F800000;

sl_result result_for(Code code) {
    return code == Code::out_of_memory ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_INVALID_ARGUMENT;
}

// Finishes the program `build` makes and checks its first error: the code, the instruction and the operand.
template <class Build>
void expect(const char* name, Stage stage, const Build& build, Code code, uint32_t instruction, uint32_t operand) {
    const int before = ::sonar::test::case_failures();
    Builder b(stage);
    build(b);
    Program program;
    Error error{Code::early_tests_with_depth, 0xDEAD, 0xEE};
    CHECK_EQ(std::move(b).finish(&program, &error), result_for(code));
    CHECK_EQ(describe(error.code), describe(code));
    CHECK_EQ(error.instruction, instruction);
    CHECK_EQ(uint32_t{error.operand}, operand);
    CHECK(!program.finished());
    if (::sonar::test::case_failures() != before) {
        std::printf("    in: %s\n", name);
    }
}

// Finishes the program `build` makes, which must be valid.
template <class Build>
void accept(const char* name, Stage stage, const Build& build) {
    const int before = ::sonar::test::case_failures();
    Builder b(stage);
    build(b);
    Program program;
    Error error{};
    CHECK_EQ(std::move(b).finish(&program, &error), SL_OK);
    CHECK(program.finished());
    if (::sonar::test::case_failures() != before) {
        std::printf("    in: %s (%s at %u, operand %u)\n", name, describe(error.code), error.instruction,
                    unsigned{error.operand});
    }
}

Value u32(Builder& b, uint32_t value) { return emit(b, Op::constant, U1, {}, {value}); }
Value f32(Builder& b, uint32_t bits) { return emit(b, Op::constant, F1, {}, {bits}); }

// 0: constant F4 (0, 0, 0, 1), 1: position_out (0).
void position(Builder& b) { emit(b, Op::position_out, no_type, {emit(b, Op::constant, F4, {}, {0, 0, 0, one_f})}); }

constexpr uint32_t smooth = static_cast<uint32_t>(Interpolation::smooth);
constexpr uint32_t flat = static_cast<uint32_t>(Interpolation::flat);
constexpr Stage vertex = Stage::vertex, fragment = Stage::fragment;

// ---- Each code ------------------------------------------------------------------------------------------------------

TEST_CASE("out_of_memory: the first instruction an emit could not store") {
    const LeakCheck leaks;
    {
        const FailFrom fail(0);
        expect("smallest, no allocation", fragment, smallest, Code::out_of_memory, 0, no_operand);
        CHECK(FailFrom::failed);
    }
    // The error names the instruction whose store failed, wherever that falls: 66 instructions grow the list 6 times.
    for (uint32_t n = 1; n < 6; ++n) {
        const FailFrom fail(n);
        Builder b(fragment);
        for (uint32_t k = 0; k < 64; ++k) {
            u32(b, k);
        }
        smallest(b);
        Program program;
        Error error{};
        CHECK_EQ(std::move(b).finish(&program, &error), SL_ERROR_OUT_OF_MEMORY);
        CHECK_EQ(describe(error.code), "out_of_memory");
        CHECK(error.instruction > 0);
        CHECK(error.instruction < 66);
        CHECK_EQ(error.operand, no_operand);
        CHECK(FailFrom::failed);
    }
}

TEST_CASE("too_many_instructions: 65,537, and 65,536 accepted") {
    expect(
        "65,537", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k < max_instructions - 1; ++k) {
                u32(b, k);
            }
            emit(b, Op::color_out, no_type, {Value{0}}, {0});
            u32(b, 0);
        },
        Code::too_many_instructions, max_instructions, no_operand);
    accept("65,536", fragment, [](Builder& b) {
        for (uint32_t k = 0; k < max_instructions - 1; ++k) {
            u32(b, k);
        }
        emit(b, Op::color_out, no_type, {Value{0}}, {0});
    });
}

TEST_CASE("unknown_op: an Op past the last") {
    expect(
        "op 60", fragment,
        [](Builder& b) {
            smallest(b);
            b.emit(static_cast<Op>(op_count), U1);
        },
        Code::unknown_op, 2, no_operand);
    expect(
        "op 255", fragment,
        [](Builder& b) {
            smallest(b);
            b.emit(static_cast<Op>(255), U1);
        },
        Code::unknown_op, 2, no_operand);
}

TEST_CASE("operand_out_of_range: an operand that is not an earlier instruction") {
    expect(
        "a later one", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{0}, Value{7}});
        },
        Code::operand_out_of_range, 2, 1);
    expect(
        "itself", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{2}, Value{0}});
        },
        Code::operand_out_of_range, 2, 0);
}

TEST_CASE("operand_not_value: an output's or a discard_if's result") {
    expect(
        "an output", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{0}, Value{1}});
        },
        Code::operand_not_value, 2, 1);
    expect(
        "a discard_if", fragment,
        [](Builder& b) {
            const Value t = emit(b, Op::constant, B1, {}, {1});
            const Value discard = emit(b, Op::discard_if, no_type, {t});
            emit(b, Op::color_out, no_type, {discard}, {0});
        },
        Code::operand_not_value, 2, 0);
}

TEST_CASE("wrong_operand_count and wrong_literal_count") {
    expect(
        "add of one", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{0}});
        },
        Code::wrong_operand_count, 2, no_operand);
    expect(
        "construct of five", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::construct, U4, {Value{0}, Value{0}, Value{0}, Value{0}, Value{0}});
        },
        Code::wrong_operand_count, 2, no_operand);
    expect(
        "a matrix of three columns from two", fragment,
        [](Builder& b) {
            smallest(b);
            const Value c = emit(b, Op::constant, F2, {}, {0, 0});
            emit(b, Op::construct, mat(3, 2), {c, c});
        },
        Code::wrong_operand_count, 3, no_operand);
    expect(
        "color_out with no target", fragment,
        [](Builder& b) {
            const Value seven = u32(b, 7);
            emit(b, Op::color_out, no_type, {seven});
        },
        Code::wrong_literal_count, 1, no_operand);
    expect(
        "a U constant of two literals", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::constant, U1, {}, {1, 2});
        },
        Code::wrong_literal_count, 2, no_operand);
    expect(
        "a shuffle of five components", fragment,
        [](Builder& b) {
            smallest(b);
            const Value v = emit(b, Op::constant, U2, {}, {1, 2});
            emit(b, Op::shuffle, U4, {v}, {0, 1, 0, 1, 0});
        },
        Code::wrong_literal_count, 3, no_operand);
}

TEST_CASE("bad_type: a malformed type, or none where a value is made") {
    const Type malformed[] = {
        vec(Scalar::u32, 0),  vec(Scalar::u32, 5),
        {Scalar::u32, 2, 2},  {Scalar::boolean, 2, 2},
        {Scalar::f32, 1, 2},  {Scalar::f32, 2, 5},
        {Scalar::f32, 2, 0},  {static_cast<Scalar>(5), 1, 1},
        {Scalar::none, 1, 1}, no_type,
    };
    for (const Type t : malformed) {
        expect(
            "malformed", fragment,
            [t](Builder& b) {
                smallest(b);
                emit(b, Op::constant, t, {}, {0});
            },
            Code::bad_type, 2, no_operand);
    }
    expect(
        "add of none", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, no_type, {Value{0}, Value{0}});
        },
        Code::bad_type, 2, no_operand);
}

TEST_CASE("operand_type and result_type") {
    expect(
        "add of U and I", fragment,
        [](Builder& b) {
            smallest(b);
            const Value i = emit(b, Op::constant, I1, {}, {1});
            emit(b, Op::add, U1, {Value{0}, i});
        },
        Code::operand_type, 3, 1);
    expect(
        "add of B", fragment,
        [](Builder& b) {
            smallest(b);
            const Value t = emit(b, Op::constant, B1, {}, {1});
            emit(b, Op::add, B1, {t, t});
        },
        Code::operand_type, 3, 0);
    expect(
        "sample of F×3", fragment,
        [](Builder& b) {
            b.declare_texture();
            smallest(b);
            const Value uv = emit(b, Op::constant, F3, {}, {0, 0, 0});
            emit(b, Op::sample, F4, {uv}, {0});
        },
        Code::operand_type, 3, 0);
    expect(
        "extract of a scalar", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::extract, U1, {Value{0}}, {0});
        },
        Code::operand_type, 2, 0);
    expect(
        "add of U to F", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, F1, {Value{0}, Value{0}});
        },
        Code::result_type, 2, no_operand);
    expect(
        "eq to U", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::eq, U1, {Value{0}, Value{0}});
        },
        Code::result_type, 2, no_operand);
    expect(
        "convert of I to U", fragment,
        [](Builder& b) {
            smallest(b);
            const Value i = emit(b, Op::constant, I1, {}, {1});
            emit(b, Op::convert, U1, {i});
        },
        Code::result_type, 3, no_operand);
    expect(
        "a matrix constant", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::constant, M22, {}, {0, 0});
        },
        Code::result_type, 2, no_operand);
    expect(
        "coverage_out of an F", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::coverage_out, no_type, {f32(b, 0)});
        },
        Code::operand_type, 3, 0);
    expect(
        "front_facing as a U", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::front_facing, U1, {});
        },
        Code::result_type, 2, no_operand);
    expect(
        "an output with a type", fragment,
        [](Builder& b) {
            const Value seven = u32(b, 7);
            emit(b, Op::color_out, U1, {seven}, {0});
        },
        Code::result_type, 1, no_operand);
}

TEST_CASE("literal_out_of_range: each literal's range, and uniform rows") {
    expect(
        "target 4", fragment, [](Builder& b) { emit(b, Op::color_out, no_type, {u32(b, 7)}, {4}); },
        Code::literal_out_of_range, 1, 0);
    expect(
        "attribute location 16", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::attribute, F1, {}, {16});
        },
        Code::literal_out_of_range, 2, 0);
    expect(
        "varying location 16", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::varying, F1, {}, {16, smooth});
        },
        Code::literal_out_of_range, 2, 0);
    expect(
        "varying interpolation 2", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::varying, F1, {}, {0, 2});
        },
        Code::literal_out_of_range, 2, 1);
    expect(
        "varying_out location 16", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::varying_out, no_type, {Value{0}}, {16, smooth});
        },
        Code::literal_out_of_range, 2, 0);
    expect(
        "varying_out interpolation 2", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::varying_out, no_type, {Value{0}}, {0, 2});
        },
        Code::literal_out_of_range, 2, 1);
    for (const uint32_t count : {0u, 5u}) {
        expect(
            "storage count", fragment,
            [count](Builder& b) {
                b.declare_storage_buffer();
                smallest(b);
                emit(b, Op::storage_load, U4, {Value{0}}, {0, count});
            },
            Code::literal_out_of_range, 2, 1);
    }
    expect(
        "extract index 4 of U×4", fragment,
        [](Builder& b) {
            smallest(b);
            const Value v = emit(b, Op::constant, U4, {}, {1, 2, 3, 4});
            emit(b, Op::extract, U1, {v}, {4});
        },
        Code::literal_out_of_range, 3, 0);
    expect(
        "extract column 2 of M 2×2", fragment,
        [](Builder& b) {
            smallest(b);
            const Value c = emit(b, Op::constant, F2, {}, {0, 0});
            const Value m = emit(b, Op::construct, M22, {c, c});
            emit(b, Op::extract, F2, {m}, {2});
        },
        Code::literal_out_of_range, 4, 0);
    expect(
        "shuffle component 4 of two U×2", fragment,
        [](Builder& b) {
            smallest(b);
            const Value v = emit(b, Op::constant, U2, {}, {1, 2});
            emit(b, Op::shuffle, U3, {v, v}, {3, 0, 4});
        },
        Code::literal_out_of_range, 3, 2);
    expect(
        "shuffle component 2 of one U×2", fragment,
        [](Builder& b) {
            smallest(b);
            const Value v = emit(b, Op::constant, U2, {}, {1, 2});
            emit(b, Op::shuffle, U2, {v}, {0, 2});
        },
        Code::literal_out_of_range, 3, 1);
    expect(
        "bool 2", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::constant, B2, {}, {1, 2});
        },
        Code::literal_out_of_range, 2, 1);
    for (const uint32_t rows : {0u, max_uniform_rows + 1}) {
        expect(
            "uniform rows", fragment,
            [rows](Builder& b) {
                b.declare_uniform_buffer(1);
                b.declare_uniform_buffer(rows);
                smallest(b);
            },
            Code::literal_out_of_range, no_instruction, 1);
    }
}

TEST_CASE("shift_amount: a constant amount of 32 or more, and 31 accepted") {
    expect(
        "shl by 32", fragment,
        [](Builder& b) {
            const Value x = u32(b, 1);
            const Value shifted = emit(b, Op::shl, U1, {x, u32(b, 32)});
            emit(b, Op::color_out, no_type, {shifted}, {0});
        },
        Code::shift_amount, 2, 1);
    expect(
        "shr of U×2 by (1, 32)", fragment,
        [](Builder& b) {
            const Value x = emit(b, Op::constant, U2, {}, {1, 2});
            const Value amount = emit(b, Op::constant, U2, {}, {1, 32});
            const Value shifted = emit(b, Op::shr, U2, {x, amount});
            emit(b, Op::color_out, no_type, {shifted}, {0});
        },
        Code::shift_amount, 2, 1);
    expect(
        "shr of I by I -1", fragment,
        [](Builder& b) {
            const Value x = emit(b, Op::constant, I1, {}, {1});
            const Value amount = emit(b, Op::constant, I1, {}, {0xFFFFFFFF});
            const Value shifted = emit(b, Op::shr, I1, {x, amount});
            emit(b, Op::color_out, no_type, {shifted}, {0});
        },
        Code::shift_amount, 2, 1);
    accept("shl by 31", fragment, [](Builder& b) {
        const Value x = u32(b, 1);
        const Value shifted = emit(b, Op::shl, U1, {x, u32(b, 31)});
        emit(b, Op::color_out, no_type, {shifted}, {0});
    });
    accept("shr by a computed amount", fragment, [](Builder& b) {
        const Value x = u32(b, 1);
        const Value amount = emit(b, Op::add, U1, {u32(b, 30), u32(b, 30)});
        const Value shifted = emit(b, Op::shr, U1, {x, amount});
        emit(b, Op::color_out, no_type, {shifted}, {0});
    });
}

TEST_CASE("wrong_stage: an operation outside its stage, and early tests on a vertex program") {
    expect(
        "frag_coord in a vertex program", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::frag_coord, F4);
        },
        Code::wrong_stage, 2, no_operand);
    expect(
        "front_facing in a vertex program", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::front_facing, B1);
        },
        Code::wrong_stage, 2, no_operand);
    expect(
        "attribute in a fragment program", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::attribute, F1, {}, {0});
        },
        Code::wrong_stage, 2, no_operand);
    expect(
        "position_out in a fragment program", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::position_out, no_type, {emit(b, Op::constant, F4, {}, {0, 0, 0, one_f})});
        },
        Code::wrong_stage, 3, no_operand);
    expect(
        "coverage_out in a vertex program", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::coverage_out, no_type, {u32(b, 1)});
        },
        Code::wrong_stage, 3, no_operand);
    expect(
        "early tests on a vertex program", vertex,
        [](Builder& b) {
            b.set_early_fragment_tests();
            position(b);
        },
        Code::wrong_stage, no_instruction, no_operand);
}

TEST_CASE("undeclared_resource: a slot not declared") {
    expect(
        "texture 0 of none", fragment,
        [](Builder& b) {
            smallest(b);
            const Value uv = emit(b, Op::constant, F2, {}, {0, 0});
            emit(b, Op::sample_level, F4, {uv, f32(b, 0)}, {0});
        },
        Code::undeclared_resource, 4, 0);
    expect(
        "storage buffer 1 of 1", fragment,
        [](Builder& b) {
            b.declare_storage_buffer();
            smallest(b);
            emit(b, Op::storage_load, U1, {Value{0}}, {1, 1});
        },
        Code::undeclared_resource, 2, 0);
    expect(
        "uniform buffer 0 of none", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::uniform_load, U4, {Value{0}}, {0});
        },
        Code::undeclared_resource, 2, 0);
}

TEST_CASE("too_many_resources: a declaration past its kind's limit") {
    expect(
        "17 textures", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_textures; ++k) {
                b.declare_texture();
            }
            smallest(b);
        },
        Code::too_many_resources, no_instruction, max_textures);
    expect(
        "9 storage buffers", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_storage_buffers; ++k) {
                b.declare_storage_buffer();
            }
            smallest(b);
        },
        Code::too_many_resources, no_instruction, max_storage_buffers);
    expect(
        "5 uniform buffers", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_uniform_buffers; ++k) {
                b.declare_uniform_buffer(1);
            }
            smallest(b);
        },
        Code::too_many_resources, no_instruction, max_uniform_buffers);
    // The slots each returns, counting past the limit.
    Builder b(fragment);
    for (uint32_t k = 0; k <= max_textures; ++k) {
        CHECK_EQ(b.declare_texture(), k);
    }
    for (uint32_t k = 0; k <= max_storage_buffers; ++k) {
        CHECK_EQ(b.declare_storage_buffer(), k);
    }
    for (uint32_t k = 0; k <= max_uniform_buffers; ++k) {
        CHECK_EQ(b.declare_uniform_buffer(1), k);
    }
}

TEST_CASE("duplicate_input and duplicate_output") {
    expect(
        "two varyings at location 3", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::varying, F1, {}, {3, smooth});
            emit(b, Op::varying, F2, {}, {3, smooth});
        },
        Code::duplicate_input, 3, 0);
    expect(
        "two attributes at location 15", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::attribute, F1, {}, {15});
            emit(b, Op::attribute, U1, {}, {15});
        },
        Code::duplicate_input, 3, 0);
    expect(
        "vertex_index twice", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::vertex_index, U1);
            emit(b, Op::vertex_index, U1);
        },
        Code::duplicate_input, 3, no_operand);
    expect(
        "frag_coord twice", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::frag_coord, F4);
            emit(b, Op::frag_coord, F4);
        },
        Code::duplicate_input, 3, no_operand);
    expect(
        "front_facing twice", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::front_facing, B1);
            emit(b, Op::front_facing, B1);
        },
        Code::duplicate_input, 3, no_operand);
    expect(
        "two color_outs at target 0", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::color_out, no_type, {Value{0}}, {0});
        },
        Code::duplicate_output, 2, 0);
    expect(
        "two varying_outs at location 2", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::varying_out, no_type, {Value{0}}, {2, smooth});
            emit(b, Op::varying_out, no_type, {Value{0}}, {2, flat});
        },
        Code::duplicate_output, 3, 0);
    expect(
        "depth_out twice", fragment,
        [](Builder& b) {
            smallest(b);
            const Value d = f32(b, 0);
            emit(b, Op::depth_out, no_type, {d});
            emit(b, Op::depth_out, no_type, {d});
        },
        Code::duplicate_output, 4, no_operand);
    expect(
        "coverage_out twice", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::coverage_out, no_type, {Value{0}});
            emit(b, Op::coverage_out, no_type, {Value{0}});
        },
        Code::duplicate_output, 3, no_operand);
    expect(
        "position_out twice", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::position_out, no_type, {Value{0}});
        },
        Code::duplicate_output, 2, no_operand);
    expect(
        "point_size_out twice", vertex,
        [](Builder& b) {
            position(b);
            const Value size = f32(b, one_f);
            emit(b, Op::point_size_out, no_type, {size});
            emit(b, Op::point_size_out, no_type, {size});
        },
        Code::duplicate_output, 4, no_operand);
    // An input and an output may share a location, and a varying_out a color target's number.
    accept("varying 3 and color_out 3", fragment, [](Builder& b) {
        const Value v = emit(b, Op::varying, U1, {}, {3, flat});
        emit(b, Op::color_out, no_type, {v}, {3});
    });
    accept("attribute 2 and varying_out 2", vertex, [](Builder& b) {
        position(b);
        emit(b, Op::varying_out, no_type, {emit(b, Op::attribute, F1, {}, {2})}, {2, smooth});
    });
}

TEST_CASE("integer_not_flat: an I or U varying or varying_out not flat") {
    expect(
        "a smooth U varying", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::varying, U1, {}, {0, smooth});
        },
        Code::integer_not_flat, 2, 1);
    expect(
        "a smooth I varying_out", vertex,
        [](Builder& b) {
            position(b);
            const Value i = emit(b, Op::constant, I2, {}, {1, 2});
            emit(b, Op::varying_out, no_type, {i}, {0, smooth});
        },
        Code::integer_not_flat, 3, 1);
    accept("a flat F varying", fragment, [](Builder& b) {
        smallest(b);
        emit(b, Op::varying, F1, {}, {0, flat});
    });
}

TEST_CASE("missing_position: a vertex program without position_out") {
    expect(
        "no position", vertex,
        [](Builder& b) {
            const Value vi = emit(b, Op::vertex_index, U1);
            emit(b, Op::varying_out, no_type, {vi}, {0, flat});
        },
        Code::missing_position, no_instruction, no_operand);
    expect("an empty vertex program", vertex, [](Builder&) {}, Code::missing_position, no_instruction, no_operand);
    accept("an empty fragment program", fragment, [](Builder&) {});
}

// 0: constant B true, 1: discard_if, 2: constant U 7, 3: color_out, 4: the varying.
void discard_first(Builder& b) {
    b.declare_texture();
    const Value t = emit(b, Op::constant, B1, {}, {1});
    emit(b, Op::discard_if, no_type, {t});
    emit(b, Op::color_out, no_type, {u32(b, 7)}, {0});
    emit(b, Op::varying, F2, {}, {0, smooth});
}

TEST_CASE("derivative_after_discard: ddx, ddy, sample and sample_bias after a discard_if") {
    expect(
        "ddx", fragment,
        [](Builder& b) {
            discard_first(b);
            emit(b, Op::ddx, F2, {Value{4}});
        },
        Code::derivative_after_discard, 5, no_operand);
    expect(
        "ddy", fragment,
        [](Builder& b) {
            discard_first(b);
            emit(b, Op::ddy, F2, {Value{4}});
        },
        Code::derivative_after_discard, 5, no_operand);
    expect(
        "sample", fragment,
        [](Builder& b) {
            discard_first(b);
            emit(b, Op::sample, F4, {Value{4}}, {0});
        },
        Code::derivative_after_discard, 5, no_operand);
    expect(
        "sample_bias", fragment,
        [](Builder& b) {
            discard_first(b);
            emit(b, Op::sample_bias, F4, {Value{4}, f32(b, one_f)}, {0});
        },
        Code::derivative_after_discard, 6, no_operand);
    accept("sample_level and sample_grad after, ddx and sample before", fragment, [](Builder& b) {
        b.declare_texture();
        const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
        emit(b, Op::ddx, F2, {uv});
        emit(b, Op::sample, F4, {uv}, {0});
        emit(b, Op::discard_if, no_type, {emit(b, Op::constant, B1, {}, {0})});
        emit(b, Op::sample_level, F4, {uv, f32(b, 0)}, {0});
        emit(b, Op::sample_grad, F4, {uv, uv, uv}, {0});
        emit(b, Op::color_out, no_type, {u32(b, 7)}, {0});
    });
}

TEST_CASE("exact_not_arithmetic: the exact flag on another operation") {
    expect(
        "U add", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{0}, Value{0}}, {}, true);
        },
        Code::exact_not_arithmetic, 2, no_operand);
    expect(
        "F min", fragment,
        [](Builder& b) {
            smallest(b);
            const Value x = f32(b, one_f);
            emit(b, Op::min, F1, {x, x}, {}, true);
        },
        Code::exact_not_arithmetic, 3, no_operand);
    expect(
        "mix", fragment,
        [](Builder& b) {
            smallest(b);
            const Value x = f32(b, one_f);
            emit(b, Op::mix, F1, {x, x, x}, {}, true);
        },
        Code::exact_not_arithmetic, 3, no_operand);
    expect(
        "a constant", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::constant, F1, {}, {one_f}, true);
        },
        Code::exact_not_arithmetic, 2, no_operand);
}

TEST_CASE("early_tests_with_depth: at the depth_out") {
    expect(
        "early tests and depth_out", fragment,
        [](Builder& b) {
            b.set_early_fragment_tests();
            smallest(b);
            emit(b, Op::depth_out, no_type, {f32(b, 0)});
        },
        Code::early_tests_with_depth, 3, no_operand);
    accept("early tests alone", fragment, [](Builder& b) {
        b.set_early_fragment_tests();
        smallest(b);
    });
}

// The loops. After smallest: 2 the count 5, 3 the loop_begin.
void loop_first(Builder& b) {
    smallest(b);
    emit(b, Op::loop_begin, U1, {u32(b, 5)});
}

TEST_CASE("loop_structure: where a loop's parts may be, and a loop left open") {
    expect(
        "a loop_begin in a loop", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_begin, U1, {Value{2}});
        },
        Code::loop_structure, 4, no_operand);
    expect(
        "a loop_begin past max_loops", fragment,
        [](Builder& b) {
            smallest(b);
            const Value count = u32(b, 1);
            for (uint32_t k = 0; k <= max_loops; ++k) {
                emit(b, Op::loop_begin, U1, {count});
                emit(b, Op::loop_end, no_type);
            }
        },
        Code::loop_structure, 3 + 2 * max_loops, no_operand);
    expect(
        "a loop_carry outside a loop", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::loop_carry, U1, {Value{0}});
        },
        Code::loop_structure, 2, no_operand);
    expect(
        "a loop_next outside a loop", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::loop_next, no_type, {Value{0}, Value{0}});
        },
        Code::loop_structure, 2, no_operand);
    expect(
        "a loop_end outside a loop", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::loop_end, no_type);
        },
        Code::loop_structure, 2, no_operand);
    expect(
        "a loop_carry after the body began", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::add, U1, {Value{3}, Value{3}});
            emit(b, Op::loop_carry, U1, {Value{0}});
        },
        Code::loop_structure, 5, no_operand);
    expect(
        "a loop_next of the index", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_carry, U1, {Value{0}});
            emit(b, Op::loop_next, no_type, {Value{3}, Value{3}});
        },
        Code::loop_structure, 5, 0);
    expect(
        "a second loop_next of one carry", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_carry, U1, {Value{0}});
            emit(b, Op::loop_next, no_type, {Value{4}, Value{3}});
            emit(b, Op::loop_next, no_type, {Value{4}, Value{3}});
        },
        Code::loop_structure, 6, 0);
    expect(
        "a loop_next of an ended loop's carry", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_carry, U1, {Value{0}});
            emit(b, Op::loop_next, no_type, {Value{4}, Value{3}});
            emit(b, Op::loop_end, no_type);
            emit(b, Op::loop_begin, U1, {Value{2}});
            emit(b, Op::loop_next, no_type, {Value{4}, Value{4}});
        },
        Code::loop_structure, 8, 0);
    expect(
        "a loop_end before a carry's loop_next", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_carry, U1, {Value{0}});
            emit(b, Op::loop_end, no_type);
        },
        Code::loop_structure, 5, no_operand);
    expect(
        "a program ending in a loop", fragment, [](Builder& b) { loop_first(b); }, Code::loop_structure, 3, no_operand);
    accept("max_loops loops, empty, one after another", fragment, [](Builder& b) {
        smallest(b);
        const Value count = u32(b, 1);
        for (uint32_t k = 0; k < max_loops; ++k) {
            emit(b, Op::loop_begin, U1, {count});
            emit(b, Op::loop_end, no_type);
        }
    });
}

TEST_CASE("loop_scope: what a loop makes, read after it, and a carry's operand made in its loop") {
    expect(
        "a value made in an ended loop", fragment,
        [](Builder& b) {
            loop_first(b);
            const Value sum = emit(b, Op::loop_carry, U1, {Value{0}});
            const Value next = emit(b, Op::add, U1, {sum, Value{3}});
            emit(b, Op::loop_next, no_type, {sum, next});
            emit(b, Op::loop_end, no_type);
            emit(b, Op::add, U1, {sum, next});
        },
        Code::loop_scope, 8, 1);
    expect(
        "the index after its loop", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_end, no_type);
            emit(b, Op::add, U1, {Value{0}, Value{3}});
        },
        Code::loop_scope, 5, 1);
    expect(
        "a carry's operand made in its loop", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::loop_carry, U1, {Value{3}});
        },
        Code::loop_scope, 4, 0);
    accept("a carry after its loop, and values from before it in it", fragment, [](Builder& b) {
        loop_first(b);
        const Value sum = emit(b, Op::loop_carry, U1, {Value{0}});
        emit(b, Op::loop_next, no_type, {sum, emit(b, Op::add, U1, {sum, Value{2}})});
        emit(b, Op::loop_end, no_type);
        emit(b, Op::color_out, no_type, {sum}, {1});
    });
}

TEST_CASE("not_in_loop: outputs, discard_if, ddx, ddy, sample and sample_bias") {
    expect(
        "color_out", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::color_out, no_type, {Value{3}}, {1});
        },
        Code::not_in_loop, 4, no_operand);
    expect(
        "coverage_out", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::coverage_out, no_type, {Value{3}});
        },
        Code::not_in_loop, 4, no_operand);
    expect(
        "varying_out", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::loop_begin, U1, {u32(b, 5)});
            emit(b, Op::varying_out, no_type, {Value{3}}, {0, flat});
        },
        Code::not_in_loop, 4, no_operand);
    expect(
        "discard_if", fragment,
        [](Builder& b) {
            loop_first(b);
            emit(b, Op::discard_if, no_type, {emit(b, Op::constant, B1, {}, {1})});
        },
        Code::not_in_loop, 5, no_operand);
    constexpr struct {
        const char* name;
        Op op;
    } in_loop[] = {{"ddx", Op::ddx}, {"ddy", Op::ddy}, {"sample", Op::sample}, {"sample_bias", Op::sample_bias}};
    for (const auto& [name, op] : in_loop) {
        expect(
            name, fragment,
            [op](Builder& b) {
                b.declare_texture();
                const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
                const Value bias = f32(b, one_f);
                smallest(b);
                emit(b, Op::loop_begin, U1, {Value{2}});
                switch (op) {
                case Op::sample: emit(b, op, F4, {uv}, {0}); break;
                case Op::sample_bias: emit(b, op, F4, {uv, bias}, {0}); break;
                default: emit(b, op, F2, {uv}); break;
                }
            },
            Code::not_in_loop, 5, no_operand);
    }
    accept("sample_level and sample_grad in a loop", fragment, [](Builder& b) {
        b.declare_texture();
        const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
        smallest(b);
        emit(b, Op::loop_begin, U1, {Value{1}});
        emit(b, Op::sample_level, F4, {uv, f32(b, 0)}, {0});
        emit(b, Op::sample_grad, F4, {uv, uv, uv}, {0});
        emit(b, Op::loop_end, no_type);
    });
}

TEST_CASE("texture_kind: sample_compare of a color texture, or another sample of a shadow texture") {
    // 0: varying F2, 1-2: smallest, 3: constant F3, 4: constant F; the sample at 5.
    const auto inputs = [](Builder& b) {
        emit(b, Op::varying, F2, {}, {0, smooth});
        smallest(b);
        emit(b, Op::constant, F3, {}, {0, 0, 0});
        f32(b, 0);
    };
    expect(
        "sample_compare of a color texture", fragment,
        [&](Builder& b) {
            b.declare_texture();
            inputs(b);
            emit(b, Op::sample_compare, F1, {Value{3}, Value{4}}, {0});
        },
        Code::texture_kind, 5, 0);
    for (const Op op : {Op::sample, Op::sample_bias, Op::sample_grad, Op::sample_level}) {
        expect(
            "a color sample of a shadow texture", fragment,
            [&](Builder& b) {
                b.declare_shadow_texture();
                inputs(b);
                switch (op) {
                case Op::sample: emit(b, op, F4, {Value{0}}, {0}); break;
                case Op::sample_grad: emit(b, op, F4, {Value{0}, Value{0}, Value{0}}, {0}); break;
                default: emit(b, op, F4, {Value{0}, Value{4}}, {0}); break;
                }
            },
            Code::texture_kind, 5, 0);
    }
    expect(
        "sample_compare of an undeclared slot", fragment,
        [&](Builder& b) {
            b.declare_shadow_texture();
            inputs(b);
            emit(b, Op::sample_compare, F1, {Value{3}, Value{4}}, {1});
        },
        Code::undeclared_resource, 5, 0);
    expect(
        "sample_compare of F×2 coordinates", fragment,
        [&](Builder& b) {
            b.declare_shadow_texture();
            inputs(b);
            emit(b, Op::sample_compare, F1, {Value{0}, Value{4}}, {0});
        },
        Code::operand_type, 5, 0);
    expect(
        "sample_compare to F×4", fragment,
        [&](Builder& b) {
            b.declare_shadow_texture();
            inputs(b);
            emit(b, Op::sample_compare, F4, {Value{3}, Value{4}}, {0});
        },
        Code::result_type, 5, no_operand);
    // In a loop, after a discard, in a vertex program, and beside color textures, whose slots it shares.
    Builder b(fragment);
    b.declare_texture();
    const uint32_t shadow = b.declare_shadow_texture();
    b.declare_texture();
    CHECK_EQ(shadow, 1u);
    inputs(b);
    emit(b, Op::discard_if, no_type, {emit(b, Op::constant, B1, {}, {0})});
    emit(b, Op::loop_begin, U1, {Value{1}});
    emit(b, Op::sample_compare, F1, {Value{3}, Value{4}}, {shadow});
    emit(b, Op::loop_end, no_type);
    emit(b, Op::sample_level, F4, {Value{0}, Value{4}}, {2});
    Program program;
    Error error{};
    CHECK_EQ(std::move(b).finish(&program, &error), SL_OK);
    CHECK_EQ(program.textures(), 3u);
    CHECK_EQ(program.shadow_textures(), 2u);
    accept("sample_compare in a vertex program", vertex, [](Builder& vb) {
        vb.declare_shadow_texture();
        const Value coords = emit(vb, Op::constant, F3, {}, {0, 0, 0});
        emit(vb, Op::sample_compare, F1, {coords, f32(vb, 0)}, {0});
        position(vb);
    });
}

TEST_CASE("ray_blocked: a ray of F×4, F×4 and U to B through a declared ray scene, in a fragment program") {
    // 0-1: smallest, 2-3: constant F×4 twice, 4: constant U; the ray at 5.
    const auto inputs = [](Builder& b) {
        smallest(b);
        emit(b, Op::constant, F4, {}, {0, 0, 0, 0});
        emit(b, Op::constant, F4, {}, {0, 0, one_f, one_f});
        u32(b, 0xFF);
    };
    expect(
        "a ray scene declared in a vertex program", vertex,
        [](Builder& b) {
            b.declare_ray_scene();
            position(b);
        },
        Code::wrong_stage, no_instruction, no_operand);
    expect(
        "ray_blocked in a vertex program", vertex,
        [](Builder& b) {
            position(b);
            const Value v = emit(b, Op::constant, F4, {}, {0, 0, 0, 0});
            emit(b, Op::ray_blocked, B1, {v, v, u32(b, 1)}, {0});
        },
        Code::wrong_stage, 4, no_operand);
    expect(
        "2 ray scenes", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_ray_scenes; ++k) {
                b.declare_ray_scene();
            }
            smallest(b);
        },
        Code::too_many_resources, no_instruction, max_ray_scenes);
    expect(
        "ray scene 0 of none", fragment,
        [&](Builder& b) {
            inputs(b);
            emit(b, Op::ray_blocked, B1, {Value{2}, Value{3}, Value{4}}, {0});
        },
        Code::undeclared_resource, 5, 0);
    expect(
        "an F×3 origin", fragment,
        [&](Builder& b) {
            b.declare_ray_scene();
            inputs(b);
            emit(b, Op::ray_blocked, B1, {emit(b, Op::constant, F3, {}, {0, 0, 0}), Value{3}, Value{4}}, {0});
        },
        Code::operand_type, 6, 0);
    expect(
        "an F mask", fragment,
        [&](Builder& b) {
            b.declare_ray_scene();
            inputs(b);
            emit(b, Op::ray_blocked, B1, {Value{2}, Value{3}, f32(b, 0)}, {0});
        },
        Code::operand_type, 6, 2);
    expect(
        "ray_blocked to U", fragment,
        [&](Builder& b) {
            b.declare_ray_scene();
            inputs(b);
            emit(b, Op::ray_blocked, U1, {Value{2}, Value{3}, Value{4}}, {0});
        },
        Code::result_type, 5, no_operand);
    // In a loop, as jittered rays are, and after a discard: it takes no derivative.
    Builder b(fragment);
    b.declare_texture();
    const uint32_t scene = b.declare_ray_scene();
    CHECK_EQ(scene, 0u);
    inputs(b);
    emit(b, Op::discard_if, no_type, {emit(b, Op::constant, B1, {}, {0})});
    emit(b, Op::loop_begin, U1, {Value{4}});
    emit(b, Op::ray_blocked, B1, {Value{2}, Value{3}, Value{4}}, {scene});
    emit(b, Op::loop_end, no_type);
    Program program;
    Error error{};
    CHECK_EQ(std::move(b).finish(&program, &error), SL_OK);
    CHECK_EQ(program.ray_scenes(), 1u);
    CHECK_EQ(program.textures(), 1u);
}

TEST_CASE("ray_candidates: a body for each candidate, its barycentrics and its end, one at a time, read in it alone") {
    // 0-1: smallest, 2-3: constant F×4 twice, 4: constant U, 5: constant B; the body at 6.
    const auto inputs = [](Builder& b) {
        b.declare_ray_scene();
        smallest(b);
        emit(b, Op::constant, F4, {}, {0, 0, 0, 0});
        emit(b, Op::constant, F4, {}, {0, 0, one_f, one_f});
        u32(b, 0xFF);
        emit(b, Op::constant, B1, {}, {1});
    };
    const auto body = [](Builder& b) { return emit(b, Op::ray_candidates, U2, {Value{2}, Value{3}, Value{4}}, {0}); };
    expect(
        "ray_candidates in a vertex program", vertex,
        [](Builder& b) {
            position(b);
            const Value v = emit(b, Op::constant, F4, {}, {0, 0, 0, 0});
            emit(b, Op::ray_candidates, U2, {v, v, u32(b, 1)}, {0});
        },
        Code::wrong_stage, 4, no_operand);
    expect(
        "ray scene 0 of none", fragment,
        [](Builder& b) {
            smallest(b);
            const Value v = emit(b, Op::constant, F4, {}, {0, 0, 0, 0});
            emit(b, Op::ray_candidates, U2, {v, v, u32(b, 1)}, {0});
        },
        Code::undeclared_resource, 4, 0);
    expect(
        "ray_candidates to U", fragment,
        [&](Builder& b) {
            inputs(b);
            emit(b, Op::ray_candidates, U1, {Value{2}, Value{3}, Value{4}}, {0});
        },
        Code::result_type, 6, no_operand);
    expect(
        "ray_candidates_end of a U×2 not its body's", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
            emit(b, Op::ray_candidates_end, B1, {emit(b, Op::constant, U2, {}, {0, 0}), Value{5}});
        },
        Code::loop_structure, 8, 0);
    expect(
        "ray_nearest_end of a U×2 not its body's", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
            emit(b, Op::ray_nearest_end, F1, {emit(b, Op::constant, U2, {}, {0, 0}), Value{5}});
        },
        Code::loop_structure, 8, 0);
    expect(
        "ray_nearest_end to B", fragment,
        [&](Builder& b) {
            inputs(b);
            emit(b, Op::ray_nearest_end, B1, {body(b), Value{5}});
        },
        Code::result_type, 7, no_operand);
    expect(
        "ray_candidate_barycentrics outside a body", fragment,
        [&](Builder& b) {
            inputs(b);
            const Value c = body(b);
            emit(b, Op::ray_candidates_end, B1, {c, Value{5}});
            emit(b, Op::ray_candidate_barycentrics, F2, {c});
        },
        Code::loop_structure, 8, 0);
    expect(
        "a body in a body", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
            body(b);
        },
        Code::loop_structure, 7, no_operand);
    expect(
        "a loop in a body", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
            emit(b, Op::loop_begin, U1, {Value{4}});
        },
        Code::loop_structure, 7, no_operand);
    expect(
        "a loop's end in a body begun in it", fragment,
        [&](Builder& b) {
            inputs(b);
            emit(b, Op::loop_begin, U1, {Value{4}});
            body(b);
            emit(b, Op::loop_end, no_type);
        },
        Code::loop_structure, 8, no_operand);
    expect(
        "ray_blocked in a body", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
            emit(b, Op::ray_blocked, B1, {Value{2}, Value{3}, Value{4}}, {0});
        },
        Code::loop_structure, 7, no_operand);
    expect(
        "a sample in a body", fragment,
        [&](Builder& b) {
            b.declare_texture();
            inputs(b);
            body(b);
            emit(b, Op::sample, F4, {emit(b, Op::constant, F2, {}, {0, 0})}, {0});
        },
        Code::not_in_loop, 8, no_operand);
    expect(
        "a body's value after its end", fragment,
        [&](Builder& b) {
            inputs(b);
            const Value c = body(b);
            const Value w = emit(b, Op::ray_candidate_barycentrics, F2, {c});
            emit(b, Op::ray_candidates_end, B1, {c, Value{5}});
            emit(b, Op::color_out, no_type, {w}, {1});
        },
        Code::loop_scope, 9, 0);
    expect(
        "a program that ends in a body", fragment,
        [&](Builder& b) {
            inputs(b);
            body(b);
        },
        Code::loop_structure, 6, no_operand);
    expect(
        "past max_ray_bodies", fragment,
        [&](Builder& b) {
            inputs(b);
            for (uint32_t k = 0; k <= max_ray_bodies; ++k) {
                emit(b, Op::ray_candidates_end, B1, {body(b), Value{5}});
            }
        },
        Code::loop_structure, 6 + 2 * max_ray_bodies, no_operand);
    // In a loop, as jittered rays are, reading what the loop made before it and giving the loop its end's value.
    Builder b(fragment);
    inputs(b);
    const Value zero = u32(b, 0);
    const Value i = emit(b, Op::loop_begin, U1, {Value{4}});
    const Value sum = emit(b, Op::loop_carry, U1, {zero});
    const Value c = body(b);
    const Value w = emit(b, Op::ray_candidate_barycentrics, F2, {c});
    const Value near = emit(b, Op::lt, B1, {emit(b, Op::extract, F1, {w}, {0}), f32(b, 0)});
    const Value index = emit(b, Op::extract, U1, {c}, {0});
    const Value commit = emit(b, Op::logical_and, B1, {near, emit(b, Op::eq, B1, {index, i})});
    const Value blocked = emit(b, Op::ray_candidates_end, B1, {c, commit});
    emit(b, Op::loop_next, no_type, {sum, emit(b, Op::add, U1, {sum, emit(b, Op::select, U1, {blocked, i, i})})});
    emit(b, Op::loop_end, no_type);
    emit(b, Op::color_out, no_type, {sum}, {1});
    Program program;
    Error error{};
    CHECK_EQ(std::move(b).finish(&program, &error), SL_OK);
    CHECK_EQ(program.ray_scenes(), 1u);
}

// ---- The first of two errors ----------------------------------------------------------------------------------------

TEST_CASE("order: memory, count, declarations, instructions, then the program") {
    {
        const LeakCheck leaks;
        const FailFrom fail(0);
        expect(
            "out of memory before too many", fragment,
            [](Builder& b) {
                for (uint32_t k = 0; k <= max_instructions; ++k) {
                    u32(b, k);
                }
            },
            Code::out_of_memory, 0, no_operand);
    }
    expect(
        "too many before the declarations", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_textures; ++k) {
                b.declare_texture();
            }
            for (uint32_t k = 0; k <= max_instructions; ++k) {
                u32(b, k);
            }
        },
        Code::too_many_instructions, max_instructions, no_operand);
    expect(
        "textures before storage buffers", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_storage_buffers; ++k) {
                b.declare_storage_buffer();
            }
            for (uint32_t k = 0; k <= max_textures; ++k) {
                b.declare_texture();
            }
        },
        Code::too_many_resources, no_instruction, max_textures);
    expect(
        "storage buffers before uniform rows", fragment,
        [](Builder& b) {
            b.declare_uniform_buffer(0);
            for (uint32_t k = 0; k <= max_storage_buffers; ++k) {
                b.declare_storage_buffer();
            }
        },
        Code::too_many_resources, no_instruction, max_storage_buffers);
    expect(
        "uniform rows before the uniform count", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_uniform_buffers; ++k) {
                b.declare_uniform_buffer(k == 2 ? 0 : 1);
            }
        },
        Code::literal_out_of_range, no_instruction, 2);
    expect(
        "the uniform count before early tests on a vertex program", vertex,
        [](Builder& b) {
            b.set_early_fragment_tests();
            for (uint32_t k = 0; k <= max_uniform_buffers; ++k) {
                b.declare_uniform_buffer(1);
            }
            position(b);
        },
        Code::too_many_resources, no_instruction, max_uniform_buffers);
    expect(
        "declarations before instructions", fragment,
        [](Builder& b) {
            for (uint32_t k = 0; k <= max_textures; ++k) {
                b.declare_texture();
            }
            b.emit(static_cast<Op>(op_count), U1);
        },
        Code::too_many_resources, no_instruction, max_textures);
    expect(
        "an earlier instruction first", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, F1, {Value{0}, Value{0}});
            b.emit(static_cast<Op>(op_count), U1);
        },
        Code::result_type, 2, no_operand);
    expect(
        "an instruction before missing_position", vertex, [](Builder& b) { emit(b, Op::frag_coord, F4); },
        Code::wrong_stage, 0, no_operand);
}

TEST_CASE("order within an instruction: op, type, counts, operands, literals, then the rules") {
    expect(
        "the op before its type", fragment,
        [](Builder& b) {
            smallest(b);
            b.emit(static_cast<Op>(op_count), vec(Scalar::u32, 9));
        },
        Code::unknown_op, 2, no_operand);
    expect(
        "the type before the counts", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, vec(Scalar::u32, 9), {Value{0}});
        },
        Code::bad_type, 2, no_operand);
    expect(
        "an output's type before its counts", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::color_out, U1, {Value{0}});
        },
        Code::result_type, 2, no_operand);
    expect(
        "operand count before literal count", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::color_out, no_type, {}, {});
        },
        Code::wrong_operand_count, 2, no_operand);
    expect(
        "counts before operands", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{9}});
        },
        Code::wrong_operand_count, 2, no_operand);
    expect(
        "operands in order", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::add, U1, {Value{1}, Value{9}});
        },
        Code::operand_not_value, 2, 0);
    expect(
        "operands before literals", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::color_out, no_type, {Value{9}}, {4});
        },
        Code::operand_out_of_range, 2, 0);
    expect(
        "literals before the stage", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::color_out, no_type, {Value{0}}, {4});
        },
        Code::literal_out_of_range, 2, 0);
    expect(
        "literals before types", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::extract, F1, {Value{0}}, {1});
        },
        Code::literal_out_of_range, 2, 0);
    expect(
        "the stage before types", vertex,
        [](Builder& b) {
            position(b);
            emit(b, Op::frag_coord, F2);
        },
        Code::wrong_stage, 2, no_operand);
    expect(
        "types before the shift amount", fragment,
        [](Builder& b) {
            smallest(b);
            const Value amount = emit(b, Op::constant, U2, {}, {32, 32});
            emit(b, Op::shl, U1, {Value{0}, amount});
        },
        Code::operand_type, 3, 1);
    expect(
        "types before the resource", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::uniform_load, U1, {Value{0}}, {0});
        },
        Code::result_type, 2, no_operand);
    expect(
        "the resource before the exact flag", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::uniform_load, U4, {Value{0}}, {0}, true);
        },
        Code::undeclared_resource, 2, 0);
    expect(
        "the exact flag before derivatives after a discard", fragment,
        [](Builder& b) {
            discard_first(b);
            emit(b, Op::ddx, F2, {Value{4}}, {}, true);
        },
        Code::exact_not_arithmetic, 5, no_operand);
    expect(
        "a duplicate before interpolation", fragment,
        [](Builder& b) {
            smallest(b);
            emit(b, Op::varying, U1, {}, {3, flat});
            emit(b, Op::varying, U1, {}, {3, smooth});
        },
        Code::duplicate_input, 3, 0);
}

// ---- The edges accepted ---------------------------------------------------------------------------------------------

TEST_CASE("edges: location 15, target 3, the resource limits, 65,536 instructions, a shift by 31, exact on seven") {
    accept("varying location 15 and target 3", fragment, [](Builder& b) {
        const Value v = emit(b, Op::varying, U1, {}, {max_location, flat});
        emit(b, Op::color_out, no_type, {v}, {max_target});
    });
    accept("attribute and varying_out at 15", vertex, [](Builder& b) {
        position(b);
        emit(b, Op::varying_out, no_type, {emit(b, Op::attribute, F4, {}, {max_location})}, {max_location, smooth});
    });
    accept("uniform rows 1 and 256", fragment, [](Builder& b) {
        b.declare_uniform_buffer(1);
        b.declare_uniform_buffer(max_uniform_rows);
        smallest(b);
    });
    for (const Stage stage : {vertex, fragment}) {
        Builder b(stage);
        limits(b, stage);
        Program program;
        Error error{};
        REQUIRE_EQ(std::move(b).finish(&program, &error), SL_OK);
        CHECK_EQ(program.textures(), max_textures);
        CHECK_EQ(program.storage_buffers(), max_storage_buffers);
        REQUIRE_EQ(program.uniform_rows().size(), size_t{max_uniform_buffers});
        for (const uint32_t rows : program.uniform_rows()) {
            CHECK_EQ(rows, max_uniform_rows);
        }
        CHECK(program.stage() == stage);
    }
    accept("exact on its seven", fragment, exact_seven);
}

// ---- Every program --------------------------------------------------------------------------------------------------

TEST_CASE("every test program finishes, and each case's data is whole rows") {
    CHECK_EQ(program_count(), 312u);
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        const int before = ::sonar::test::case_failures();
        Program out;
        Error error{};
        CHECK_EQ(make(listed, &out, &error), SL_OK);
        CHECK(out.finished());
        CHECK(out.stage() == listed.stage);
        if (::sonar::test::case_failures() != before) {
            std::printf("    in: %s %s (%s at %u, operand %u)\n", listed.kind, listed.name, describe(error.code),
                        error.instruction, unsigned{error.operand});
        }
    }
    for (const Case& c : cases()) {
        const uint32_t row_words = operand_words(c) + result_words(c);
        CHECK_EQ(c.data.size() % row_words, size_t{0});
        CHECK(rows(c) >= 1);
        CHECK(rows(c) <= pixels);
        if (c.data.size() % row_words != 0) {
            std::printf("    in: %s\n", c.name);
        }
    }
}

TEST_CASE("a finished program keeps what was declared and emitted") {
    Builder b(fragment);
    b.declare_texture();
    b.declare_storage_buffer();
    b.declare_storage_buffer();
    b.declare_uniform_buffer(3);
    b.set_early_fragment_tests();
    smallest(b);
    Program program;
    REQUIRE_EQ(std::move(b).finish(&program, nullptr), SL_OK);
    CHECK(program.finished());
    CHECK(program.stage() == fragment);
    CHECK_EQ(program.textures(), 1u);
    CHECK_EQ(program.storage_buffers(), 2u);
    REQUIRE_EQ(program.uniform_rows().size(), size_t{1});
    CHECK_EQ(program.uniform_rows()[0], 3u);
    CHECK(program.early_fragment_tests());
    REQUIRE_EQ(program.instructions().size(), size_t{2});
    const Instruction& seven = program.instructions()[0];
    CHECK(seven.op == Op::constant);
    CHECK(seven.type == U1);
    CHECK_EQ(seven.literal_count, uint8_t{1});
    CHECK_EQ(seven.literals[0], 7u);
    const Instruction& out = program.instructions()[1];
    CHECK(out.op == Op::color_out);
    CHECK(out.type == no_type);
    CHECK_EQ(out.operand_count, uint8_t{1});
    CHECK_EQ(out.operands[0], 0u);

    // Moved from, a program is empty and not finished.
    Program moved = std::move(program);
    CHECK(moved.finished());
    CHECK_EQ(moved.instructions().size(), size_t{2});
    CHECK(!program.finished());
    CHECK_EQ(program.instructions().size(), size_t{0});
    CHECK_EQ(program.textures(), 0u);
    CHECK_EQ(program.uniform_rows().size(), size_t{0});
    Program assigned;
    assigned = std::move(moved);
    CHECK(assigned.finished());
    CHECK(!moved.finished());
    CHECK_EQ(assigned.storage_buffers(), 2u);
}

TEST_CASE("finish: a null out, a null error, and out unchanged on an error") {
    {
        Builder b(fragment);
        smallest(b);
        Error error{};
        CHECK_EQ(std::move(b).finish(nullptr, &error), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Builder b(fragment);
        smallest(b);
        emit(b, Op::add, F1, {Value{0}, Value{0}});
        Program program;
        CHECK_EQ(std::move(b).finish(&program, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK(!program.finished());
    }
    {
        const LeakCheck leaks;
        Program program;
        {
            const FailFrom fail(0);
            Builder b(fragment);
            smallest(b);
            CHECK_EQ(std::move(b).finish(&program, nullptr), SL_ERROR_OUT_OF_MEMORY);
        }
        CHECK(!program.finished());
    }
    // A finished program given to a finish that fails keeps what it held.
    Program program;
    {
        Builder b(fragment);
        smallest(b);
        REQUIRE_EQ(std::move(b).finish(&program, nullptr), SL_OK);
    }
    Builder b(vertex);
    Error error{};
    CHECK_EQ(std::move(b).finish(&program, &error), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(describe(error.code), "missing_position");
    CHECK(program.finished());
    CHECK(program.stage() == fragment);
    CHECK_EQ(program.instructions().size(), size_t{2});
}

// ---- describe -------------------------------------------------------------------------------------------------------

TEST_CASE("describe names every code, and unknown past the last") {
    const char* const names[code_count] = {
        "out_of_memory",        "too_many_instructions",
        "unknown_op",           "operand_out_of_range",
        "operand_not_value",    "wrong_operand_count",
        "wrong_literal_count",  "bad_type",
        "operand_type",         "result_type",
        "literal_out_of_range", "shift_amount",
        "wrong_stage",          "undeclared_resource",
        "too_many_resources",   "duplicate_input",
        "duplicate_output",     "integer_not_flat",
        "missing_position",     "derivative_after_discard",
        "exact_not_arithmetic", "early_tests_with_depth",
        "loop_structure",       "loop_scope",
        "not_in_loop",          "texture_kind",
    };
    for (uint32_t k = 0; k < code_count; ++k) {
        CHECK_EQ(describe(static_cast<Code>(k)), names[k]);
    }
    CHECK_EQ(describe(static_cast<Code>(code_count)), "unknown");
    CHECK_EQ(describe(static_cast<Code>(255)), "unknown");
}

// ---- Out of memory --------------------------------------------------------------------------------------------------

TEST_CASE("out of memory at every allocation of every program, leaking nothing") {
    for (uint32_t index = 0; index < program_count(); ++index) {
        const Listed listed = program(index);
        const int before = ::sonar::test::case_failures();
        bool finished = false;
        for (uint32_t n = 0; n < 64 && !finished; ++n) {
            const LeakCheck leaks;
            const FailFrom fail(n);
            Program out;
            Error error{};
            const sl_result result = make(listed, &out, &error);
            if (FailFrom::failed) {
                CHECK_EQ(result, SL_ERROR_OUT_OF_MEMORY);
                CHECK_EQ(describe(error.code), "out_of_memory");
                CHECK_EQ(error.operand, no_operand);
                CHECK(!out.finished());
            } else {
                CHECK_EQ(result, SL_OK);
                CHECK(out.finished());
                finished = true;
            }
        }
        CHECK(finished);
        if (::sonar::test::case_failures() != before) {
            std::printf("    in: %s %s\n", listed.kind, listed.name);
        }
    }
}

} // namespace
} // namespace sonar::material_ir::test

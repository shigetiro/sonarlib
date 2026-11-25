// SPDX-License-Identifier: GPL-3.0-or-later
// The port's structure for tools_schema_nested (schema_nested.schema): a structure nested in a class, with a member
// function, as a C++ game declares its structures.
#ifndef SONAR_TEST_SCHEMA_NESTED_HPP
#define SONAR_TEST_SCHEMA_NESTED_HPP

#include <cstdint>

class Outer {
  public:
    struct Inner {
        uint32_t attributes() const { return flag >> 24; }

        uint16_t id;
        int16_t delta;
        uint32_t flag;
        void* data;
        uintptr_t offset;
    };
};

#endif

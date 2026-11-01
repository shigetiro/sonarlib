// A .cp file: C++ by its name, as CodeWarrior's projects named it.
#include <climits>

extern "C" int sl_decomp_unit_is_cxx(void);
extern "C" int sl_decomp_unit_is_signed(void);

namespace {
constexpr bool is_cxx = __cplusplus >= 201103L;
}

extern "C" int sl_decomp_unit_is_cxx(void) { return is_cxx; }
extern "C" int sl_decomp_unit_is_signed(void) { return CHAR_MIN < 0; }

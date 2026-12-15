// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/rarc/bti.h>
#include <sonar/fmt/rarc/rarc.h>

int sl_test_rarc_c(void) { return sl_rarc_hash_name("root") == 0 ? 1 : 0; }

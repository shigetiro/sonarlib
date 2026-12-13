// SPDX-License-Identifier: GPL-3.0-or-later
#include <example_ext/kit.h>

#include <sonar/kit.h>
#include <sonar/log.h>

static void on_shutdown(void* user) {
    (void)user;
    SL_INFO("example_ext", "third-party kit shutting down");
}

sl_result example_ext_kit_init(void) {
    sl_kit_desc desc = {SL_SIZE(sl_kit_desc)};
    desc.name = "thirdparty.example_ext";
    desc.version = "0.1.0";
    desc.description = "Example external third-party kit";
    desc.flags = SL_KIT_FLAG_THIRD_PARTY;
    desc.on_shutdown = on_shutdown;
    return sl_kit_register(&desc);
}

void example_ext_kit_shutdown(void) { (void)sl_kit_unregister("thirdparty.example_ext"); }

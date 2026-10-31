/* Starts sonarlib headless from its installed package, plays one GX draw through the front end and shuts down. */
#include <sonar/gx_frontend.h>
#include <sonar/sonar.h>

#include <stdio.h>

#if PACKAGE_TEST_UI
int package_test_ui_page(void);
#endif

int main(void) {
    sl_init_desc init = {0};
    init.api_version = SL_API_VERSION;
    init.app_name = "package-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    if (sl_init(&init) != SL_OK || sl_render_init(NULL) != SL_OK) {
        fprintf(stderr, "package test: sonarlib did not start\n");
        return 1;
    }
    sl_gxf* gxf = sl_gxf_create(NULL);
    int failed = gxf == NULL || sl_gxf_commands(gxf, NULL, 0, NULL) != SL_GX_DL_OK;
#if PACKAGE_TEST_UI
    failed = failed || package_test_ui_page() != 0;
#endif
    sl_gxf_destroy(gxf);
    sl_shutdown();
    if (failed)
        fprintf(stderr, "package test: the front end did not start\n");
    return failed;
}

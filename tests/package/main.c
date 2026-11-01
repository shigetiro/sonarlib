/* Starts sonarlib headless from its installed package, plays one GX draw through the front end, asks the disc
   reader about an empty image and shuts down. */
#include <sonar/disc/disc.h>
#include <sonar/gx_frontend.h>
#include <sonar/sonar.h>

#include <stdio.h>

#if PACKAGE_TEST_UI
int package_test_ui_page(void);
#endif

static int read_nothing(void* user, uint64_t offset, void* buffer, size_t size) {
    (void)user;
    (void)offset;
    (void)buffer;
    return size == 0;
}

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
    sl_disc_source empty = {0};
    empty.read = read_nothing;
    sl_disc_format format;
    failed = failed || sl_disc_identify(&empty, &format) != SL_DISC_NOT_A_DISC;
#if PACKAGE_TEST_UI
    failed = failed || package_test_ui_page() != 0;
#endif
    sl_gxf_destroy(gxf);
    sl_shutdown();
    if (failed)
        fprintf(stderr, "package test: the front end or the disc reader failed\n");
    return failed;
}

// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: prs.h must be valid C. */
#include <sonar/fmt/prs/prs.h>

#include <string.h>

int sl_test_prs_c(void);

int sl_test_prs_c(void) {
    static const char text[] = "a stream, a stream, a stream of streams";
    unsigned char stream[64];
    char back[sizeof text];
    size_t encoded = 0;
    size_t decoded = 0;
    size_t used = 0;
    if (sl_prs_encode_bound(sizeof text) > sizeof stream)
        return 1;
    if (sl_prs_encode(text, sizeof text, stream, sizeof stream, &encoded) != SL_PRS_OK || encoded >= sizeof text)
        return 2;
    if (sl_prs_decoded_size(stream, encoded, &decoded, &used) != SL_PRS_OK || decoded != sizeof text || used != encoded)
        return 3;
    if (sl_prs_decode(stream, encoded, back, sizeof back, &decoded) != SL_PRS_OK || decoded != sizeof text)
        return 4;
    if (memcmp(back, text, sizeof text) != 0)
        return 5;
    return strcmp(sl_prs_result_string(SL_PRS_BAD_COPY), "unknown result") != 0 ? 0 : 6;
}
